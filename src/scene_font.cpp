#include "scene_font.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>

std::string jdb_default_font_path();

namespace scene {

namespace {

const size_t kMostFontBytes = 64u * 1024u * 1024u;
// What a thread keeps: so many fonts and so many bytes of their files, so
// many files that did not load, and so many paths as they were written.
const size_t kMostFonts = 16;
const size_t kMostKeptBytes = 128u * 1024u * 1024u;
const size_t kMostFailures = 64;
const size_t kMostNames = 256;
const int kMostNesting = 8;
// What one glyph may cost: points and visited glyphs together, and the
// corners and outlines it has once its curves are drawn.
const size_t kMostGlyphPoints = 20000;
const size_t kMostGlyphCorners = 10000;
const size_t kMostGlyphOutlines = 1000;

[[noreturn]] void damaged() { throw std::runtime_error("the font file is damaged"); }

struct Table {
    size_t at = 0, size = 0;
    bool there = false;
};

}  // namespace

struct Font {
    std::vector<uint8_t> bytes;
    Table head, hhea, maxp, hmtx, loca, glyf, cmap;
    double em = 1000;
    bool long_loca = false;
    double line_height = 1.2;
    uint32_t n_glyphs = 0, n_steps = 0;
    size_t map_at = 0;
    int map_format = 0;
    // The file under its canonical path, as bytes.
    std::string name;

