#include "media.hpp"

#include "fmv.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>

#ifdef SPOOKYCERBERUS_MEDIA
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#endif

namespace spookycerberus {

namespace fs = std::filesystem;

namespace {

// A JPEG's EXIF orientation (1 upright, 3 upside down, 6 turned right, 8 turned left), as phones save photos.
int jpeg_orientation(const std::vector<char> &bytes) {
    const auto byte = [&](std::size_t i) { return i < bytes.size() ? static_cast<unsigned>(static_cast<unsigned char>(bytes[i])) : 0u; };
    if (byte(0) != 0xFFu || byte(1) != 0xD8u) return 1;
    for (std::size_t at = 2u; at + 4u < bytes.size();) {
        if (byte(at) != 0xFFu) return 1;
        const unsigned marker = byte(at + 1u), length = byte(at + 2u) << 8 | byte(at + 3u);
        if (marker == 0xDAu) return 1;  // the picture starts: no EXIF before it
        if (marker == 0xE1u && length > 14u && std::memcmp(bytes.data() + at + 4u, "Exif\0\0", 6u) == 0) {
            const std::size_t tiff = at + 10u;
            const bool little = byte(tiff) == 'I';
            const auto u16 = [&](std::size_t i) { return little ? byte(i) | byte(i + 1u) << 8 : byte(i) << 8 | byte(i + 1u); };
            const auto u32 = [&](std::size_t i) { return little ? u16(i) | u16(i + 2u) << 16 : u16(i) << 16 | u16(i + 2u); };
            const std::size_t ifd = tiff + u32(tiff + 4u);
            const unsigned entries = u16(ifd);
            for (unsigned i = 0u; i < entries && i < 512u; ++i) {
                const std::size_t entry = ifd + 2u + i * 12u;
                if (u16(entry) == 0x0112u) return static_cast<int>(u16(entry + 8u));
            }
            return 1;
        }
        at += 2u + length;
    }
    return 1;
}

// Turns the picture the way its orientation says.
void orient(Image &image, int orientation) {
    if (orientation != 3 && orientation != 6 && orientation != 8) return;
    const int w = image.width, h = image.height;
    std::vector<std::uint8_t> out(image.rgba.size());
    const bool turn = orientation != 3;
    const int ow = turn ? h : w;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int nx = x, ny = y;
            if (orientation == 3) nx = w - 1 - x, ny = h - 1 - y;
            if (orientation == 6) nx = h - 1 - y, ny = x;
            if (orientation == 8) nx = y, ny = w - 1 - x;
            std::memcpy(&out[(static_cast<std::size_t>(ny) * ow + nx) * 4u], &image.rgba[(static_cast<std::size_t>(y) * w + x) * 4u], 4u);
        }
    image.rgba = std::move(out);
    if (turn) std::swap(image.width, image.height);
}

}  // namespace

std::optional<Image> load_png(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int width = 0, height = 0, channels = 0;
    stbi_uc *pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()),
                                            static_cast<int>(bytes.size()), &width, &height, &channels, 4);
    if (pixels == nullptr) return std::nullopt;
    Image image{width, height, std::vector<std::uint8_t>(pixels, pixels + static_cast<std::size_t>(width) * height * 4u)};
    stbi_image_free(pixels);
    orient(image, jpeg_orientation(bytes));
    return image;
}

// --- the mixer ---

Mixer::Mixer() {
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0 && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return;
    SDL_AudioSpec want{};
    want.freq = kMixRate;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = &Mixer::callback;
    want.userdata = this;
    device_ = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (device_ != 0) SDL_PauseAudioDevice(device_, 0);
}

Mixer::~Mixer() {
    if (device_ != 0) SDL_CloseAudioDevice(device_);
}

void Mixer::callback(void *self, Uint8 *stream, int length) {
    static_cast<Mixer *>(self)->mix(reinterpret_cast<float *>(stream), static_cast<std::size_t>(length) / (2u * sizeof(float)));
}

