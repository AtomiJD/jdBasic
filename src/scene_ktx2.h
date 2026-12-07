#pragma once
// KTX2 pictures for the textures of SCENE: the header, the level index and
// the parts of the data format descriptor and the key/value data that tell
// what the payload is. Payloads read: RGBA8 (UNORM and SRGB) and BC1, BC3
// and BC7 blocks, without supercompression. Every size, offset and count is
// checked against the file before it is used.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace scene {

struct Ktx2Level {
    size_t offset = 0, length = 0;
    int w = 0, h = 0;
};

struct Ktx2 {
    enum Format { Rgba8, Bc1, Bc1Alpha, Bc3, Bc7 } format = Rgba8;
    int w = 0, h = 0;
    // The first row of the payload is the bottom row of the picture
    // (KTXorientation "ru"); otherwise it is the top row.
    bool bottom_first = false;
    // The file holds one level and asks for the rest to be made.
    bool make_mips = false;
    std::vector<Ktx2Level> levels;
    size_t bytes = 0;  // of all levels
};

inline bool is_ktx2(const unsigned char* p, size_t n) {
    static const unsigned char id[12] = {0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, 0x0D, 0x0A, 0x1A, 0x0A};
    return n >= 12 && std::memcmp(p, id, 12) == 0;
}

inline uint32_t ktx2_u32(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline uint64_t ktx2_u64(const unsigned char* p) {
    return (uint64_t)ktx2_u32(p) | ((uint64_t)ktx2_u32(p + 4) << 32);
}

// Whether [offset, offset + length) lies inside a file of n bytes.
inline bool ktx2_inside(uint64_t offset, uint64_t length, size_t n) {
    return offset <= (uint64_t)n && length <= (uint64_t)n - offset;
}

// Reads the header of a KTX2 file of n bytes into `k`; false with the
// reason in `why`. `most_side` and `most_pixels` bound the size.
inline bool ktx2_parse(const unsigned char* p, size_t n, int64_t most_side, int64_t most_pixels, Ktx2& k,
                       std::string& why) {
    if (!is_ktx2(p, n)) { why = "it is not a KTX2 file"; return false; }
    if (n < 80) { why = "the KTX2 file is cut off in its header"; return false; }
    const uint32_t vk_format = ktx2_u32(p + 12);
    const uint32_t width = ktx2_u32(p + 20), height = ktx2_u32(p + 24), depth = ktx2_u32(p + 28);
    const uint32_t layers = ktx2_u32(p + 32), faces = ktx2_u32(p + 36), level_count = ktx2_u32(p + 40);
    const uint32_t scheme = ktx2_u32(p + 44);
    const uint32_t dfd_offset = ktx2_u32(p + 48), dfd_length = ktx2_u32(p + 52);
    const uint32_t kvd_offset = ktx2_u32(p + 56), kvd_length = ktx2_u32(p + 60);

    if (scheme == 1) { why = "Basis Universal (ETC1S, BasisLZ supercompression) is not supported"; return false; }
    if (scheme == 2) { why = "zstd supercompression is not supported"; return false; }
    if (scheme == 3) { why = "zlib supercompression is not supported"; return false; }
    if (scheme != 0) { why = "the supercompression " + std::to_string(scheme) + " is not known"; return false; }

    if (!ktx2_inside(dfd_offset, dfd_length, n)) { why = "the data format descriptor lies outside the file"; return false; }
    if (!ktx2_inside(kvd_offset, kvd_length, n)) { why = "the key/value data lie outside the file"; return false; }
    if (vk_format == 0) {
        // The colour model is the byte at 12 of the descriptor: 166 is UASTC.
        if (dfd_length >= 16 && p[dfd_offset + 12] == 166) why = "Basis Universal (UASTC) is not supported";
        else why = "a KTX2 file without a vkFormat is not supported";
        return false;
    }
    switch (vk_format) {
        case 37: case 43: k.format = Ktx2::Rgba8; break;      // R8G8B8A8_UNORM, _SRGB
        case 131: case 132: k.format = Ktx2::Bc1; break;      // BC1_RGB_UNORM_BLOCK, _SRGB
        case 133: case 134: k.format = Ktx2::Bc1Alpha; break; // BC1_RGBA_UNORM_BLOCK, _SRGB
        case 137: case 138: k.format = Ktx2::Bc3; break;      // BC3_UNORM_BLOCK, _SRGB
        case 145: case 146: k.format = Ktx2::Bc7; break;      // BC7_UNORM_BLOCK, _SRGB
        default:
            why = "the vkFormat " + std::to_string(vk_format) + " is not read; RGBA8, BC1, BC3 and BC7 are";
            return false;
    }
    if (height == 0 || depth != 0 || layers > 1 || faces != 1) {
        why = "only flat 2D pictures are read, not 1D, 3D, arrays or cube maps";
        return false;
    }
    if (width < 1 || (int64_t)width > most_side || (int64_t)height > most_side ||
        (int64_t)width * (int64_t)height > most_pixels) {
        why = "the picture is " + std::to_string(width) + " x " + std::to_string(height) + ", a picture has up to " +
              std::to_string(most_side) + " pixels on a side and " + std::to_string(most_pixels) + " in all";
        return false;
    }
    k.w = (int)width;
    k.h = (int)height;
    int most_levels = 1;
    for (uint32_t s = width > height ? width : height; s > 1; s >>= 1) most_levels++;
    if ((int64_t)level_count > most_levels) {
        why = "the file names " + std::to_string(level_count) + " levels, a " + std::to_string(width) + " x " +
              std::to_string(height) + " picture has up to " + std::to_string(most_levels);
        return false;
    }
    const int count = level_count == 0 ? 1 : (int)level_count;
    k.make_mips = level_count == 0;
    if (!ktx2_inside(80, (uint64_t)count * 24u, n)) { why = "the level index is cut off"; return false; }

    // KTXorientation: "rd" (the default) puts the top row first, "ru" the bottom row.
    k.bottom_first = false;
    for (uint64_t at = kvd_offset, end = (uint64_t)kvd_offset + kvd_length; at + 4 <= end;) {
        const uint32_t length = ktx2_u32(p + at);
        if (length > end - at - 4) break;
        const char* key = (const char*)p + at + 4;
        static const char name[] = "KTXorientation";
        if (length >= sizeof(name) + 2 && std::memcmp(key, name, sizeof(name)) == 0)
            k.bottom_first = key[sizeof(name) + 1] == 'u';
        at += 4 + (uint64_t)length;
        at = (at + 3) & ~(uint64_t)3;
    }

    const size_t block = k.format == Ktx2::Rgba8 ? 0 : (k.format == Ktx2::Bc1 || k.format == Ktx2::Bc1Alpha ? 8 : 16);
    k.levels.clear();
    k.bytes = 0;
    for (int i = 0; i < count; i++) {
        const unsigned char* e = p + 80 + (size_t)i * 24u;
        const uint64_t offset = ktx2_u64(e), length = ktx2_u64(e + 8), full = ktx2_u64(e + 16);
        Ktx2Level l;
        l.w = (int)(width >> i) > 0 ? (int)(width >> i) : 1;
        l.h = (int)(height >> i) > 0 ? (int)(height >> i) : 1;
        const uint64_t expected = block == 0 ? (uint64_t)l.w * (uint64_t)l.h * 4u
                                             : (uint64_t)((l.w + 3) / 4) * (uint64_t)((l.h + 3) / 4) * block;
        if (length != expected || full != expected) {
            why = "level " + std::to_string(i) + " has " + std::to_string(length) + " bytes, a " + std::to_string(l.w) +
                  " x " + std::to_string(l.h) + " level of this format has " + std::to_string(expected);
            return false;
        }
        if (!ktx2_inside(offset, length, n)) {
            why = "level " + std::to_string(i) + " lies outside the file";
            return false;
        }
        l.offset = (size_t)offset;
        l.length = (size_t)length;
        k.bytes += l.length;
        k.levels.push_back(l);
    }
    return true;
}

// Swaps rows a and b (0 to 3) of the 2-bit indices of a BC1 colour block.
inline void ktx2_swap_bc1_rows(unsigned char* block, int a, int b) {
    const unsigned char t = block[4 + a];
    block[4 + a] = block[4 + b];
    block[4 + b] = t;
}

// Swaps rows a and b of the 3-bit indices of a BC3 alpha block: 12 bits a row
// in the 48 bits from byte 2.
inline void ktx2_swap_bc3_alpha_rows(unsigned char* block, int a, int b) {
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)block[2 + i] << (8 * i);
    const uint64_t mask = 0xFFFu;
    const uint64_t ra = (bits >> (12 * a)) & mask, rb = (bits >> (12 * b)) & mask;
    bits &= ~((mask << (12 * a)) | (mask << (12 * b)));
    bits |= (ra << (12 * b)) | (rb << (12 * a));
    for (int i = 0; i < 6; i++) block[2 + i] = (unsigned char)(bits >> (8 * i));
}