    // Reads inside a table; a place beyond its end is a damaged file.
    uint32_t u8(const Table& t, size_t at) const {
        if (at >= t.size) damaged();
        return bytes[t.at + at];
    }
    uint32_t u16(const Table& t, size_t at) const {
        if (at > t.size || t.size - at < 2) damaged();
        const uint8_t* p = &bytes[t.at + at];
        return ((uint32_t)p[0] << 8) | p[1];
    }
    int32_t i16(const Table& t, size_t at) const { return (int16_t)u16(t, at); }
    uint32_t u32(const Table& t, size_t at) const {
        if (at > t.size || t.size - at < 4) damaged();
        const uint8_t* p = &bytes[t.at + at];
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    }
};

namespace {

using Contour = std::vector<std::array<double, 2>>;

struct RawPoint {
    double x = 0, y = 0;
    bool on = false;
};

// One closed run of on-curve and control points as a polygon.
void flatten(const std::vector<RawPoint>& run, int segments, std::vector<Contour>& out) {
    const size_t n = run.size();
    if (n < 2) return;
    // The run is turned so it begins on the curve; two control points in a
    // row have a point on the curve half way between them.
    std::vector<RawPoint> pts;
    size_t first = n;
    for (size_t i = 0; i < n; i++)
        if (run[i].on) { first = i; break; }
    if (first == n) {
        RawPoint mid;
        mid.x = (run[0].x + run[n - 1].x) / 2;
        mid.y = (run[0].y + run[n - 1].y) / 2;
        mid.on = true;
        pts.push_back(mid);
        first = 0;
        for (size_t i = 0; i < n; i++) pts.push_back(run[i]);
    } else {
        for (size_t i = 0; i < n; i++) pts.push_back(run[(first + i) % n]);
    }
    pts.push_back(pts[0]);

    Contour c;
    c.push_back({pts[0].x, pts[0].y});
    RawPoint from = pts[0];
    size_t i = 1;
    while (i < pts.size()) {
        if (pts[i].on) {
            c.push_back({pts[i].x, pts[i].y});
            from = pts[i];
            i++;
            continue;
        }
        const RawPoint control = pts[i];
        RawPoint to;
        if (i + 1 < pts.size() && pts[i + 1].on) {
            to = pts[i + 1];
            i += 2;
        } else if (i + 1 < pts.size()) {
            to.x = (control.x + pts[i + 1].x) / 2;
            to.y = (control.y + pts[i + 1].y) / 2;
            to.on = true;
            i += 1;
        } else {
            break;
        }
        for (int s = 1; s <= segments; s++) {
            const double t = (double)s / segments, u = 1 - t;
            c.push_back({u * u * from.x + 2 * u * t * control.x + t * t * to.x,
                         u * u * from.y + 2 * u * t * control.y + t * t * to.y});
        }
        from = to;
    }
    out.push_back(std::move(c));
}

void glyph_contours(const Font& f, uint32_t glyph, int segments, int nesting, size_t& points, std::vector<Contour>& out) {
    if (glyph >= f.n_glyphs || nesting > kMostNesting) damaged();
    if (++points > kMostGlyphPoints) damaged();
    size_t from, to;
    if (f.long_loca) {
        from = f.u32(f.loca, (size_t)glyph * 4);
        to = f.u32(f.loca, (size_t)glyph * 4 + 4);
    } else {
        from = (size_t)f.u16(f.loca, (size_t)glyph * 2) * 2;
        to = (size_t)f.u16(f.loca, (size_t)glyph * 2 + 2) * 2;
    }
    if (to == from) return;
    if (to < from || to > f.glyf.size) damaged();
    Table g;
    g.at = f.glyf.at + from;
    g.size = to - from;
    g.there = true;

    const int32_t n_contours = f.i16(g, 0);
    if (n_contours >= 0) {
        if (n_contours == 0) return;
        std::vector<uint32_t> ends((size_t)n_contours);
        for (int32_t c = 0; c < n_contours; c++) {
            ends[(size_t)c] = f.u16(g, 10 + (size_t)c * 2);
            if (c > 0 && ends[(size_t)c] <= ends[(size_t)c - 1]) damaged();
        }
        const size_t n_points = (size_t)ends.back() + 1;
        points += n_points;
        if (points > kMostGlyphPoints) damaged();
        size_t at = 10 + (size_t)n_contours * 2;
        at += 2 + f.u16(g, at);
        std::vector<uint8_t> flags(n_points);
        for (size_t p = 0; p < n_points;) {
            const uint8_t flag = (uint8_t)f.u8(g, at++);
            flags[p++] = flag;
            if (flag & 8) {
                uint32_t again = f.u8(g, at++);
                while (again-- > 0 && p < n_points) flags[p++] = flag;
            }
        }
        std::vector<RawPoint> pts(n_points);
        int32_t x = 0, y = 0;
        for (size_t p = 0; p < n_points; p++) {
            if (flags[p] & 2) {
                const int32_t d = (int32_t)f.u8(g, at++);
                x += (flags[p] & 16) ? d : -d;
            } else if (!(flags[p] & 16)) {
                x += f.i16(g, at);
                at += 2;
            }
            pts[p].x = x / f.em;
            pts[p].on = (flags[p] & 1) != 0;
        }
        for (size_t p = 0; p < n_points; p++) {
            if (flags[p] & 4) {
                const int32_t d = (int32_t)f.u8(g, at++);
                y += (flags[p] & 32) ? d : -d;
            } else if (!(flags[p] & 32)) {
                y += f.i16(g, at);
                at += 2;
            }
            pts[p].y = y / f.em;
        }
        size_t begin = 0;
        for (uint32_t end : ends) {
            std::vector<RawPoint> run(pts.begin() + (std::ptrdiff_t)begin, pts.begin() + (std::ptrdiff_t)end + 1);
            flatten(run, segments, out);
            begin = (size_t)end + 1;
        }
        return;
    }

    // A glyph put together from other glyphs.
    size_t at = 10;
    for (;;) {
        const uint32_t flags = f.u16(g, at);
        const uint32_t child = f.u16(g, at + 2);
        at += 4;
        double dx = 0, dy = 0;
        if (flags & 1) {
            if (flags & 2) { dx = f.i16(g, at); dy = f.i16(g, at + 2); }
            at += 4;
        } else {
            if (flags & 2) { dx = (int8_t)f.u8(g, at); dy = (int8_t)f.u8(g, at + 1); }
            at += 2;
        }
        double m[4] = {1, 0, 0, 1};
        if (flags & 8) {
            m[0] = m[3] = f.i16(g, at) / 16384.0;
            at += 2;
        } else if (flags & 0x40) {
            m[0] = f.i16(g, at) / 16384.0;
            m[3] = f.i16(g, at + 2) / 16384.0;
            at += 4;
        } else if (flags & 0x80) {
            for (int k = 0; k < 4; k++) m[k] = f.i16(g, at + (size_t)k * 2) / 16384.0;
            at += 8;
        }
        std::vector<Contour> inner;
        glyph_contours(f, child, segments, nesting + 1, points, inner);
        for (Contour& c : inner) {
            for (auto& p : c) {
                const double px = p[0], py = p[1];
                p[0] = m[0] * px + m[2] * py + dx / f.em;
                p[1] = m[1] * px + m[3] * py + dy / f.em;
            }
            out.push_back(std::move(c));
        }
        if (!(flags & 0x20)) break;
    }
}

Table table_of(const std::vector<uint8_t>& bytes, size_t directory, uint32_t n_tables, const char* tag) {
    Table t;
    for (uint32_t i = 0; i < n_tables; i++) {
        const size_t at = directory + (size_t)i * 16;
        if (at + 16 > bytes.size()) damaged();
        if (bytes[at] != (uint8_t)tag[0] || bytes[at + 1] != (uint8_t)tag[1] || bytes[at + 2] != (uint8_t)tag[2] ||
            bytes[at + 3] != (uint8_t)tag[3])
            continue;
        auto u32 = [&](size_t p) {
            return ((size_t)bytes[p] << 24) | ((size_t)bytes[p + 1] << 16) | ((size_t)bytes[p + 2] << 8) | bytes[p + 3];
        };
        t.at = u32(at + 8);
        t.size = u32(at + 12);
        if (t.at > bytes.size() || t.size > bytes.size() - t.at) damaged();
        t.there = true;
        return t;
    }
    return t;
}

std::unique_ptr<Font> read_font(const std::filesystem::path& file, const std::string& path) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("cannot open the font file " + path);
    const std::streamoff size = in.tellg();
    if (size < 0) throw std::runtime_error("cannot read the font file " + path);
    if (size > (std::streamoff)kMostFontBytes) throw std::runtime_error("the font file " + path + " is larger than 64 MB");
    auto font = std::make_unique<Font>();
    Font& f = *font;
    f.bytes.resize((size_t)size);
    in.seekg(0);
    if (size > 0 && !in.read((char*)f.bytes.data(), size)) throw std::runtime_error("cannot read the font file " + path);