void Mixer::mix(float *out, std::size_t frames) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const float step = 1.f / (0.6f * kMixRate);  // a fade takes 0.6 s
    const bool paused = movie_paused_;
    std::size_t played = 0u;
    for (std::size_t i = 0u; i < frames; ++i) {
        float left = 0.f, right = 0.f;
        if (music_volume_ < music_target_) music_volume_ = std::min(music_target_, music_volume_ + step);
        else if (music_volume_ > music_target_) music_volume_ = std::max(music_target_, music_volume_ - step);
        if (!music_.empty() && !music_ended_) {
            float gain = music_volume_;
            if (music_plays_ == 1u) {  // the last time through: fade out over its last seconds
                const float left_frames = static_cast<float>((music_.size() - music_at_) / 2u);
                gain *= std::min(1.f, left_frames / (2.5f * kMixRate));
            }
            if (gain > 0.f) {
                left = music_[music_at_] * gain;
                right = music_[music_at_ + 1u] * gain;
            }
            music_at_ += 2u;
            if (music_at_ >= music_.size()) {
                music_at_ = 0u;
                if (music_plays_ == 1u) music_ended_ = true;
                else if (music_plays_ > 1u) --music_plays_;
            }
        }
        if (!paused && movie_.size() >= 2u) {
            left += movie_.front();
            movie_.pop_front();
            right += movie_.front();
            movie_.pop_front();
            ++played;
        }
        out[i * 2u] = std::clamp(left, -1.f, 1.f);
        out[i * 2u + 1u] = std::clamp(right, -1.f, 1.f);
    }
    movie_played_ += played;
}

void Mixer::set_music(std::vector<float> samples, unsigned plays) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (samples.size() % 2u != 0u) samples.pop_back();
    music_ = std::move(samples);
    music_at_ = 0u;
    music_plays_ = plays;
    music_ended_ = false;
    music_volume_ = 0.f;  // fade in
}

void Mixer::set_music_volume(float volume) {
    const std::lock_guard<std::mutex> lock(mutex_);
    music_target_ = std::clamp(volume, 0.f, 1.f);
}

bool Mixer::has_music() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return !music_.empty();
}

bool Mixer::music_ended() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return music_ended_;
}

void Mixer::movie_push(const float *samples, std::size_t frames) {
    const std::lock_guard<std::mutex> lock(mutex_);
    movie_.insert(movie_.end(), samples, samples + frames * 2u);
}

void Mixer::movie_clear() {
    const std::lock_guard<std::mutex> lock(mutex_);
    movie_.clear();
    movie_played_ = 0u;
    movie_paused_ = false;
}

std::size_t Mixer::movie_queued() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return movie_.size() / 2u;
}

// --- FFmpeg ---

#ifdef SPOOKYCERBERUS_MEDIA
namespace {

// A file in memory, for FFmpeg to read as if from disk.
struct Memory {
    const std::vector<std::uint8_t> *bytes{};
    std::size_t at{};
    static int read(void *self, std::uint8_t *out, int size) {
        auto &m = *static_cast<Memory *>(self);
        const std::size_t left = m.bytes->size() - m.at;
        if (left == 0u) return AVERROR_EOF;
        const std::size_t n = std::min(left, static_cast<std::size_t>(size));
        std::memcpy(out, m.bytes->data() + m.at, n);
        m.at += n;
        return static_cast<int>(n);
    }
    static std::int64_t seek(void *self, std::int64_t offset, int whence) {
        auto &m = *static_cast<Memory *>(self);
        if (whence == AVSEEK_SIZE) return static_cast<std::int64_t>(m.bytes->size());
        const std::int64_t base = (whence & 3) == SEEK_CUR ? static_cast<std::int64_t>(m.at)
                                : (whence & 3) == SEEK_END ? static_cast<std::int64_t>(m.bytes->size()) : 0;
        const std::int64_t to = base + offset;
        if (to < 0 || to > static_cast<std::int64_t>(m.bytes->size())) return -1;
        m.at = static_cast<std::size_t>(to);
        return to;
    }
};

struct Input {
    Memory memory;
    AVIOContext *io{};
    AVFormatContext *format{};
    AVCodecContext *video{};
    AVCodecContext *audio{};
    int video_stream{-1};
    int audio_stream{-1};
    SwsContext *scale{};
    SwrContext *resample{};
    AVPacket *packet{av_packet_alloc()};
    AVFrame *frame{av_frame_alloc()};

