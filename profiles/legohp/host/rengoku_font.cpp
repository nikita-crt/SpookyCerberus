// Rengoku II: the PSP's font library (sceLibFont).
//
// The PSP draws text with the fonts in its own firmware (flash0:/font/*.pgf),
// which are not on the disc. Purgatorium Mode opens one of them; without the
// library the game stopped there. Here every font the game asks for is Roboto
// (the F1 menu's typeface, embedded in the program), drawn by stb_truetype at the
// size the game asks for. Metrics are 26.6 fixed point, as on the PSP.
//
// Structures follow the PSP SDK's libfont.h; behaviour follows the PSP library as
// PPSSPP documents it (used only as the reference).

#include "rengoku_font.hpp"

#include "psprecomp/common.hpp"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"

#include "fonts/subtitle_font.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <vector>

namespace spongebob {
namespace {

// FontStyle (0xA8 bytes): fontH, fontV, fontHRes, fontVRes, fontWeight (floats),
// family, style, styleSub, language, region, country (u16), name[64], fileName[64],
// attributes, expire.
constexpr std::uint32_t kStyleSize = 0xA8u;

struct Font {
    float pixels{16.0f};  // em size in pixels
    float scale{};        // stb_truetype scale for that size
    float h_points{16.0f}, v_points{16.0f}, h_res{128.0f}, v_res{128.0f};
};

stbtt_fontinfo g_typeface;
bool g_typeface_ready = false;
std::map<std::uint32_t, Font> g_fonts;
std::uint32_t g_next_font = 0x2000u;
std::uint32_t g_alt_character = '?';
float g_wanted_points = 16.0f, g_wanted_res = 128.0f;  // from the last FindOptimumFont

bool typeface() {
    if (!g_typeface_ready)
        g_typeface_ready = stbtt_InitFont(&g_typeface, kSubtitleFont, stbtt_GetFontOffsetForIndex(kSubtitleFont, 0)) != 0;
    return g_typeface_ready;
}

bool trace_on() {
    static const bool on = std::getenv("PSPRECOMP_FONT_LOG") != nullptr;
    return on;
}

float load_float(psprecomp::GuestMemory &m, std::uint32_t address) {
    const std::uint32_t bits = m.load32(address);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
void store_float(psprecomp::GuestMemory &m, std::uint32_t address, float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    m.store32(address, bits);
}
std::uint32_t fixed26(float pixels) { return static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(pixels * 64.0f))); }

// The style of our one font, at the size of `font`.
void write_style(psprecomp::GuestMemory &m, std::uint32_t at, const Font &font) {
    m.zero(at, kStyleSize);
    store_float(m, at + 0x00u, font.h_points);
    store_float(m, at + 0x04u, font.v_points);
    store_float(m, at + 0x08u, font.h_res);
    store_float(m, at + 0x0Cu, font.v_res);
    store_float(m, at + 0x10u, 0.0f);
    m.store16(at + 0x14u, 1u);  // family: sans serif
    m.store16(at + 0x16u, 1u);  // style: regular
    m.store16(at + 0x1Au, 2u);  // language: English (Latin)
    m.store16(at + 0x1Cu, 1u);  // region
    m.store16(at + 0x1Eu, 1u);  // country
    const char name[] = "FTT-NewRodin Pro Latin";
    std::memcpy(m.raw_pointer(at + 0x20u, sizeof name), name, sizeof name);
    const char file[] = "ltn0.pgf";
    std::memcpy(m.raw_pointer(at + 0x60u, sizeof file), file, sizeof file);
}

int glyph_index(std::uint32_t code) {
    int index = stbtt_FindGlyphIndex(&g_typeface, static_cast<int>(code));
    if (index == 0) index = stbtt_FindGlyphIndex(&g_typeface, static_cast<int>(g_alt_character));
    return index;
}

struct GlyphMetrics {
    int x0{}, y0{}, x1{}, y1{};  // bitmap box, y down from the baseline
    float advance{};
};
GlyphMetrics metrics(const Font &font, int glyph) {
    GlyphMetrics g;
    stbtt_GetGlyphBitmapBox(&g_typeface, glyph, font.scale, font.scale, &g.x0, &g.y0, &g.x1, &g.y1);
    int advance = 0, bearing = 0;
    stbtt_GetGlyphHMetrics(&g_typeface, glyph, &advance, &bearing);
    g.advance = static_cast<float>(advance) * font.scale;
    return g;
}

// Draw a glyph into the game's image (GlyphImage: pixelFormat, xPos64, yPos64,
// bufWidth, bufHeight, bytesPerLine (u16s), buffer). The bitmap's top left goes
// at (xPos64, yPos64) >> 6, clipped to `clip` (x, y, w, h) when given.
void draw_glyph(psprecomp::GuestMemory &m, const Font &font, std::uint32_t code, std::uint32_t image,
                const int *clip) {
    const int glyph = glyph_index(code);
    const GlyphMetrics g = metrics(font, glyph);
    const int w = g.x1 - g.x0, h = g.y1 - g.y0;
    if (w <= 0 || h <= 0) return;
    std::vector<unsigned char> coverage(static_cast<std::size_t>(w) * h);
    stbtt_MakeGlyphBitmap(&g_typeface, coverage.data(), w, h, w, font.scale, font.scale, glyph);
    const std::uint32_t format = m.load32(image);
    const int x = static_cast<std::int32_t>(m.load32(image + 4u)) >> 6;
    const int y = static_cast<std::int32_t>(m.load32(image + 8u)) >> 6;
    const int width = m.load16(image + 12u), height = m.load16(image + 14u), pitch = m.load16(image + 16u);
    const std::uint32_t buffer = m.load32(image + 20u);
    int left = 0, top = 0, right = width, bottom = height;
    if (clip != nullptr) {
        left = std::max(0, clip[0]);
        top = std::max(0, clip[1]);
        right = std::min(width, clip[0] + clip[2]);
        bottom = std::min(height, clip[1] + clip[3]);
    }
    for (int yy = 0; yy < h; ++yy) {
        const int py = y + yy;
        if (py < top || py >= bottom) continue;
        for (int xx = 0; xx < w; ++xx) {
            const int px = x + xx;
            if (px < left || px >= right) continue;
            const unsigned value = coverage[static_cast<std::size_t>(yy) * w + xx];
            if (value == 0u) continue;
            const std::uint32_t row = buffer + static_cast<std::uint32_t>(py * pitch);
            switch (format) {
            case 0u: case 1u: {  // 4 bits: low nibble first (0) or high nibble first (1)
                const std::uint32_t at = row + static_cast<std::uint32_t>(px / 2);
                const unsigned v4 = value >> 4u;
                std::uint8_t byte = m.load8(at);
                const bool low = ((px & 1) == 0) == (format == 0u);
                const unsigned old = low ? (byte & 0x0Fu) : (byte >> 4u);
                const unsigned blended = std::max(old, v4);
                byte = low ? static_cast<std::uint8_t>((byte & 0xF0u) | blended)
                           : static_cast<std::uint8_t>((byte & 0x0Fu) | (blended << 4u));
                m.store8(at, byte);
                break;
            }
            case 2u: {  // 8 bits
                const std::uint32_t at = row + static_cast<std::uint32_t>(px);
                m.store8(at, static_cast<std::uint8_t>(std::max<unsigned>(m.load8(at), value)));
                break;
            }
            case 3u: {  // 24 bits: white, the coverage in every channel
                const std::uint32_t at = row + static_cast<std::uint32_t>(px * 3);
                for (int c = 0; c < 3; ++c) m.store8(at + c, static_cast<std::uint8_t>(value));
                break;
            }
            default: {  // 32 bits: white with the coverage as alpha
                const std::uint32_t at = row + static_cast<std::uint32_t>(px * 4);
                m.store32(at, 0x00FFFFFFu | (value << 24u));
                break;
            }
            }
        }
    }
}

Font *font_at(std::uint32_t handle) {
    const auto it = g_fonts.find(handle);
    return it != g_fonts.end() ? &it->second : nullptr;
}

void set_error(psprecomp::GuestMemory &m, std::uint32_t address, std::uint32_t error) {
    if (address != 0u) m.store32(address, error);
}

constexpr std::uint32_t kLibrary = 0x1000u;     // the one library handle
constexpr std::uint32_t kErrorInvalid = 0x80460003u;

}  // namespace