    const std::vector<uint8_t>& b = f.bytes;
    auto tag_is = [&](size_t at, const char* tag) {
        return at + 4 <= b.size() && b[at] == (uint8_t)tag[0] && b[at + 1] == (uint8_t)tag[1] &&
               b[at + 2] == (uint8_t)tag[2] && b[at + 3] == (uint8_t)tag[3];
    };
    size_t start = 0;
    if (tag_is(0, "ttcf")) {
        if (b.size() < 16) damaged();
        start = ((size_t)b[12] << 24) | ((size_t)b[13] << 16) | ((size_t)b[14] << 8) | b[15];
        if (start > b.size()) damaged();
    }
    if (tag_is(start, "OTTO"))
        throw std::runtime_error("the font file " + path + " holds PostScript outlines, not outlines of the kind glyf");
    const bool true_type = start + 12 <= b.size() &&
                           ((b[start] == 0 && b[start + 1] == 1 && b[start + 2] == 0 && b[start + 3] == 0) || tag_is(start, "true"));
    if (!true_type) throw std::runtime_error(path + " is not a TrueType font");
    const uint32_t n_tables = ((uint32_t)b[start + 4] << 8) | b[start + 5];
    const size_t directory = start + 12;
    f.head = table_of(b, directory, n_tables, "head");
    f.hhea = table_of(b, directory, n_tables, "hhea");
    f.maxp = table_of(b, directory, n_tables, "maxp");
    f.hmtx = table_of(b, directory, n_tables, "hmtx");
    f.loca = table_of(b, directory, n_tables, "loca");
    f.glyf = table_of(b, directory, n_tables, "glyf");
    f.cmap = table_of(b, directory, n_tables, "cmap");
    if (!f.glyf.there || !f.loca.there) {
        if (table_of(b, directory, n_tables, "CFF ").there || table_of(b, directory, n_tables, "CFF2").there)
            throw std::runtime_error("the font file " + path + " holds PostScript outlines, not outlines of the kind glyf");
        throw std::runtime_error("the font file " + path + " holds no outlines of the kind glyf");
    }
    if (!f.head.there || !f.hhea.there || !f.maxp.there || !f.hmtx.there || !f.cmap.there) damaged();

    f.em = f.u16(f.head, 18);
    if (f.em < 16 || f.em > 16384) damaged();
    f.long_loca = f.i16(f.head, 50) != 0;
    f.n_glyphs = f.u16(f.maxp, 4);
    f.n_steps = f.u16(f.hhea, 34);
    if (f.n_glyphs == 0 || f.n_steps == 0) damaged();
    const double height = (f.i16(f.hhea, 4) - f.i16(f.hhea, 6) + f.i16(f.hhea, 8)) / f.em;
    f.line_height = height > 0 ? height : 1.2;