    ~Input() {
        av_frame_free(&frame);
        av_packet_free(&packet);
        sws_freeContext(scale);
        swr_free(&resample);
        avcodec_free_context(&video);
        avcodec_free_context(&audio);
        avformat_close_input(&format);
        if (io != nullptr) av_freep(&io->buffer);
        avio_context_free(&io);
    }

    AVCodecContext *open_stream(int index) {
        const AVCodecParameters *parameters = format->streams[index]->codecpar;
        const AVCodec *codec = avcodec_find_decoder(parameters->codec_id);
        if (codec == nullptr) return nullptr;
        AVCodecContext *context = avcodec_alloc_context3(codec);
        if (context == nullptr) return nullptr;
        context->thread_count = 2;
        if (avcodec_parameters_to_context(context, parameters) < 0 || avcodec_open2(context, codec, nullptr) < 0) {
            avcodec_free_context(&context);
            return nullptr;
        }
        return context;
    }

    // Empty when it opened. With `bytes`, the file is read from memory (and `file` is ignored).
    std::string open(const fs::path &file, bool want_video, bool want_audio, const std::vector<std::uint8_t> *bytes = nullptr) {
        av_log_set_level(AV_LOG_QUIET);
        if (bytes != nullptr) {
            memory = Memory{bytes, 0u};
            constexpr int kBuffer = 64 * 1024;
            auto *buffer = static_cast<std::uint8_t *>(av_malloc(kBuffer));
            io = avio_alloc_context(buffer, kBuffer, 0, &memory, &Memory::read, nullptr, &Memory::seek);
            format = avformat_alloc_context();
            if (io == nullptr || format == nullptr) return "Out of memory.";
            format->pb = io;
        }
        if (avformat_open_input(&format, bytes != nullptr ? nullptr : file.string().c_str(), nullptr, nullptr) < 0)
            return "Cannot open the file.";
        if (avformat_find_stream_info(format, nullptr) < 0) return "Cannot read the file.";
        if (want_video) {
            video_stream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
            if (video_stream >= 0) video = open_stream(video_stream);
            if (video == nullptr) video_stream = -1;
        }
        if (want_audio) {
            audio_stream = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, video_stream, nullptr, 0);
            if (audio_stream >= 0) audio = open_stream(audio_stream);
            if (audio == nullptr) audio_stream = -1;
            if (audio != nullptr) {
                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                if (swr_alloc_set_opts2(&resample, &stereo, AV_SAMPLE_FMT_FLT, kMixRate, &audio->ch_layout,
                                        audio->sample_fmt, audio->sample_rate, 0, nullptr) < 0 ||
                    swr_init(resample) < 0) {
                    avcodec_free_context(&audio);
                    audio_stream = -1;
                }
            }
        }
        if (video == nullptr && audio == nullptr) return "Nothing in the file can be played.";
        return {};
    }

