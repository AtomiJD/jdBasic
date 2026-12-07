// A reader of TrueType fonts for SCENE: the outlines of the glyphs and the
// measures a line of text needs. Every offset of the file is checked.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace scene {

// The closed outlines of one glyph in parts of the em, y up, and the step to
// the next glyph.
struct GlyphOutline {
    std::vector<std::vector<std::array<double, 2>>> contours;
    double advance = 0;
};

struct Font;

// The font of a file, read once however its path is written. Throws
// std::runtime_error with the reason; a file that did not load is read
// again only after its size or time changed. Each thread keeps its own
// fonts, at most 16 files and 128 MB, the one used longest ago going first.
// A reference is good until the next call of font_of on the same thread.
const Font& font_of(const std::string& path);

// One name for the file of a font however its path was written; the same
// for every path that names that file.
const std::string& font_name(const Font& font);

// The distance from one baseline to the next, in parts of the em.
double font_line_height(const Font& font);

// The glyph of a character, 0 for one the font does not have.
uint32_t font_glyph(const Font& font, uint32_t codepoint);

// The outline of a glyph, each curve in `segments` pieces. Throws
// std::runtime_error when the file is damaged there.
GlyphOutline font_outline(const Font& font, uint32_t glyph, int segments);

// Where the font that comes with jdBasic lies, "" when that is not known.
std::string default_font_path();

// The characters of a UTF-8 text. False when it is not valid UTF-8.
bool characters_of(const std::string& s, std::vector<uint32_t>& out);

}  // namespace scene
