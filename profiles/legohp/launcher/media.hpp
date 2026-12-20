#pragma once
// The launcher's pictures and sound, from the player's own disc:
//   PSP_GAME/PIC1.PNG   the XMB background      PSP_GAME/ICON0.PNG  the game's icon
//   PSP_GAME/ICON1.PMF  the icon's animation    PSP_GAME/SND0.AT3   its music
// (Rengoku II's disc has PIC1 and ICON0 only.)
// PNGs load with stb_image. The rest needs FFmpeg (SPOOKYCERBERUS_MEDIA, CMake
// SPOOKYCERBERUS_FFMPEG): without it the launcher shows the pictures and no more.

#include <SDL.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace spookycerberus {

struct Image {
    int width{};
    int height{};
    std::vector<std::uint8_t> rgba;
};

// A PNG, JPEG (turned as its EXIF says) or BMP.
std::optional<Image> load_png(const std::filesystem::path &file);
[[nodiscard]] bool media_available();  // built with FFmpeg

// A short video, every frame decoded (the 10-second icon animation).
struct Clip {
    int width{};
    int height{};
    double fps{30.0};
    std::vector<std::vector<std::uint8_t>> frames;  // RGBA
};
std::optional<Clip> decode_clip(const std::filesystem::path &file, std::size_t max_frames = 600u);

// The launcher's sound: the menu music, looped, and a movie's soundtrack.
// Interleaved stereo float at kMixRate.
constexpr int kMixRate = 48000;
class Mixer {
public:
    Mixer();
    ~Mixer();
    [[nodiscard]] bool open() const { return device_ != 0; }

    // `plays` times through, fading out at the end of the last (then music_ended); 0 = for ever.
    void set_music(std::vector<float> samples, unsigned plays = 0u);
    void set_music_volume(float volume);  // fades towards it
    [[nodiscard]] bool has_music();
    [[nodiscard]] bool music_ended();

    // A movie's audio: pushed as it is decoded.
    void movie_push(const float *samples, std::size_t frames);
    void movie_clear();
    [[nodiscard]] std::size_t movie_queued();
    // Stereo frames of movie audio played since movie_clear (the movie's clock).
    [[nodiscard]] std::uint64_t movie_played() const { return movie_played_; }
    void set_movie_paused(bool paused) { movie_paused_ = paused; }

private:
    static void callback(void *self, Uint8 *stream, int length);
    void mix(float *out, std::size_t frames);

    SDL_AudioDeviceID device_{};
    std::mutex mutex_;
    std::vector<float> music_;
    std::size_t music_at_{};
    unsigned music_plays_{};  // left, counting this one; 0 = for ever
    bool music_ended_{};
    float music_volume_{};
    float music_target_{1.f};
    std::deque<float> movie_;
    std::atomic<std::uint64_t> movie_played_{0};
    std::atomic<bool> movie_paused_{false};
};

// The music, decoded whole. Empty when it cannot be read.
std::vector<float> decode_music(const std::filesystem::path &file);
// The same from a file already in memory (the game's tracks, from its archive).
std::vector<float> decode_music(const std::vector<std::uint8_t> &bytes);

// A PSMF movie (the PSP's own: H.264 video and ATRAC3plus sound in 2048-byte MPEG
// packs), decoded on a thread of its own: frames to show, and audio for the mixer.
class FmvDecoder;

class Movie {
public:
    // A PSMF movie (H.264 + ATRAC3plus, needs FFmpeg) or one of LEGO Harry
    // Potter's "FMV!" cutscenes (fmv.hpp, decoded here). Without sound (the
    // launcher's background), `speed` times as fast.
    Movie(std::vector<std::uint8_t> data, Mixer &mixer, bool sound = true, double speed = 1.0);
    ~Movie();
    [[nodiscard]] bool ok() const { return ok_; }
    [[nodiscard]] const std::string &error() const { return error_; }
    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }
    [[nodiscard]] double duration() const { return duration_; }
    [[nodiscard]] double position() const;  // seconds
    [[nodiscard]] bool finished() const;
    void set_paused(bool paused);
    [[nodiscard]] bool paused() const { return paused_; }
    // The frame to show now, if it changed since the last call (RGBA, width x height).
    bool take_frame(std::vector<std::uint8_t> &rgba);

private:
    struct Frame {
        double time{};
        std::vector<std::uint8_t> rgba;
    };
    struct State;
    void decode();
    bool demux_pack();  // false at the end of the stream
    void decode_video(bool flush);
    void decode_audio();
    void decode_fmv();

    Mixer &mixer_;
    bool ok_{};
    std::string error_;
    int width_{480};
    int height_{272};
    double duration_{};
    bool has_audio_{};
    double speed_{1.0};
    std::atomic<bool> stop_{false};
    std::atomic<bool> done_{false};
    std::atomic<bool> paused_{false};
    std::mutex mutex_;
    std::deque<Frame> frames_;
    std::uint64_t frames_made_{};
    // Without audio the clock is the wall clock.
    std::uint64_t start_ticks_{};
    std::uint64_t paused_ticks_{};
    std::uint64_t paused_at_{};
    std::unique_ptr<State> state_;
    std::unique_ptr<FmvDecoder> fmv_;
    std::thread thread_;
};

}  // namespace spookycerberus