    std::vector<std::uint8_t> to_rgba(const AVFrame *picture) {
        scale = sws_getCachedContext(scale, picture->width, picture->height, static_cast<AVPixelFormat>(picture->format),
                                     picture->width, picture->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr,
                                     nullptr);
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(picture->width) * picture->height * 4u);
        if (scale == nullptr) return rgba;
        std::uint8_t *planes[1] = {rgba.data()};
        const int pitch[1] = {picture->width * 4};
        sws_scale(scale, picture->data, picture->linesize, 0, picture->height, planes, pitch);
        return rgba;
    }

    std::vector<float> to_stereo(const AVFrame *sound) {
        const int most = swr_get_out_samples(resample, sound->nb_samples);
        std::vector<float> out(static_cast<std::size_t>(std::max(most, 0)) * 2u);
        std::uint8_t *planes[1] = {reinterpret_cast<std::uint8_t *>(out.data())};
        const int made = swr_convert(resample, planes, most, const_cast<const std::uint8_t **>(sound->extended_data),
                                     sound->nb_samples);
        out.resize(static_cast<std::size_t>(std::max(made, 0)) * 2u);
        return out;
    }

    double seconds(const AVFrame *picture, int stream) const {
        const std::int64_t pts = picture->best_effort_timestamp;
        if (pts == AV_NOPTS_VALUE) return -1.0;
        return static_cast<double>(pts) * av_q2d(format->streams[stream]->time_base);
    }

    // Reads on until a decoder gives a frame; calls on_video / on_audio. False at the end.
    template <typename Video, typename Audio>
    bool step(Video &&on_video, Audio &&on_audio) {
        const auto drain = [&](AVCodecContext *context, int stream) {
            bool any = false;
            while (avcodec_receive_frame(context, frame) == 0) {
                if (stream == video_stream) on_video(frame);
                else on_audio(frame);
                av_frame_unref(frame);
                any = true;
            }
            return any;
        };
        const int read = av_read_frame(format, packet);
        if (read < 0) {
            // The end: flush the decoders.
            bool any = false;
            for (auto [context, stream] : {std::pair{video, video_stream}, std::pair{audio, audio_stream}}) {
                if (context == nullptr) continue;
                avcodec_send_packet(context, nullptr);
                any = drain(context, stream) || any;
            }
            return false;
        }
        AVCodecContext *context = packet->stream_index == video_stream   ? video
                                  : packet->stream_index == audio_stream ? audio
                                                                         : nullptr;
        if (context != nullptr && avcodec_send_packet(context, packet) == 0) drain(context, packet->stream_index);
        av_packet_unref(packet);
        return true;
    }
};

}  // namespace
#endif

bool media_available() {
#ifdef SPOOKYCERBERUS_MEDIA
    return true;
#else
    return false;
#endif
}

std::optional<Clip> decode_clip([[maybe_unused]] const fs::path &file, [[maybe_unused]] std::size_t max_frames) {
#ifdef SPOOKYCERBERUS_MEDIA
    Input input;
    if (!input.open(file, true, false).empty() || input.video == nullptr) return std::nullopt;
    Clip clip;
    const AVRational rate = av_guess_frame_rate(input.format, input.format->streams[input.video_stream], nullptr);
    if (rate.num > 0 && rate.den > 0) clip.fps = av_q2d(rate);
    const auto take = [&](AVFrame *picture) {
        if (clip.frames.size() >= max_frames) return;
        clip.width = picture->width;
        clip.height = picture->height;
        clip.frames.push_back(input.to_rgba(picture));
    };
    while (input.step(take, [](AVFrame *) {}) && clip.frames.size() < max_frames) {
    }
    if (clip.frames.empty()) return std::nullopt;
    return clip;
#else
    return std::nullopt;
#endif
}

namespace {

std::vector<float> decode_music_from([[maybe_unused]] const fs::path &file,
                                     [[maybe_unused]] const std::vector<std::uint8_t> *bytes) {
    std::vector<float> samples;
#ifdef SPOOKYCERBERUS_MEDIA
    Input input;
    if (!input.open(file, false, true, bytes).empty() || input.audio == nullptr) return samples;
    const auto take = [&](AVFrame *sound) {
        const std::vector<float> part = input.to_stereo(sound);
        samples.insert(samples.end(), part.begin(), part.end());
    };
    while (input.step([](AVFrame *) {}, take)) {
    }
#endif
    return samples;
}

}  // namespace

