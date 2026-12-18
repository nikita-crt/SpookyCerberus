#pragma once
// The launcher's pictures and sound, from the player's own disc:
//   PSP_GAME/PIC1.PNG   the XMB background      PSP_GAME/ICON0.PNG  the game's icon
//   PSP_GAME/ICON1.PMF  the icon's animation    PSP_GAME/SND0.AT3   its music
// (Rengoku II's disc has PIC1 and ICON0 only.)
// PNGs load with stb_image. The rest needs FFmpeg (CYBORGKITTY_MEDIA, CMake
// CYBORGKITTY_FFMPEG): without it the launcher shows the pictures and no more.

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

namespace cyborgkitty {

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

}  // namespace cyborgkitty