void register_font_hle(psprecomp::Runtime &rt) {
    // sceFontNewLib(params, error*): one library.
    rt.register_hle("sceLibFont", 0x67F17ED7u, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        set_error(rt.memory(), ctx.gpr[5], 0u);
        ctx.set_gpr(2, typeface() ? kLibrary : 0u);
        std::cerr << "[font] library opened (Roboto for the PSP's fonts)\n";
    });
    // sceFontDoneLib(lib).
    rt.register_hle("sceLibFont", 0x574B6FBCu, [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
        g_fonts.clear();
        ctx.set_gpr(2, 0u);
    });
    // sceFontFindOptimumFont(lib, style, error*): font 0, always.
    rt.register_hle("sceLibFont", 0x099EF33Cu, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        auto &m = rt.memory();
        if (trace_on() && ctx.gpr[5] != 0u)
            std::cerr << "[font] find style h=" << load_float(m, ctx.gpr[5]) << " v=" << load_float(m, ctx.gpr[5] + 4u)
                      << " res=" << load_float(m, ctx.gpr[5] + 8u) << "/" << load_float(m, ctx.gpr[5] + 12u)
                      << " family=" << m.load16(ctx.gpr[5] + 0x14u) << " language=" << m.load16(ctx.gpr[5] + 0x1Au) << "\n";
        if (ctx.gpr[5] != 0u) {
            const float v = load_float(m, ctx.gpr[5] + 4u), res = load_float(m, ctx.gpr[5] + 12u);
            g_wanted_points = v > 0.0f ? v : 16.0f;
            g_wanted_res = res > 0.0f ? res : 128.0f;
        }
        set_error(m, ctx.gpr[6], 0u);
        ctx.set_gpr(2, 0u);
    });
    // sceFontOpen(lib, index, mode, error*): a font at the size the last
    // FindOptimumFont asked for.
    rt.register_hle("sceLibFont", 0xA834319Du, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        if (!typeface()) { set_error(rt.memory(), ctx.gpr[7], kErrorInvalid); ctx.set_gpr(2, 0u); return; }
        Font font;
        // The size the game asked for: points at its resolution (128 dpi when it
        // leaves it at 0, the PSP's default). PSPRECOMP_FONT_PIXELS overrides it.
        font.v_points = font.h_points = g_wanted_points;
        font.v_res = font.h_res = g_wanted_res;
        font.pixels = g_wanted_points * g_wanted_res / 72.0f;
        if (const char *size = std::getenv("PSPRECOMP_FONT_PIXELS"); size != nullptr) font.pixels = std::strtof(size, nullptr);
        font.scale = stbtt_ScaleForMappingEmToPixels(&g_typeface, font.pixels);
        const std::uint32_t handle = g_next_font++;
        g_fonts[handle] = font;
        set_error(rt.memory(), ctx.gpr[7], 0u);
        std::cerr << "[font] open font " << ctx.gpr[5] << " -> " << psprecomp::hex32(handle) << " (" << font.pixels
                  << " px)\n";
        ctx.set_gpr(2, handle);
    });
    // sceFontClose(font).
    rt.register_hle("sceLibFont", 0x3AEA8CB6u, [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
        g_fonts.erase(ctx.gpr[4]);
        ctx.set_gpr(2, 0u);
    });
    // sceFontGetFontInfo(font, info): the largest glyph and the style.
    rt.register_hle("sceLibFont", 0x0DA7535Eu, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        auto &m = rt.memory();
        const Font *font = font_at(ctx.gpr[4]);
        const std::uint32_t info = ctx.gpr[5];
        if (font == nullptr || info == 0u) { ctx.set_gpr(2, kErrorInvalid); return; }
        int ascent = 0, descent = 0, gap = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetFontVMetrics(&g_typeface, &ascent, &descent, &gap);
        stbtt_GetFontBoundingBox(&g_typeface, &x0, &y0, &x1, &y1);
        const float s = font->scale;
        const float width = (x1 - x0) * s, height = (y1 - y0) * s, asc = ascent * s, desc = descent * s;
        const float values[10]{width, height, asc, desc, x0 * s, asc, 0.0f, y1 * s, width, height};
        m.zero(info, 0x108u);
        for (int i = 0; i < 10; ++i) {
            m.store32(info + i * 4u, fixed26(values[i]));
            store_float(m, info + 40u + i * 4u, values[i]);
        }
        m.store16(info + 80u, static_cast<std::uint16_t>(std::ceil(width)));
        m.store16(info + 82u, static_cast<std::uint16_t>(std::ceil(height)));
        m.store32(info + 84u, 256u);  // charMapLength
        m.store32(info + 88u, 0u);    // shadowMapLength
        write_style(m, info + 92u, *font);
        m.store8(info + 92u + kStyleSize, 4u);  // BPP
        ctx.set_gpr(2, 0u);
    });
    // sceFontGetCharInfo(font, code, info): bitmap size and 26.6 metrics.
    rt.register_hle("sceLibFont", 0xDCC80C2Fu, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        auto &m = rt.memory();
        const Font *font = font_at(ctx.gpr[4]);
        const std::uint32_t info = ctx.gpr[6];
        if (font == nullptr || info == 0u) { ctx.set_gpr(2, kErrorInvalid); return; }
        const GlyphMetrics g = metrics(*font, glyph_index(ctx.gpr[5]));
        const int w = std::max(0, g.x1 - g.x0), h = std::max(0, g.y1 - g.y0);
        m.zero(info, 0x3Cu);
        m.store32(info + 0x00u, static_cast<std::uint32_t>(w));
        m.store32(info + 0x04u, static_cast<std::uint32_t>(h));
        m.store32(info + 0x08u, static_cast<std::uint32_t>(g.x0));   // bitmapLeft
        m.store32(info + 0x0Cu, static_cast<std::uint32_t>(-g.y0));  // bitmapTop: above the baseline
        m.store32(info + 0x10u, fixed26(static_cast<float>(w)));
        m.store32(info + 0x14u, fixed26(static_cast<float>(h)));
        m.store32(info + 0x18u, fixed26(static_cast<float>(-g.y0)));  // ascender
        m.store32(info + 0x1Cu, fixed26(static_cast<float>(-g.y1)));  // descender
        m.store32(info + 0x20u, fixed26(static_cast<float>(g.x0)));   // bearingHX
        m.store32(info + 0x24u, fixed26(static_cast<float>(-g.y0)));  // bearingHY
        m.store32(info + 0x28u, fixed26(static_cast<float>(-w) / 2.0f));
        m.store32(info + 0x2Cu, 0u);
        m.store32(info + 0x30u, fixed26(g.advance));                  // advanceH
        m.store32(info + 0x34u, fixed26(font->pixels));               // advanceV
        if (trace_on())
            std::cerr << "[font] char " << ctx.gpr[5] << " " << w << "x" << h << " advance " << g.advance << "\n";
        ctx.set_gpr(2, 0u);
    });
    // sceFontGetCharGlyphImage(font, code, image) and the _Clip variant
    // (font, code, image, clipX, clipY, clipWidth, clipHeight).
    rt.register_hle("sceLibFont", 0x980F4895u, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        const Font *font = font_at(ctx.gpr[4]);
        if (font == nullptr || ctx.gpr[6] == 0u) { ctx.set_gpr(2, kErrorInvalid); return; }
        draw_glyph(rt.memory(), *font, ctx.gpr[5], ctx.gpr[6], nullptr);
        ctx.set_gpr(2, 0u);
    });
    rt.register_hle("sceLibFont", 0xCA1E6945u, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        const Font *font = font_at(ctx.gpr[4]);
        if (font == nullptr || ctx.gpr[6] == 0u) { ctx.set_gpr(2, kErrorInvalid); return; }
        const int clip[4]{static_cast<int>(ctx.gpr[7]), static_cast<int>(ctx.gpr[8]), static_cast<int>(ctx.gpr[9]),
                          static_cast<int>(ctx.gpr[10])};
        draw_glyph(rt.memory(), *font, ctx.gpr[5], ctx.gpr[6], clip);
        ctx.set_gpr(2, 0u);
    });
    // sceFontSetAltCharacterCode(lib, code): drawn for codes the font lacks.
    rt.register_hle("sceLibFont", 0xEE232411u, [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
        g_alt_character = ctx.gpr[5];
        ctx.set_gpr(2, 0u);
    });
}

}  // namespace spongebob