std::vector<float> decode_music(const fs::path &file) { return decode_music_from(file, nullptr); }
std::vector<float> decode_music(const std::vector<std::uint8_t> &bytes) { return decode_music_from({}, &bytes); }

// --- PSMF movies ---
//
// The header (big-endian): "PSMF" and a version; 0x08 where the stream starts
// (0x800), 0x0C its size; 0x54 and 0x5A the first and last time stamps, 6 bytes
// each at 90 kHz. The stream is MPEG-2 program stream in 2048-byte packs: video
// in PES packets 0xE0 (H.264), sound in private stream 1, 0xBD (a sub-stream id
// and 3 more bytes, then ATRAC3plus frames, each behind an 8-byte header that
// starts 0x0F 0xD0 and gives the frame's size). The same split the game's own
// movie player does (host/rengoku_mpeg.cpp).

namespace {

constexpr std::size_t kPack = 2048u;
constexpr double kFrameTime = 1001.0 / 30000.0;  // 29.97 frames a second

std::uint32_t big32(const std::uint8_t *p) {
    return (std::uint32_t{p[0]} << 24u) | (std::uint32_t{p[1]} << 16u) | (std::uint32_t{p[2]} << 8u) | p[3];
}

std::uint64_t big48(const std::uint8_t *p) { return (std::uint64_t{big32(p)} << 16u) | (std::uint64_t{p[4]} << 8u) | p[5]; }

}  // namespace

struct Movie::State {
    std::vector<std::uint8_t> psmf;
    std::size_t at{};   // the next pack
    std::size_t end{};  // where the stream ends
    std::vector<std::uint8_t> video_es, audio_es;
#ifdef SPOOKYCERBERUS_MEDIA
    AVCodecContext *video{};
    AVCodecParserContext *parser{};
    AVCodecContext *audio{};
    AVPacket *packet{av_packet_alloc()};
    AVFrame *frame{av_frame_alloc()};
    SwsContext *scale{};
    SwrContext *resample{};
    ~State() {
        av_frame_free(&frame);
        av_packet_free(&packet);
        av_parser_close(parser);
        avcodec_free_context(&video);
        avcodec_free_context(&audio);
        sws_freeContext(scale);
        swr_free(&resample);
    }
#endif
};

Movie::Movie(std::vector<std::uint8_t> psmf, Mixer &mixer, bool sound, double speed)
    : mixer_(mixer), speed_(speed), state_(std::make_unique<State>()) {
    if (psmf.size() >= 4u && std::memcmp(psmf.data(), "FMV!", 4) == 0) {
        fmv_ = std::make_unique<FmvDecoder>(std::move(psmf));
        if (!fmv_->ok()) {
            error_ = fmv_->error();
            return;
        }
        width_ = fmv_->width(), height_ = fmv_->height();
        duration_ = static_cast<double>(fmv_->frames()) / fmv_->rate();
        has_audio_ = sound && mixer.open();
        ok_ = true;
        if (has_audio_) mixer_.movie_clear();
        start_ticks_ = SDL_GetTicks64();
        thread_ = std::thread([this] { decode_fmv(); });
        return;
    }
#ifdef SPOOKYCERBERUS_MEDIA
    State &s = *state_;
    s.psmf = std::move(psmf);
    if (s.psmf.size() < kPack || std::memcmp(s.psmf.data(), "PSMF", 4) != 0) {
        error_ = "This is not a PSMF movie.";
        return;
    }
    s.at = big32(s.psmf.data() + 8);
    s.end = std::min<std::size_t>(s.psmf.size(), s.at + big32(s.psmf.data() + 12));
    const std::uint64_t first = big48(s.psmf.data() + 0x54), last = big48(s.psmf.data() + 0x5A);
    if (last > first) duration_ = static_cast<double>(last - first) / 90000.0;
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (codec != nullptr) {
        s.video = avcodec_alloc_context3(codec);
        s.parser = av_parser_init(AV_CODEC_ID_H264);
        if (s.video != nullptr && avcodec_open2(s.video, codec, nullptr) < 0) avcodec_free_context(&s.video);
    }
    if (s.video == nullptr || s.parser == nullptr) {
        error_ = "This build cannot decode H.264 video.";
        return;
    }
    has_audio_ = sound && mixer.open() && avcodec_find_decoder(AV_CODEC_ID_ATRAC3P) != nullptr;
    ok_ = true;
    if (has_audio_) mixer_.movie_clear();
    start_ticks_ = SDL_GetTicks64();
    thread_ = std::thread([this] { decode(); });
#else
    (void)psmf, (void)sound;
    error_ = "This build of Spooky Cerberus cannot play movies (it was built without FFmpeg).";
#endif
}