// Turns one level upside down in place. Rows of RGBA8 swap whole; blocks of
// BC1 and BC3 swap by block rows with the rows inside each block reversed,
// which needs a height that is a multiple of 4 or below 4. false when the
// level cannot be turned so.
inline bool ktx2_flip(Ktx2::Format format, unsigned char* data, int w, int h) {
    if (format == Ktx2::Rgba8) {
        const size_t row = (size_t)w * 4u;
        std::vector<unsigned char> t(row);
        for (int y = 0; y < h / 2; y++) {
            unsigned char* a = data + (size_t)y * row;
            unsigned char* b = data + (size_t)(h - 1 - y) * row;
            std::memcpy(t.data(), a, row);
            std::memcpy(a, b, row);
            std::memcpy(b, t.data(), row);
        }
        return true;
    }
    if (format == Ktx2::Bc7) return false;
    if (h > 4 && h % 4 != 0) return false;
    const size_t size = format == Ktx2::Bc3 ? 16 : 8;
    const size_t across = (size_t)((w + 3) / 4), down = (size_t)((h + 3) / 4);
    const int rows = h < 4 ? h : 4;
    auto turn = [&](unsigned char* block) {
        unsigned char* colour = format == Ktx2::Bc3 ? block + 8 : block;
        for (int r = 0; r < rows / 2; r++) {
            ktx2_swap_bc1_rows(colour, r, rows - 1 - r);
            if (format == Ktx2::Bc3) ktx2_swap_bc3_alpha_rows(block, r, rows - 1 - r);
        }
    };
    const size_t row = across * size;
    std::vector<unsigned char> t(row);
    for (size_t y = 0; y < down / 2; y++) {
        unsigned char* a = data + y * row;
        unsigned char* b = data + (down - 1 - y) * row;
        std::memcpy(t.data(), a, row);
        std::memcpy(a, b, row);
        std::memcpy(b, t.data(), row);
    }
    for (size_t i = 0; i < across * down; i++) turn(data + i * size);
    return true;
}

}  // namespace scene