    // The map from characters to glyphs: the widest one for Unicode.
    const uint32_t n_maps = f.u16(f.cmap, 2);
    int best = 0;
    for (uint32_t i = 0; i < n_maps; i++) {
        const size_t rec = 4 + (size_t)i * 8;
        const uint32_t platform = f.u16(f.cmap, rec), encoding = f.u16(f.cmap, rec + 2);
        const size_t at = f.u32(f.cmap, rec + 4);
        const uint32_t format = f.u16(f.cmap, at);
        int rank = 0;
        if (format == 12 && ((platform == 3 && encoding == 10) || platform == 0)) rank = 3;
        else if (format == 4 && ((platform == 3 && encoding == 1) || platform == 0)) rank = 2;
        if (rank > best) {
            best = rank;
            f.map_at = at;
            f.map_format = (int)format;
        }
    }
    if (best == 0) throw std::runtime_error("the font file " + path + " has no table of Unicode characters");
    return font;
}

// The file a path names: its text as UTF-8, or as the system reads it when
// it is not UTF-8.
std::filesystem::path file_of(const std::string& path) {
    std::vector<uint32_t> letters;
    try {
        if (path.find('\0') == std::string::npos && characters_of(path, letters)) return std::filesystem::u8path(path);
        return std::filesystem::path(path);
    } catch (const std::exception&) {
        throw std::runtime_error("cannot open the font file " + path);
    }
}

using Key = std::filesystem::path::string_type;

// One name for a file however its path is written.
Key key_of(const std::filesystem::path& file) {
    std::error_code failed;
    const std::filesystem::path whole = std::filesystem::weakly_canonical(file, failed);
    return failed ? file.native() : whole.native();
}

// The size and the time of a file, or nothing for one that is not there.
struct Stamp {
    bool there = false;
    uintmax_t size = 0;
    std::filesystem::file_time_type written{};
    bool operator==(const Stamp& o) const { return there == o.there && size == o.size && written == o.written; }
};

Stamp stamp_of(const std::filesystem::path& file) {
    Stamp s;
    std::error_code failed;
    s.size = std::filesystem::file_size(file, failed);
    if (failed) return s;
    s.written = std::filesystem::last_write_time(file, failed);
    s.there = !failed;
    if (failed) s.size = 0;
    return s;
}

struct Kept {
    std::unique_ptr<Font> font;
    uint64_t used = 0;
};

struct Failure {
    Stamp stamp;
    std::string why;
};

// The fonts of one thread. A file that did not load is not read again while
// its size and time stay what they were.
struct Cache {
    std::map<Key, Kept> fonts;
    std::map<Key, Failure> failures;
    std::map<std::string, std::pair<std::filesystem::path, Key>> names;
    size_t bytes = 0;
    uint64_t clock = 0;
};

thread_local Cache t_cache;

// Makes room for a font of `more` bytes: the font used longest ago goes first.
void make_room(Cache& c, size_t more) {
    while (!c.fonts.empty() && (c.fonts.size() >= kMostFonts || c.bytes + more > kMostKeptBytes)) {
        auto oldest = c.fonts.begin();
        for (auto it = c.fonts.begin(); it != c.fonts.end(); ++it)
            if (it->second.used < oldest->second.used) oldest = it;
        c.bytes -= oldest->second.font->bytes.size();
        c.fonts.erase(oldest);
    }
}

}  // namespace

const Font& font_of(const std::string& path) {
    Cache& c = t_cache;
    auto named = c.names.find(path);
    if (named == c.names.end()) {
        const std::filesystem::path file = file_of(path);
        if (c.names.size() >= kMostNames) c.names.clear();
        named = c.names.emplace(path, std::make_pair(file, key_of(file))).first;
    }
    const std::filesystem::path& file = named->second.first;
    const Key& key = named->second.second;
    auto found = c.fonts.find(key);
    if (found != c.fonts.end()) {
        found->second.used = ++c.clock;
        return *found->second.font;
    }
    const Stamp stamp = stamp_of(file);
    auto failure = c.failures.find(key);
    if (failure != c.failures.end()) {
        if (failure->second.stamp == stamp) throw std::runtime_error(failure->second.why);
        c.failures.erase(failure);
    }
    std::unique_ptr<Font> font;
    try {
        font = read_font(file, path);
    } catch (const std::runtime_error& e) {
        if (c.failures.size() >= kMostFailures) c.failures.clear();
        c.failures[key] = Failure{stamp, e.what()};
        throw;
    }
    font->name.assign(reinterpret_cast<const char*>(key.data()), key.size() * sizeof(Key::value_type));
    make_room(c, font->bytes.size());
    c.bytes += font->bytes.size();
    Kept& kept = c.fonts[key];
    kept.font = std::move(font);
    kept.used = ++c.clock;
    return *kept.font;
}

double font_line_height(const Font& font) { return font.line_height; }

const std::string& font_name(const Font& font) { return font.name; }