Movie::~Movie() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (has_audio_) mixer_.movie_clear();
}

// One pack into the video and audio streams.
bool Movie::demux_pack() {
    State &s = *state_;
    if (s.at + kPack > s.end) return false;
    const std::uint8_t *pack = s.psmf.data() + s.at;
    s.at += kPack;
    std::size_t at = 0u;
    while (at + 6u <= kPack) {
        if (pack[at] != 0u || pack[at + 1] != 0u || pack[at + 2] != 1u) {
            ++at;
            continue;
        }
        const std::uint8_t code = pack[at + 3];
        if (code == 0xBAu) {  // the pack header
            if (at + 14u > kPack) break;
            at += 14u + (pack[at + 13] & 7u);
            continue;
        }
        const std::size_t body = at + 6u;
        const std::size_t end = std::min(body + ((std::size_t{pack[at + 4]} << 8u) | pack[at + 5]), kPack);
        if ((code == 0xE0u || (code == 0xBDu && has_audio_)) && end > body + 3u) {
            std::size_t payload = body + 3u + pack[body + 2];  // past the PES header
            if (code == 0xBDu) payload += 4u;                  // the sub-stream id and 3 bytes
            std::vector<std::uint8_t> &out = code == 0xE0u ? s.video_es : s.audio_es;
            if (payload < end) out.insert(out.end(), pack + payload, pack + end);
        }
        at = end;
    }
    return true;
}

