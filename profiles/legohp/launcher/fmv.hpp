#pragma once
// LEGO Harry Potter's cutscenes (USRDIR/cutscenes/*.fmv): TT Fusion's own movie
// format, "FMV!" (docs/formats/legohp.md). Worked out from the game's player
// (0x08958B90 reads the chunks, 0x0895A208 decodes a picture, 0x08966A80 the sound).
//
// After a 0x28-byte header come chunks of: 4-byte tag, u32 size, data.
//   "FMVk" / "FMVd"  a picture (k: the first, d: the next ones), "FMVn" the same picture again
//   "FMA\0"          1/30 s of sound: IMA ADPCM, stereo, 44100 Hz
// A picture is JPEG-like: 16x16 macroblocks, each kept from the last picture,
// moved from it, filled with one colour, or coded as six 8x8 DCT blocks (four of
// brightness, one of each colour difference) with JPEG's standard quantisation
// tables, scaled by a quality byte, and Huffman tables sent in the first picture.

#include <cstdint>
#include <string>
#include <vector>

namespace spookycerberus {

class FmvDecoder {
public:
    explicit FmvDecoder(std::vector<std::uint8_t> data);
    [[nodiscard]] bool ok() const { return ok_; }
    [[nodiscard]] const std::string &error() const { return error_; }
    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }
    [[nodiscard]] int rate() const { return rate_; }         // pictures per second
    [[nodiscard]] int frames() const { return frames_; }     // pictures in all
    [[nodiscard]] int sample_rate() const { return sample_rate_; }
    // The next picture (RGBA, width x height), and the sound that came before it
    // (stereo 16-bit, appended to `sound`). False at the end or on an error.
    bool next(std::vector<std::uint8_t> &rgba, std::vector<std::int16_t> &sound);

private:
    struct Huffman {
        std::vector<std::uint8_t> length, value;  // by code, in order
        int first[17]{}, count[17]{}, index[17]{};  // per code length: first code, how many, where in `value`
    };
    struct Bits;
    bool picture(const std::uint8_t *data, std::size_t size);
    void set_quality(int quality);
    void to_rgba(std::vector<std::uint8_t> &rgba) const;
    void sound_chunk(const std::uint8_t *data, std::size_t size, std::vector<std::int16_t> &out);

    std::vector<std::uint8_t> data_;
    std::size_t at_ = 0x28;
    bool ok_ = false;
    std::string error_;
    int width_ = 0, height_ = 0, rate_ = 30, frames_ = 0, sample_rate_ = 44100;
    int mb_w_ = 0, mb_h_ = 0;
    std::vector<std::uint8_t> planes_[3], previous_[3];  // Y, Cb, Cr; chroma at half size
    int quality_ = -1;
    float quant_[2][64]{};
    Huffman huffman_[4];  // DC brightness, AC brightness, DC colour, AC colour
    bool tables_ = false;
    int adpcm_predictor_[2]{}, adpcm_index_[2]{};
    bool sound_started_ = false;
};

}  // namespace spookycerberus