uint32_t font_glyph(const Font& f, uint32_t codepoint) {
    try {
        uint32_t glyph = 0;
        const Table& t = f.cmap;
        const size_t at = f.map_at;
        if (f.map_format == 4) {
            if (codepoint > 0xFFFF) return 0;
            const size_t n = f.u16(t, at + 6) / 2;
            const size_t ends = at + 14, starts = at + 16 + n * 2, deltas = starts + n * 2, ranges = deltas + n * 2;
            size_t lo = 0, hi = n;
            while (lo < hi) {
                const size_t mid = (lo + hi) / 2;
                if (f.u16(t, ends + mid * 2) < codepoint) lo = mid + 1; else hi = mid;
            }
            if (lo >= n) return 0;
            const uint32_t first = f.u16(t, starts + lo * 2);
            if (first > codepoint) return 0;
            const uint32_t delta = f.u16(t, deltas + lo * 2), range = f.u16(t, ranges + lo * 2);
            if (range == 0) {
                glyph = (codepoint + delta) & 0xFFFF;
            } else {
                const uint32_t raw = f.u16(t, ranges + lo * 2 + range + (size_t)(codepoint - first) * 2);
                glyph = raw == 0 ? 0 : (raw + delta) & 0xFFFF;
            }
        } else {
            const size_t n = f.u32(t, at + 12);
            size_t lo = 0, hi = n;
            while (lo < hi) {
                const size_t mid = lo + (hi - lo) / 2;
                if (f.u32(t, at + 16 + mid * 12 + 4) < codepoint) lo = mid + 1; else hi = mid;
            }
            if (lo >= n) return 0;
            const uint32_t first = f.u32(t, at + 16 + lo * 12);
            if (first > codepoint) return 0;
            glyph = f.u32(t, at + 16 + lo * 12 + 8) + (codepoint - first);
        }
        return glyph < f.n_glyphs ? glyph : 0;
    } catch (const std::runtime_error&) {
        return 0;
    }
}

GlyphOutline font_outline(const Font& f, uint32_t glyph, int segments) {
    GlyphOutline out;
    if (glyph >= f.n_glyphs) glyph = 0;
    const size_t step_at = (size_t)(glyph < f.n_steps ? glyph : f.n_steps - 1) * 4;
    out.advance = f.u16(f.hmtx, step_at) / f.em;
    size_t points = 0;
    std::vector<Contour> raw;
    size_t corners = 0;
    glyph_contours(f, glyph, segments < 1 ? 1 : segments, 0, points, raw);
    for (Contour& c : raw) {
        Contour clean;
        for (const auto& p : c) {
            if (!std::isfinite(p[0]) || !std::isfinite(p[1])) damaged();
            if (!clean.empty() && clean.back()[0] == p[0] && clean.back()[1] == p[1]) continue;
            clean.push_back(p);
        }
        while (clean.size() > 1 && clean.back()[0] == clean[0][0] && clean.back()[1] == clean[0][1]) clean.pop_back();
        if (clean.size() < 3) continue;
        double area = 0;
        for (size_t i = 0; i < clean.size(); i++) {
            const auto& a = clean[i];
            const auto& b = clean[(i + 1) % clean.size()];
            area += a[0] * b[1] - b[0] * a[1];
        }
        if (std::fabs(area) < 1e-12) continue;
        corners += clean.size();
        out.contours.push_back(std::move(clean));
        if (corners > kMostGlyphCorners || out.contours.size() > kMostGlyphOutlines)
            throw std::runtime_error("a letter of the font has more than " + std::to_string(kMostGlyphCorners) + " corners or " +
                                     std::to_string(kMostGlyphOutlines) + " outlines");
    }
    return out;
}

std::string default_font_path() { return jdb_default_font_path(); }

bool characters_of(const std::string& s, std::vector<uint32_t>& out) {
    for (size_t i = 0; i < s.size();) {
        const uint8_t lead = (uint8_t)s[i];
        uint32_t c = 0;
        size_t more = 0;
        if (lead < 0x80) { c = lead; }
        else if (lead >= 0xC2 && lead <= 0xDF) { c = lead & 0x1F; more = 1; }
        else if (lead >= 0xE0 && lead <= 0xEF) { c = lead & 0x0F; more = 2; }
        else if (lead >= 0xF0 && lead <= 0xF4) { c = lead & 0x07; more = 3; }
        else return false;
        if (i + more >= s.size() + (more == 0 ? 1 : 0)) return false;
        for (size_t k = 1; k <= more; k++) {
            const uint8_t next = (uint8_t)s[i + k];
            if ((next & 0xC0) != 0x80) return false;
            c = (c << 6) | (next & 0x3F);
        }
        if ((more == 2 && c < 0x800) || (more == 3 && c < 0x10000) || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
            return false;
        out.push_back(c);
        i += more + 1;
    }
    return true;
}

}  // namespace scene