void Movie::decode_video([[maybe_unused]] bool flush) {
#ifdef SPOOKYCERBERUS_MEDIA
    State &s = *state_;
    const auto drain = [&] {
        while (avcodec_receive_frame(s.video, s.frame) == 0) {
            const AVFrame *f = s.frame;
            s.scale = sws_getCachedContext(s.scale, f->width, f->height, static_cast<AVPixelFormat>(f->format), width_,
                                           height_, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
            Frame frame{static_cast<double>(frames_made_++) * kFrameTime,
                        std::vector<std::uint8_t>(static_cast<std::size_t>(width_) * height_ * 4u)};
            if (s.scale != nullptr) {
                std::uint8_t *planes[1] = {frame.rgba.data()};
                const int pitch[1] = {width_ * 4};
                sws_scale(s.scale, f->data, f->linesize, 0, f->height, planes, pitch);
            }
            av_frame_unref(s.frame);
            const std::lock_guard<std::mutex> lock(mutex_);
            frames_.push_back(std::move(frame));
        }
    };
    const auto send = [&](const std::uint8_t *data, int size) {
        if (size <= 0 || av_new_packet(s.packet, size) != 0) return;
        std::memcpy(s.packet->data, data, static_cast<std::size_t>(size));  // `data` may point into video_es
        avcodec_send_packet(s.video, s.packet);
        av_packet_unref(s.packet);
        drain();
    };
    std::size_t used_total = 0u;
    while (used_total < s.video_es.size()) {
        std::uint8_t *data = nullptr;
        int size = 0;
        const int used = av_parser_parse2(s.parser, s.video, &data, &size, s.video_es.data() + used_total,
                                          static_cast<int>(s.video_es.size() - used_total), AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (used <= 0 && size <= 0) break;
        send(data, size);
        used_total += static_cast<std::size_t>(std::max(used, 0));
    }
    s.video_es.erase(s.video_es.begin(), s.video_es.begin() + static_cast<std::ptrdiff_t>(used_total));
    if (flush) {
        std::uint8_t *data = nullptr;
        int size = 0;
        av_parser_parse2(s.parser, s.video, &data, &size, nullptr, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        send(data, size);
        avcodec_send_packet(s.video, nullptr);
        drain();
    }
#endif
}

void Movie::decode_audio() {
#ifdef SPOOKYCERBERUS_MEDIA
    State &s = *state_;
    std::vector<std::uint8_t> &es = s.audio_es;
    std::size_t at = 0u;
    while (true) {
        while (at + 1u < es.size() && !(es[at] == 0x0Fu && es[at + 1] == 0xD0u)) ++at;
        if (at + 8u > es.size()) break;
        const std::size_t frame_bytes = ((((es[at + 2] & 3u) << 8u) | es[at + 3]) * 8u) + 8u;
        if (at + 8u + frame_bytes > es.size()) break;
        if (s.audio == nullptr) {
            const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_ATRAC3P);
            s.audio = avcodec_alloc_context3(codec);
            av_channel_layout_default(&s.audio->ch_layout, std::max(1, (es[at + 2] >> 2u) & 7));
            s.audio->sample_rate = 44100;
            s.audio->block_align = static_cast<int>(frame_bytes);
            if (avcodec_open2(s.audio, codec, nullptr) < 0) avcodec_free_context(&s.audio);
        }
        if (s.audio != nullptr && av_new_packet(s.packet, static_cast<int>(frame_bytes)) == 0) {
            std::memcpy(s.packet->data, es.data() + at + 8u, frame_bytes);
            if (avcodec_send_packet(s.audio, s.packet) >= 0) {
                while (avcodec_receive_frame(s.audio, s.frame) == 0) {
                    const AVFrame *f = s.frame;
                    if (s.resample == nullptr) {
                        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                        if (swr_alloc_set_opts2(&s.resample, &stereo, AV_SAMPLE_FMT_FLT, kMixRate, &f->ch_layout,
                                                static_cast<AVSampleFormat>(f->format), f->sample_rate, 0, nullptr) < 0 ||
                            swr_init(s.resample) < 0)
                            swr_free(&s.resample);
                    }
                    if (s.resample != nullptr) {
                        const int most = swr_get_out_samples(s.resample, f->nb_samples);
                        std::vector<float> out(static_cast<std::size_t>(std::max(most, 0)) * 2u);
                        std::uint8_t *planes[1] = {reinterpret_cast<std::uint8_t *>(out.data())};
                        const int made = swr_convert(s.resample, planes, most,
                                                     const_cast<const std::uint8_t **>(f->extended_data), f->nb_samples);
                        if (made > 0) mixer_.movie_push(out.data(), static_cast<std::size_t>(made));
                    }
                    av_frame_unref(s.frame);
                }
            }
            av_packet_unref(s.packet);
        }
        at += 8u + frame_bytes;
    }
    es.erase(es.begin(), es.begin() + static_cast<std::ptrdiff_t>(at));
#endif
}

void Movie::decode() {
    while (!stop_) {
        // Stay a little ahead of the clock.
        bool full;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            full = frames_.size() >= 12u;
        }
        if (has_audio_ && mixer_.movie_queued() > static_cast<std::size_t>(kMixRate)) full = true;
        if (has_audio_ && mixer_.movie_queued() < static_cast<std::size_t>(kMixRate / 4)) full = false;
        if (full) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (!demux_pack()) {
            decode_video(true);
            break;
        }
        decode_video(false);
        if (has_audio_) decode_audio();
    }
    done_ = true;
}

// An FMV cutscene: pictures at the file's rate, the sound turned into floats at
// the mixer's rate (it is 44100 Hz; the mixer runs at 48000).
void Movie::decode_fmv() {
    std::vector<std::int16_t> sound;
    std::vector<float> mixed;
    double source_at = 0.0;  // where the next mixer sample falls in `sound`, in frames
    const double step = static_cast<double>(fmv_->sample_rate()) / kMixRate;
    while (!stop_) {
        bool full;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            full = frames_.size() >= 12u;
        }
        if (has_audio_ && mixer_.movie_queued() > static_cast<std::size_t>(kMixRate)) full = true;
        if (has_audio_ && mixer_.movie_queued() < static_cast<std::size_t>(kMixRate / 4)) full = false;
        if (full) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        Frame frame{static_cast<double>(frames_made_) / fmv_->rate(), {}};
        if (!fmv_->next(frame.rgba, sound)) break;
        ++frames_made_;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            frames_.push_back(std::move(frame));
        }
        if (!has_audio_) {
            sound.clear();
            continue;
        }
        // Linear interpolation between the two nearest samples; keep the last one for the next round.
        const std::size_t have = sound.size() / 2u;
        mixed.clear();
        while (source_at + 1.0 < static_cast<double>(have)) {
            const auto i = static_cast<std::size_t>(source_at);
            const float t = static_cast<float>(source_at - static_cast<double>(i));
            for (int c = 0; c < 2; ++c)
                mixed.push_back((sound[i * 2u + c] * (1.f - t) + sound[(i + 1u) * 2u + c] * t) / 32768.f);
            source_at += step;
        }
        if (!mixed.empty()) mixer_.movie_push(mixed.data(), mixed.size() / 2u);
        if (have > 1u) {
            const std::size_t used = std::min(static_cast<std::size_t>(source_at), have - 1u);
            sound.erase(sound.begin(), sound.begin() + static_cast<std::ptrdiff_t>(used * 2u));
            source_at -= static_cast<double>(used);
        }
    }
    done_ = true;
}

