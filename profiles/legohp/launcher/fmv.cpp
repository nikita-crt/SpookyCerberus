#include "fmv.hpp"

#include <algorithm>
#include <cstring>

namespace spookycerberus {
namespace {

std::uint32_t u32(const std::uint8_t *p) { return p[0] | p[1] << 8u | p[2] << 16u | static_cast<std::uint32_t>(p[3]) << 24u; }
std::uint16_t u16(const std::uint8_t *p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8u); }

// JPEG's standard quantisation tables (ITU T.81, Annex K), row by row.
constexpr std::uint8_t kLuma[64] = {16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
                                    14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
                                    18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
                                    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
constexpr std::uint8_t kChroma[64] = {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
                                      99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                      99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
// The zigzag order, as the game keeps its blocks: turned (column by column).
constexpr std::uint8_t kZigzag[64] = {0,  8,  1,  2,  9,  16, 24, 17, 10, 3,  4,  11, 18, 25, 32, 40, 33, 26, 19, 12, 5,  6,
                                      13, 20, 27, 34, 41, 48, 56, 49, 42, 35, 28, 21, 14, 7,  15, 22, 29, 36, 43, 50, 57, 58,
                                      51, 44, 37, 30, 23, 31, 38, 45, 52, 59, 60, 53, 46, 39, 47, 54, 61, 62, 55, 63};
// The scale factors of the AAN inverse DCT (as in the IJG library's jidctflt.c).
constexpr float kAan[8] = {1.0f, 1.387039845f, 1.306562965f, 1.175875602f, 1.0f, 0.785694958f, 0.541196100f, 0.275899379f};

constexpr int kStep[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,   21,   23,   25,   28,
                           31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,   88,   97,   107,  118,
                           130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,  371,  408,  449,  494,
                           544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411, 1552, 1707, 1878, 2066,
                           2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894, 6484, 7132, 7845, 8630,
                           9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int kIndexStep[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

std::uint8_t clamp_byte(float v) { return static_cast<std::uint8_t>(std::clamp(static_cast<int>(v + (v >= 0.f ? 0.5f : -0.5f)), 0, 255)); }

// One row (or column) of the AAN inverse DCT, in place.
void idct_1d(float *v, int step) {
    float t0 = v[0], t1 = v[2 * step], t2 = v[4 * step], t3 = v[6 * step];
    float t10 = t0 + t2, t11 = t0 - t2, t13 = t1 + t3, t12 = (t1 - t3) * 1.414213562f - t13;
    t0 = t10 + t13, t3 = t10 - t13, t1 = t11 + t12, t2 = t11 - t12;
    float t4 = v[step], t5 = v[3 * step], t6 = v[5 * step], t7 = v[7 * step];
    const float z13 = t6 + t5, z10 = t6 - t5, z11 = t4 + t7, z12 = t4 - t7;
    t7 = z11 + z13;
    t11 = (z11 - z13) * 1.414213562f;
    const float z5 = (z10 + z12) * 1.847759065f;
    t10 = z12 * 1.082392200f - z5;
    t12 = z5 - z10 * 2.613125930f;
    t6 = t12 - t7, t5 = t11 - t6, t4 = t10 + t5;
    v[0] = t0 + t7, v[7 * step] = t0 - t7, v[step] = t1 + t6, v[6 * step] = t1 - t6;
    v[2 * step] = t2 + t5, v[5 * step] = t2 - t5, v[3 * step] = t3 - t4, v[4 * step] = t3 + t4;
}

}  // namespace

// MSB first, a byte at a time (no JPEG byte stuffing).
struct FmvDecoder::Bits {
    const std::uint8_t *data;
    std::size_t size, at = 0;
    std::uint32_t buffer = 0;
    int count = 0;
    void fill(int need) {
        while (count < need) {
            buffer = buffer << 8u | (at < size ? data[at] : 0u);
            ++at, count += 8;
        }
    }
    int get(int n) {
        if (n == 0) return 0;
        fill(n);
        count -= n;
        return static_cast<int>((buffer >> count) & ((1u << n) - 1u));
    }
    int decode(const Huffman &table) {
        int code = 0;
        for (int length = 1; length <= 16; ++length) {
            code = code << 1 | get(1);
            if (code - table.first[length] < table.count[length] && code >= table.first[length])
                return table.value[table.index[length] + code - table.first[length]];
        }
        return -1;
    }
    bool past_end() const { return at > size + 4; }
};

// The header: "FMV!", u16 version, u16 pictures per second, u16 width, u16
// height, u32 pictures, ..., at 0x20 u32 the sound's rate.
FmvDecoder::FmvDecoder(std::vector<std::uint8_t> data) : data_(std::move(data)) {
    if (data_.size() < 0x28u || std::memcmp(data_.data(), "FMV!", 4) != 0) {
        error_ = "This is not one of the game's FMV movies.";
        return;
    }
    rate_ = std::max<int>(1, u16(data_.data() + 6));
    width_ = u16(data_.data() + 8), height_ = u16(data_.data() + 10);
    frames_ = static_cast<int>(u32(data_.data() + 12));
    sample_rate_ = static_cast<int>(u32(data_.data() + 0x20));
    if (width_ <= 0 || height_ <= 0 || width_ > 1024 || height_ > 1024 || sample_rate_ <= 0) {
        error_ = "The movie's header makes no sense.";
        return;
    }
    mb_w_ = (width_ + 15) / 16, mb_h_ = (height_ + 15) / 16;
    planes_[0].assign(static_cast<std::size_t>(mb_w_) * 16 * mb_h_ * 16, 0);
    planes_[1].assign(static_cast<std::size_t>(mb_w_) * 8 * mb_h_ * 8, 128);
    planes_[2] = planes_[1];
    ok_ = true;
}

// The game's quality: like the IJG library's (5000 / q below 50, 200 - 2q from
// there), each table entry also times the AAN factors of its row and column.
void FmvDecoder::set_quality(int quality) {
    quality_ = quality;
    const int scale = quality <= 0 ? 5000 : quality < 50 ? 5000 / quality : 200 - 2 * quality;
    for (int table = 0; table < 2; ++table)
        for (int i = 0; i < 64; ++i) {
            const int base = table == 0 ? kLuma[i] : kChroma[i];
            const int value = std::clamp((base * scale + 50) / 100, 1, 255);
            quant_[table][(i >> 3) + (i & 7) * 8] = static_cast<float>(value) * kAan[i >> 3] * kAan[i & 7];
        }
}

bool FmvDecoder::next(std::vector<std::uint8_t> &rgba, std::vector<std::int16_t> &sound) {
    if (!ok_) return false;
    while (at_ + 8u <= data_.size()) {
        const std::uint8_t *tag = data_.data() + at_;
        const std::uint32_t size = u32(tag + 4);
        const std::size_t body = at_ + 8u;
        if (size > data_.size() - body) return false;
        at_ = body + size;
        if (std::memcmp(tag, "FMA", 4) == 0) {
            sound_chunk(data_.data() + body, size, sound);
        } else if (std::memcmp(tag, "FMV", 3) == 0) {
            if (tag[3] != 'n' && !picture(data_.data() + body, size)) {
                error_ = "A picture of the movie cannot be decoded.";
                ok_ = false;
                return false;
            }
            to_rgba(rgba);
            return true;
        }
    }
    return false;
}

// u16 n, then n bytes of macroblock kinds (packed: below), then the picture:
// a quality byte, the Huffman tables (first picture only: 4 x (16 counts, the
// values), as in a JPEG DHT), and the bits.
bool FmvDecoder::picture(const std::uint8_t *data, std::size_t size) {
    if (size < 3u) return false;
    const std::size_t n = static_cast<std::int16_t>(u16(data)) > 0 ? u16(data) : 0u;
    if (2u + n >= size) return false;
    // The kinds, one byte per macroblock: the first byte is a mark; after it a
    // byte is itself, and the mark is followed by c: below 3 the mark c+1 times;
    // otherwise (c, or with 0x80 ((c&0x7F)<<8 | the next byte)) + 1 times the byte after.
    std::vector<std::uint8_t> kinds;
    {
        const std::uint8_t *rle = data + 2, *end = data + 2 + n;
        const std::uint8_t mark = n > 0 ? *rle++ : 0;
        while (rle < end) {
            const std::uint8_t b = *rle++;
            if (b != mark) {
                kinds.push_back(b);
                continue;
            }
            if (rle >= end) break;
            std::size_t c = *rle++;
            if (c < 3u) {
                kinds.insert(kinds.end(), c + 1u, mark);
                continue;
            }
            if ((c & 0x80u) != 0u) {
                if (rle >= end) break;
                c = (c & 0x7Fu) << 8u | *rle++;
            }
            if (rle >= end) break;
            kinds.insert(kinds.end(), c + 1u, *rle++);
        }
    }
    const std::uint8_t *p = data + 2 + n, *end = data + size;
    const int quality = *p++;
    if (quality != quality_) set_quality(quality);
    if (!tables_) {
        for (Huffman &table : huffman_) {
            if (end - p < 16) return false;
            int total = 0;
            int counts[17]{};
            for (int length = 1; length <= 16; ++length) total += counts[length] = *p++;
            if (end - p < total) return false;
            table.value.assign(p, p + total);
            p += total;
            int code = 0, index = 0;
            for (int length = 1; length <= 16; ++length) {
                table.first[length] = code, table.count[length] = counts[length], table.index[length] = index;
                code = (code + counts[length]) << 1;
                index += counts[length];
            }
        }
        tables_ = true;
    }
    for (int c = 0; c < 3; ++c) previous_[c] = planes_[c];
    Bits bits{p, static_cast<std::size_t>(end - p)};
    int dc[3]{};
    const int luma_pitch = mb_w_ * 16, chroma_pitch = mb_w_ * 8;
    for (int my = 0; my < mb_h_; ++my)
        for (int mx = 0; mx < mb_w_; ++mx) {
            const std::size_t index = static_cast<std::size_t>(my) * mb_w_ + mx;
            const int kind = index < kinds.size() ? kinds[index] : 0xFF;
            if (kind == 0) continue;  // as in the last picture
            if (kind == 1) {          // from the last picture, from (x, y) minus the vector
                int dx = bits.get(5), dy = bits.get(5);
                if (dx >= 16) dx -= 32;
                if (dy >= 16) dy -= 32;
                for (int c = 0; c < 3; ++c) {
                    const int block = c == 0 ? 16 : 8, pitch = c == 0 ? luma_pitch : chroma_pitch;
                    const int rows = c == 0 ? mb_h_ * 16 : mb_h_ * 8;
                    const int vx = c == 0 ? dx : dx >> 1, vy = c == 0 ? dy : dy >> 1;
                    for (int y = 0; y < block; ++y) {
                        const int sy = std::clamp(my * block + y - vy, 0, rows - 1);
                        for (int x = 0; x < block; ++x) {
                            const int sx = std::clamp(mx * block + x - vx, 0, pitch - 1);
                            planes_[c][static_cast<std::size_t>(my * block + y) * pitch + mx * block + x] =
                                previous_[c][static_cast<std::size_t>(sy) * pitch + sx];
                        }
                    }
                }
                continue;
            }
            if (kind == 2) {  // one colour
                const int colour[3] = {bits.get(8), bits.get(8), bits.get(8)};
                for (int c = 0; c < 3; ++c) {
                    const int block = c == 0 ? 16 : 8, pitch = c == 0 ? luma_pitch : chroma_pitch;
                    for (int y = 0; y < block; ++y)
                        std::memset(&planes_[c][static_cast<std::size_t>(my * block + y) * pitch + mx * block], colour[c], block);
                }
                continue;
            }
            if (kind != 0xFF) continue;
            // Six DCT blocks: four of brightness (left to right, top to bottom), then Cb, Cr.
            for (int b = 0; b < 6; ++b) {
                const int c = b < 4 ? 0 : b - 3;
                const Huffman &dc_table = huffman_[c == 0 ? 0 : 2], &ac_table = huffman_[c == 0 ? 1 : 3];
                float coef[64]{};
                std::int16_t values[64]{};
                const int dc_size = bits.decode(dc_table);
                if (dc_size < 0) return false;
                const auto extend = [](int v, int s) { return s == 0 ? 0 : v < (1 << (s - 1)) ? v - (1 << s) + 1 : v; };
                dc[c] += extend(bits.get(dc_size), dc_size);
                values[0] = static_cast<std::int16_t>(dc[c]);
                for (int k = 1; k < 64;) {
                    const int rs = bits.decode(ac_table);
                    if (rs < 0) return false;
                    const int run = rs >> 4, s = rs & 15;
                    if (s == 0) {
                        if (rs != 0xF0) break;
                        k += 16;
                        continue;
                    }
                    k += run;
                    if (k > 63) break;
                    values[kZigzag[k]] = static_cast<std::int16_t>(extend(bits.get(s), s));
                    ++k;
                }
                if (bits.past_end()) return false;
                const float *q = quant_[c == 0 ? 0 : 1];
                for (int i = 0; i < 64; ++i) coef[i] = values[i] * q[i];
                for (int r = 0; r < 8; ++r) idct_1d(coef + r * 8, 1);
                for (int col = 0; col < 8; ++col) idct_1d(coef + col, 8);
                // The game's blocks are turned: coef[row*8+col] holds pixel (x = row, y = col).
                const int pitch = c == 0 ? luma_pitch : chroma_pitch;
                const int x0 = c == 0 ? mx * 16 + (b & 1) * 8 : mx * 8, y0 = c == 0 ? my * 16 + (b >> 1) * 8 : my * 8;
                for (int y = 0; y < 8; ++y)
                    for (int x = 0; x < 8; ++x)
                        planes_[c][static_cast<std::size_t>(y0 + y) * pitch + x0 + x] = clamp_byte(coef[x * 8 + y] / 8.f + 128.f);
            }
        }
    return true;
}

void FmvDecoder::to_rgba(std::vector<std::uint8_t> &rgba) const {
    rgba.resize(static_cast<std::size_t>(width_) * height_ * 4u);
    const int luma_pitch = mb_w_ * 16, chroma_pitch = mb_w_ * 8;
    for (int y = 0; y < height_; ++y)
        for (int x = 0; x < width_; ++x) {
            const float l = planes_[0][static_cast<std::size_t>(y) * luma_pitch + x];
            const std::size_t at = static_cast<std::size_t>(y / 2) * chroma_pitch + x / 2;
            const float cb = planes_[1][at] - 128.f, cr = planes_[2][at] - 128.f;
            std::uint8_t *out = &rgba[(static_cast<std::size_t>(y) * width_ + x) * 4u];
            out[0] = clamp_byte(l + 1.402f * cr);
            out[1] = clamp_byte(l - 0.344136f * cb - 0.714136f * cr);
            out[2] = clamp_byte(l + 1.772f * cb);
            out[3] = 255;
        }
}

// IMA ADPCM, stereo. The first chunk starts with each channel's state (s16
// sample, u8 step index, u8); then 4-bit codes, low half of each byte first,
// left and right in turn.
void FmvDecoder::sound_chunk(const std::uint8_t *data, std::size_t size, std::vector<std::int16_t> &out) {
    std::size_t at = 0;
    if (!sound_started_) {
        if (size < 8u) return;
        for (int c = 0; c < 2; ++c, at += 4) {
            adpcm_predictor_[c] = static_cast<std::int16_t>(u16(data + at));
            adpcm_index_[c] = std::min(data[at + 2] & 0x7F, 88);
        }
        sound_started_ = true;
    }
    int channel = 0;
    for (; at < size; ++at)
        for (int half = 0; half < 2; ++half) {
            const int code = half == 0 ? data[at] & 15 : data[at] >> 4;
            const int step = kStep[adpcm_index_[channel]];
            const int diff = ((2 * (code & 7) + 1) * step) >> 3;
            int &sample = adpcm_predictor_[channel];
            sample = std::clamp((code & 8) != 0 ? sample - diff : sample + diff, -32768, 32767);
            adpcm_index_[channel] = std::clamp(adpcm_index_[channel] + kIndexStep[code & 7], 0, 88);
            out.push_back(static_cast<std::int16_t>(sample));
            channel ^= 1;
        }
}

}  // namespace spookycerberus