double Movie::position() const {
    if (has_audio_) return static_cast<double>(mixer_.movie_played()) / kMixRate;
    const std::uint64_t now = paused_ ? paused_at_ : SDL_GetTicks64();
    return static_cast<double>(now - start_ticks_ - paused_ticks_) / 1000.0 * speed_;
}

void Movie::set_paused(bool paused) {
    if (paused == paused_) return;
    if (paused) paused_at_ = SDL_GetTicks64();
    else paused_ticks_ += SDL_GetTicks64() - paused_at_;
    paused_ = paused;
    mixer_.set_movie_paused(paused);
}

bool Movie::finished() const {
    if (!ok_) return true;
    if (!done_) return false;
    auto &self = const_cast<Movie &>(*this);
    const std::lock_guard<std::mutex> lock(self.mutex_);
    return frames_.empty() && (!has_audio_ || self.mixer_.movie_queued() == 0u);
}

bool Movie::take_frame(std::vector<std::uint8_t> &rgba) {
    const double now = position();
    const std::lock_guard<std::mutex> lock(mutex_);
    bool changed = false;
    // The latest frame that is due; late ones are dropped.
    while (!frames_.empty() && frames_.front().time <= now + 0.005) {
        rgba = std::move(frames_.front().rgba);
        frames_.pop_front();
        changed = true;
    }
    // Audio ran out first (or there is none left): show what remains at its pace.
    if (!changed && done_ && has_audio_ && !frames_.empty() && mixer_.movie_queued() == 0u) {
        rgba = std::move(frames_.front().rgba);
        frames_.pop_front();
        changed = true;
    }
    return changed;
}

}  // namespace spookycerberus
