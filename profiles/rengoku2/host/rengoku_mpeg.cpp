// Rengoku II: the PSP's movie player library (sceMpeg), on FFmpeg.
//
// The game's movies are PSMF files: an MPEG program stream in 2048-byte packs,
// with H.264 video and ATRAC3plus audio. The game reads the file itself, a few
// packs at a time, into a "ring buffer" in its memory (sceMpegRingbufferPut calls
// back into the game for that), and then asks for one access unit at a time:
// sceMpegGetAvcAu + sceMpegAvcDecode for a picture, sceMpegGetAtracAu +
// sceMpegAtracDecode for 2048 samples of sound.
//
// Here every pack the game puts in the ring is copied into a host-side stream,
// split into the video and audio streams (PES packets), and decoded by FFmpeg.
// The ring's free space grows as the stream is consumed. Behaviour follows the
// PSP library as PPSSPP documents it (used only as the reference).

#include "rengoku_mpeg.hpp"

#include "spongebob_guest_call.hpp"
#include "psprecomp/common.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <vector>

namespace spongebob {
namespace {

constexpr std::uint32_t kErrorNoData = 0x80618001u;
constexpr std::uint32_t kErrorInvalidValue = 0x806101FEu;
constexpr std::uint32_t kPsmfMagic = 0x464D5350u;  // "PSMF"
constexpr std::uint32_t kPackSize = 2048u;
constexpr std::int64_t kVideoStep = 3003;   // 90 kHz ticks per frame at 29.97 fps
constexpr std::int64_t kAudioStep = 4180;   // 90 kHz ticks per 2048 samples at 44.1 kHz
constexpr std::uint32_t kAtracEsSize = 2112u, kAtracOutputSize = 8192u, kAvcEsSize = 2048u;

std::uint32_t big32(const std::uint8_t *p) { return (std::uint32_t{p[0]} << 24u) | (p[1] << 16u) | (p[2] << 8u) | p[3]; }

struct Movie {
    // From the PSMF header.
    std::uint32_t stream_offset{};
    std::uint32_t stream_size{};
    std::int64_t first_timestamp{90000};
    // Game-side structures.
    std::uint32_t ring{};          // SceMpegRingBuffer
    std::uint32_t pixel_format{3}; // 0 = 565, 1 = 5551, 2 = 4444, 3 = 8888
    // Received stream and demuxing.
    std::vector<std::uint8_t> stream;
    std::size_t demux_at{};
    std::uint64_t received{};
    std::vector<std::uint8_t> video_es, audio_es;
    bool audio_wanted{};
    // Decoders.
    AVCodecContext *video{};
    AVCodecParserContext *parser{};
    AVCodecContext *audio{};
    AVPacket *packet{};
    AVFrame *frame{};
    SwsContext *scaler{};
    bool video_flushed{};
    bool video_ended{};
    std::int64_t video_frames{}, audio_frames{};
    std::map<std::uint32_t, std::uint32_t> streams;  // stream id -> type
};

std::map<std::uint32_t, Movie> movies;  // by handle (the value the game's mpeg variable holds)
std::uint32_t next_stream_id = 0x100u;

Movie *movie_at(psprecomp::Runtime &rt, std::uint32_t mpeg_address) {
    if (mpeg_address == 0u) return nullptr;
    const auto it = movies.find(rt.memory().load32(mpeg_address));
    return it != movies.end() ? &it->second : nullptr;
}

void free_decoders(Movie &movie) {
    if (movie.video != nullptr) avcodec_free_context(&movie.video);
    if (movie.audio != nullptr) avcodec_free_context(&movie.audio);
    if (movie.parser != nullptr) { av_parser_close(movie.parser); movie.parser = nullptr; }
    if (movie.packet != nullptr) av_packet_free(&movie.packet);
    if (movie.frame != nullptr) av_frame_free(&movie.frame);
    if (movie.scaler != nullptr) { sws_freeContext(movie.scaler); movie.scaler = nullptr; }
}

bool stream_complete(const Movie &movie) { return movie.stream_size != 0u && movie.received >= movie.stream_size; }

// Bytes received and not yet split into video/audio: what still sits in the ring.
std::size_t remaining(const Movie &movie) { return movie.stream.size() - movie.demux_at; }

// --- Demuxing: one 2048-byte pack into the video and audio streams -----------

// A PES packet's payload, after its header (MPEG-2 style, as PSMF uses).
void take_pes(Movie &movie, const std::uint8_t *pes, std::size_t length, bool audio) {
    if (length < 3u) return;
    std::size_t at = 0u;
    if ((pes[0] & 0xC0u) == 0x80u) {
        at = 3u + pes[2];
    } else {
        while (at < length && pes[at] == 0xFFu) ++at;  // MPEG-1 stuffing
        if (at < length && (pes[at] & 0xC0u) == 0x40u) at += 2u;
        if (at < length) at += (pes[at] & 0x30u) == 0x30u ? 10u : (pes[at] & 0x20u) ? 5u : 1u;
    }
    if (audio) at += 4u;  // private stream: sub-stream id + 3 bytes
    if (at >= length) return;
    std::vector<std::uint8_t> &out = audio ? movie.audio_es : movie.video_es;
    if (audio && !movie.audio_wanted) return;
    out.insert(out.end(), pes + at, pes + length);
}

bool demux_pack(Movie &movie) {
    if (remaining(movie) < kPackSize) return false;
    const std::uint8_t *pack = movie.stream.data() + movie.demux_at;
    std::size_t at = 0u;
    while (at + 4u <= kPackSize) {
        if (pack[at] != 0u || pack[at + 1] != 0u || pack[at + 2] != 1u) { ++at; continue; }
        const std::uint8_t code = pack[at + 3];
        if (code == 0xBAu) {  // pack header
            if (at + 14u > kPackSize) break;
            at += 14u + (pack[at + 13] & 7u);
            continue;
        }
        if (at + 6u > kPackSize) break;
        const std::size_t length = (std::size_t{pack[at + 4]} << 8u) | pack[at + 5];
        const std::size_t body = at + 6u;
        const std::size_t end = std::min<std::size_t>(body + length, kPackSize);
        if (code == 0xE0u) take_pes(movie, pack + body, end - body, false);
        else if (code == 0xBDu) take_pes(movie, pack + body, end - body, true);
        at = end;
    }
    movie.demux_at += kPackSize;
    // Drop what has been split already, now and then.
    if (movie.demux_at >= (1u << 20u)) {
        movie.stream.erase(movie.stream.begin(), movie.stream.begin() + static_cast<std::ptrdiff_t>(movie.demux_at));
        movie.demux_at = 0u;
    }
    return true;
}

// --- Video -------------------------------------------------------------------

bool open_video(Movie &movie) {
    if (movie.video != nullptr) return true;
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (codec == nullptr) return false;
    movie.video = avcodec_alloc_context3(codec);
    movie.parser = av_parser_init(AV_CODEC_ID_H264);
    if (movie.packet == nullptr) movie.packet = av_packet_alloc();
    if (movie.frame == nullptr) movie.frame = av_frame_alloc();
    movie.video->flags |= AV_CODEC_FLAG_LOW_DELAY;
    return movie.video != nullptr && movie.parser != nullptr && avcodec_open2(movie.video, codec, nullptr) >= 0;
}

// Decode the next picture into movie.frame. False if there is none yet.
bool next_picture(Movie &movie) {
    if (!open_video(movie) || movie.video_ended) return false;
    for (int guard = 0; guard < 4096; ++guard) {
        const int got = avcodec_receive_frame(movie.video, movie.frame);
        if (got == 0) return true;
        if (got == AVERROR_EOF) { movie.video_ended = true; return false; }
        if (movie.video_flushed) { movie.video_ended = true; return false; }
        // Need input: cut one access unit out of the video stream.
        if (movie.video_es.empty() && !demux_pack(movie)) {
            if (!stream_complete(movie)) return false;  // wait for the game to put more packs
            std::uint8_t *data = nullptr;
            int size = 0;
            av_parser_parse2(movie.parser, movie.video, &data, &size, nullptr, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            if (size > 0 && av_new_packet(movie.packet, size) == 0) {
                std::memcpy(movie.packet->data, data, static_cast<std::size_t>(size));
                avcodec_send_packet(movie.video, movie.packet);
                av_packet_unref(movie.packet);
            }
            avcodec_send_packet(movie.video, nullptr);
            movie.video_flushed = true;
            continue;
        }
        while (!movie.video_es.empty()) {
            std::uint8_t *data = nullptr;
            int size = 0;
            const int used = av_parser_parse2(movie.parser, movie.video, &data, &size, movie.video_es.data(),
                                              static_cast<int>(movie.video_es.size()), AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            // `data` may point into video_es itself: copy the picture out before
            // dropping the consumed bytes.
            bool sent = false;
            if (size > 0 && av_new_packet(movie.packet, size) == 0) {
                std::memcpy(movie.packet->data, data, static_cast<std::size_t>(size));
                avcodec_send_packet(movie.video, movie.packet);
                av_packet_unref(movie.packet);
                sent = true;
            }
            movie.video_es.erase(movie.video_es.begin(), movie.video_es.begin() + std::max(used, 0));
            if (sent || used <= 0) break;
        }
    }
    return false;
}

// Copy the picture into the game's buffer, `width` pixels per row.
void write_picture(psprecomp::Runtime &rt, Movie &movie, std::uint32_t destination, std::uint32_t width) {
    const AVFrame *f = movie.frame;
    static bool logged = false;
    if (!logged) {
        logged = true;
        std::cerr << "[mpeg] picture " << f->width << "x" << f->height << " format=" << f->format
                  << " into width " << width << " pixel format " << movie.pixel_format << " at "
                  << psprecomp::hex32(destination) << "\n";
    }
    const int w = std::min(f->width, static_cast<int>(width));
    const int h = std::min(f->height, 272);
    const AVPixelFormat format = movie.pixel_format == 0u ? AV_PIX_FMT_BGR565LE
                               : movie.pixel_format == 1u ? AV_PIX_FMT_BGR555LE
                               : movie.pixel_format == 2u ? AV_PIX_FMT_BGR444LE
                                                          : AV_PIX_FMT_RGBA;
    const int bytes = movie.pixel_format == 3u ? 4 : 2;
    std::uint8_t *out = rt.memory().raw_pointer(destination, width * static_cast<std::uint32_t>(h * bytes));
    if (out == nullptr || w <= 0) return;
    movie.scaler = sws_getCachedContext(movie.scaler, f->width, f->height, static_cast<AVPixelFormat>(f->format), w, h,
                                        format, SWS_POINT, nullptr, nullptr, nullptr);
    if (movie.scaler == nullptr) return;
    std::uint8_t *planes[4]{out, nullptr, nullptr, nullptr};
    int strides[4]{static_cast<int>(width) * bytes, 0, 0, 0};
    sws_scale(movie.scaler, f->data, f->linesize, 0, f->height, planes, strides);
    if (movie.pixel_format == 1u) {  // 5551: set the alpha bit
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) out[(static_cast<std::size_t>(y) * width + x) * 2 + 1] |= 0x80u;
    }
}

// --- Audio -------------------------------------------------------------------

// One ATRAC3plus frame (with its 8-byte PSMF header) decoded to 2048 stereo samples.
bool next_sound(Movie &movie, std::int16_t *out) {
    for (int guard = 0; guard < 64; ++guard) {
        std::vector<std::uint8_t> &es = movie.audio_es;
        // Find the frame header (0x0F 0xD0).
        std::size_t start = 0u;
        while (start + 1u < es.size() && !(es[start] == 0x0Fu && es[start + 1] == 0xD0u)) ++start;
        if (start > 0u) es.erase(es.begin(), es.begin() + static_cast<std::ptrdiff_t>(start));
        if (es.size() >= 8u) {
            const std::uint32_t frame_bytes = ((((es[2] & 3u) << 8u) | es[3]) * 8u) + 8u;
            const int channels = std::max(1, (es[2] >> 2u) & 7);
            if (es.size() >= 8u + frame_bytes) {
                if (movie.audio == nullptr) {
                    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_ATRAC3P);
                    movie.audio = avcodec_alloc_context3(codec);
                    av_channel_layout_default(&movie.audio->ch_layout, channels);
                    movie.audio->sample_rate = 44100;
                    movie.audio->block_align = static_cast<int>(frame_bytes);
                    if (avcodec_open2(movie.audio, codec, nullptr) < 0) avcodec_free_context(&movie.audio);
                    if (movie.packet == nullptr) movie.packet = av_packet_alloc();
                    if (movie.frame == nullptr) movie.frame = av_frame_alloc();
                }
                bool ok = false;
                if (movie.audio != nullptr && av_new_packet(movie.packet, static_cast<int>(frame_bytes)) == 0) {
                    std::memcpy(movie.packet->data, es.data() + 8, frame_bytes);
                    if (avcodec_send_packet(movie.audio, movie.packet) >= 0 &&
                        avcodec_receive_frame(movie.audio, movie.frame) == 0) {
                        const AVFrame *f = movie.frame;
                        const int n = std::min(f->nb_samples, 2048);
                        const int chans = f->ch_layout.nb_channels;
                        for (int i = 0; i < n; ++i)
                            for (int c = 0; c < 2; ++c) {
                                const int source = std::min(c, chans - 1);
                                const float v = f->format == AV_SAMPLE_FMT_FLTP
                                    ? reinterpret_cast<const float *>(f->extended_data[source])[i]
                                    : reinterpret_cast<const float *>(f->extended_data[0])[i * chans + source];
                                out[i * 2 + c] = static_cast<std::int16_t>(std::clamp(v * 32768.0f, -32768.0f, 32767.0f));
                            }
                        av_frame_unref(movie.frame);
                        ok = true;
                    }
                    av_packet_unref(movie.packet);
                }
                es.erase(es.begin(), es.begin() + static_cast<std::ptrdiff_t>(8u + frame_bytes));
                return ok;
            }
        }
        if (!demux_pack(movie)) return false;
    }
    return false;
}

// --- The ring buffer ---------------------------------------------------------
// SceMpegRingBuffer: packets, packetsRead, packetsWritePos, packetsAvail,
// packetSize, data, callback, callbackArg, dataUpperBound, semaId, mpeg.

void update_ring_space(psprecomp::Runtime &rt, const Movie &movie) {
    if (movie.ring == 0u) return;
    const std::uint32_t packets = rt.memory().load32(movie.ring);
    const auto held = static_cast<std::uint32_t>(std::min<std::size_t>(remaining(movie) / kPackSize, packets));
    rt.memory().store32(movie.ring + 12u, held);  // packetsAvail = packs still in the ring
}

// A timestamp in an SceMpegAu: the high word first, then the low word (the game
// reads the low word at +4 and takes 0xFFFFFFFF there as "no timestamp").
void store64(psprecomp::Runtime &rt, std::uint32_t address, std::int64_t value) {
    rt.memory().store32(address, static_cast<std::uint32_t>(static_cast<std::uint64_t>(value) >> 32u));
    rt.memory().store32(address + 4u, static_cast<std::uint32_t>(value));
}

// SceMpegAu: pts (high, low), dts (high, low), esBuffer, esSize.
void write_au(psprecomp::Runtime &rt, std::uint32_t au, std::int64_t pts, std::int64_t dts) {
    if (au == 0u) return;
    store64(rt, au, pts);
    store64(rt, au + 8u, dts);
}

void ok(psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); }

// PSPRECOMP_MPEG_LOG: one line per movie call (what the game asked, what it got).
bool trace_on() {
    static const bool on = std::getenv("PSPRECOMP_MPEG_LOG") != nullptr;
    return on;
}
void trace(const char *what, const psprecomp::AllegrexContext &ctx, const Movie *movie) {
    if (!trace_on()) return;
    std::cerr << "[mpeg] " << what << " -> " << psprecomp::hex32(ctx.gpr[2]);
    if (movie != nullptr)
        std::cerr << " received=" << movie->received << "/" << movie->stream_size << " ring=" << remaining(*movie) / kPackSize
                  << " video_es=" << movie->video_es.size() << " audio_es=" << movie->audio_es.size()
                  << " frames=" << movie->video_frames << "/" << movie->audio_frames << (movie->video_ended ? " ended" : "");
    std::cerr << "\n";
}

}  // namespace

void register_mpeg_hle(psprecomp::Runtime &rt) {
    const auto succeed = [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ok(ctx); };
    rt.register_hle("sceMpeg", 0x682A619Bu, succeed);  // sceMpegInit
    rt.register_hle("sceMpeg", 0x874624D6u, succeed);  // sceMpegFinish
    rt.register_hle("sceMpeg", 0x13407F13u, succeed);  // sceMpegRingbufferDestruct
    rt.register_hle("sceMpeg", 0x4571CC64u, succeed);  // sceMpegAvcDecodeFlush
    rt.register_hle("sceMpeg", 0xCEB870B1u, succeed);  // sceMpegFreeAvcEsBuf
    rt.register_hle("sceMpeg", 0x591A4AA2u, succeed);  // sceMpegUnRegistStream
    rt.register_hle("sceMpeg", 0xC132E22Fu,  // sceMpegQueryMemSize
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0x10000u); });
    rt.register_hle("sceMpeg", 0xD7A29F46u,  // sceMpegRingbufferQueryMemSize(packets)
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, ctx.gpr[4] * (104u + 2048u)); });
    rt.register_hle("sceMpeg", 0xA780CF7Eu,  // sceMpegMallocAvcEsBuf
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 1u); });
    rt.register_hle("sceMpeg", 0xF8DCB679u,  // sceMpegQueryAtracEsSize(mpeg, esSize*, outSize*)
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], kAtracEsSize);
            if (ctx.gpr[6] != 0u) rt.memory().store32(ctx.gpr[6], kAtracOutputSize);
            ok(ctx);
        });
    // sceMpegRingbufferConstruct(ring, packets, data, size, callback, argument).
    rt.register_hle("sceMpeg", 0x37295ED8u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t ring = ctx.gpr[4];
            auto &m = rt.memory();
            m.store32(ring, ctx.gpr[5]);
            m.store32(ring + 4u, 0u);
            m.store32(ring + 8u, 0u);
            m.store32(ring + 12u, 0u);
            m.store32(ring + 16u, kPackSize);
            m.store32(ring + 20u, ctx.gpr[6]);
            m.store32(ring + 24u, ctx.gpr[8]);
            m.store32(ring + 28u, ctx.gpr[9]);
            m.store32(ring + 32u, ctx.gpr[6] + ctx.gpr[5] * kPackSize);
            m.store32(ring + 40u, 0u);
            ok(ctx);
        });
    // sceMpegCreate(mpeg*, data, size, ring, frameWidth, mode, ddrTop).
    rt.register_hle("sceMpeg", 0xD8C5F121u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t handle = ctx.gpr[5] + 0x30u;
            auto &m = rt.memory();
            m.store32(ctx.gpr[4], handle);
            std::uint8_t *sign = m.raw_pointer(handle, 12u);
            if (sign != nullptr) std::memcpy(sign, "LIBMPEG\0" "001\0", 12u);
            m.store32(handle + 12u, 0xFFFFFFFFu);
            m.store32(handle + 16u, ctx.gpr[7]);
            if (ctx.gpr[7] != 0u) {
                m.store32(handle + 20u, m.load32(ctx.gpr[7] + 32u));
                m.store32(ctx.gpr[7] + 40u, ctx.gpr[4]);  // ring->mpeg
            }
            if (auto old = movies.find(handle); old != movies.end()) free_decoders(old->second);
            movies[handle] = Movie{};
            movies[handle].ring = ctx.gpr[7];
            std::cerr << "[mpeg] create handle=" << psprecomp::hex32(handle) << "\n";
            ok(ctx);
        });
    // sceMpegDelete(mpeg*).
    rt.register_hle("sceMpeg", 0x606A4649u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const auto it = movies.find(rt.memory().load32(ctx.gpr[4]));
            if (it != movies.end()) { free_decoders(it->second); movies.erase(it); }
            ok(ctx);
        });
    // sceMpegQueryStreamOffset(mpeg*, header, offset*) / sceMpegQueryStreamSize(header, size*).
    rt.register_hle("sceMpeg", 0x21FF80E4u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            Movie *movie = movie_at(rt, ctx.gpr[4]);
            const std::uint8_t *header = rt.memory().raw_pointer(ctx.gpr[5], 0x60u);
            if (movie == nullptr || header == nullptr || big32(header) != 0x50534D46u) {  // "PSMF" read big-endian
                if (ctx.gpr[6] != 0u) rt.memory().store32(ctx.gpr[6], 0u);
                ctx.set_gpr(2, kErrorInvalidValue);
                return;
            }
            movie->stream_offset = big32(header + 8);
            movie->stream_size = big32(header + 12);
            std::int64_t first = 0;
            for (int i = 0; i < 6; ++i) first = (first << 8) | header[0x54 + i];
            movie->first_timestamp = first != 0 ? first : 90000;
            if (ctx.gpr[6] != 0u) rt.memory().store32(ctx.gpr[6], movie->stream_offset);
            std::cerr << "[mpeg] movie: stream at " << movie->stream_offset << ", " << movie->stream_size << " bytes\n";
            ok(ctx);
        });
    rt.register_hle("sceMpeg", 0x611E9E11u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint8_t *header = rt.memory().raw_pointer(ctx.gpr[4], 16u);
            if (header == nullptr || big32(header) != 0x50534D46u) { ctx.set_gpr(2, kErrorInvalidValue); return; }
            if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], big32(header + 12));
            ok(ctx);
        });
    // sceMpegRegistStream(mpeg*, type, number): 0 = video, 1 = ATRAC audio.
    rt.register_hle("sceMpeg", 0x42560F23u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            Movie *movie = movie_at(rt, ctx.gpr[4]);
            if (movie == nullptr) { ctx.set_gpr(2, 0xFFFFFFFFu); return; }
            const std::uint32_t id = next_stream_id++;
            movie->streams[id] = ctx.gpr[5];
            if (ctx.gpr[5] == 1u || ctx.gpr[5] == 15u) movie->audio_wanted = true;
            ctx.set_gpr(2, id);
        });
    // sceMpegInitAu(mpeg*, esBuffer, au*).
    rt.register_hle("sceMpeg", 0x167AFD9Eu,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t au = ctx.gpr[6];
            if (au != 0u) {
                const bool video = ctx.gpr[5] >= 1u && ctx.gpr[5] <= 2u;
                write_au(rt, au, 0, video ? 0 : -1);
                rt.memory().store32(au + 16u, 0u);
                rt.memory().store32(au + 20u, video ? kAvcEsSize : kAtracEsSize);
            }
            ok(ctx);
        });
    // sceMpegAvcDecodeMode(mpeg*, mode*): mode = {unknown, pixel format}.
    rt.register_hle("sceMpeg", 0xA11C7026u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            Movie *movie = movie_at(rt, ctx.gpr[4]);
            if (movie != nullptr && ctx.gpr[5] != 0u) {
                const std::uint32_t format = rt.memory().load32(ctx.gpr[5] + 4u);
                if (format <= 3u) movie->pixel_format = format;
            }
            ok(ctx);
        });
    // sceMpegRingbufferAvailableSize(ring): free packs.
    rt.register_hle("sceMpeg", 0xB5F6DC87u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t ring = ctx.gpr[4];
            const std::uint32_t mpeg = rt.memory().load32(ring + 40u);
            Movie *movie = movie_at(rt, mpeg);
            if (movie != nullptr) { movie->ring = ring; update_ring_space(rt, *movie); }
            const std::uint32_t packets = rt.memory().load32(ring);
            ctx.set_gpr(2, packets - std::min(packets, rt.memory().load32(ring + 12u)));
        });
    // sceMpegRingbufferPut(ring, packs, available): the game's callback reads
    // the file into the ring; we copy what it read into our stream.
    rt.register_hle("sceMpeg", 0xB240A59Eu,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t ring = ctx.gpr[4];
            auto &m = rt.memory();
            const auto packets = static_cast<std::int32_t>(m.load32(ring));
            Movie *movie = movie_at(rt, m.load32(ring + 40u));
            if (movie == nullptr || packets <= 0) { ctx.set_gpr(2, kErrorInvalidValue); trace("RingbufferPut", ctx, movie); return; }
            movie->ring = ring;
            update_ring_space(rt, *movie);
            std::int32_t wanted = std::min(static_cast<std::int32_t>(ctx.gpr[5]), static_cast<std::int32_t>(ctx.gpr[6]));
            wanted = std::min(wanted, packets - static_cast<std::int32_t>(m.load32(ring + 12u)));
            std::int32_t added_total = 0;
            const std::uint32_t data = m.load32(ring + 20u), callback = m.load32(ring + 24u), argument = m.load32(ring + 28u);
            while (wanted > 0 && callback != 0u) {
                const std::int32_t write_at = static_cast<std::int32_t>(m.load32(ring + 8u)) % packets;
                const std::int32_t chunk = std::min(wanted, packets - write_at);
                const std::uint32_t destination = data + static_cast<std::uint32_t>(write_at) * kPackSize;
                const GuestCallResult result = host_call_guest(rt, ctx, callback,
                    {destination, static_cast<std::uint32_t>(chunk), argument});
                const auto added = std::min(static_cast<std::int32_t>(result.v0), chunk);
                if (!result.ok || added <= 0) break;
                const std::uint8_t *bytes = m.raw_pointer(destination, static_cast<std::uint32_t>(added) * kPackSize);
                if (bytes != nullptr) movie->stream.insert(movie->stream.end(), bytes, bytes + added * kPackSize);
                // PSPRECOMP_MPEG_DUMP=<file>: append every pack the game puts (debugging).
                if (const char *dump = std::getenv("PSPRECOMP_MPEG_DUMP"); dump != nullptr && bytes != nullptr) {
                    if (std::FILE *f = std::fopen(dump, "ab")) {
                        std::fwrite(bytes, kPackSize, static_cast<std::size_t>(added), f);
                        std::fclose(f);
                    }
                }
                movie->received += static_cast<std::uint64_t>(added) * kPackSize;
                m.store32(ring + 4u, m.load32(ring + 4u) + static_cast<std::uint32_t>(added));
                m.store32(ring + 8u, m.load32(ring + 8u) + static_cast<std::uint32_t>(added));
                added_total += added;
                wanted -= added;
                if (added < chunk) break;
            }
            update_ring_space(rt, *movie);
            ctx.set_gpr(2, static_cast<std::uint32_t>(added_total));
            trace("RingbufferPut", ctx, movie);
        });
    // sceMpegGetAvcAu(mpeg*, stream, au*, attr*).
    rt.register_hle("sceMpeg", 0xFE246728u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            Movie *movie = movie_at(rt, ctx.gpr[4]);
            if (movie == nullptr) { ctx.set_gpr(2, 0xFFFFFFFFu); trace("GetAvcAu", ctx, movie); return; }
            const std::int64_t pts = movie->first_timestamp + movie->video_frames * kVideoStep;
            if (movie->received == 0u) { write_au(rt, ctx.gpr[6], 0, 0); ctx.set_gpr(2, kErrorNoData); trace("GetAvcAu", ctx, movie); return; }
            const bool ended = movie->video_ended || (stream_complete(*movie) && remaining(*movie) == 0u &&
                                                      movie->video_es.empty() && movie->video_flushed);
            write_au(rt, ctx.gpr[6], pts, ended ? -1 : pts - kVideoStep);
            if (ended) { ctx.set_gpr(2, kErrorNoData); trace("GetAvcAu", ctx, movie); return; }
            if (ctx.gpr[7] != 0u) rt.memory().store32(ctx.gpr[7], 1u);
            ok(ctx);
            trace("GetAvcAu", ctx, movie);
        });
    // sceMpegAvcDecode(mpeg*, au*, frameWidth, buffer**, gotPicture*).
    rt.register_hle("sceMpeg", 0x0E3C2E9Du,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            Movie *movie = movie_at(rt, ctx.gpr[4]);
            if (movie == nullptr) { ctx.set_gpr(2, 0xFFFFFFFFu); trace("AvcDecode", ctx, movie); return; }
            const std::uint32_t destination = ctx.gpr[7] != 0u ? rt.memory().load32(ctx.gpr[7]) : 0u;
            std::uint32_t got = 0u;
            if (next_picture(*movie)) {
                if (destination != 0u) write_picture(rt, *movie, destination, ctx.gpr[6]);
                av_frame_unref(movie->frame);
                ++movie->video_frames;
                got = 1u;
            }
            if (ctx.gpr[5] != 0u) write_au(rt, ctx.gpr[5], movie->first_timestamp + movie->video_frames * kVideoStep,
                                           movie->first_timestamp + (movie->video_frames - 1) * kVideoStep);
            if (ctx.gpr[8] != 0u) rt.memory().store32(ctx.gpr[8], got);
            update_ring_space(rt, *movie);
            ok(ctx);
            trace("AvcDecode", ctx, movie);
        });
    // sceMpegGetAtracAu(mpeg*, stream, au*, attr*).
    rt.register_hle("sceMpeg", 0xE1CE83A7u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            Movie *movie = movie_at(rt, ctx.gpr[4]);
            if (movie == nullptr) { ctx.set_gpr(2, 0xFFFFFFFFu); trace("GetAtracAu", ctx, movie); return; }
            movie->audio_wanted = true;
            const std::int64_t pts = movie->first_timestamp + movie->audio_frames * kAudioStep;
            const bool none = movie->received == 0u ||
                (stream_complete(*movie) && remaining(*movie) == 0u && movie->audio_es.size() < 8u);
            write_au(rt, ctx.gpr[6], pts, none ? -1 : pts);
            if (none) { ctx.set_gpr(2, kErrorNoData); trace("GetAtracAu", ctx, movie); return; }
            if (ctx.gpr[7] != 0u) rt.memory().store32(ctx.gpr[7], 0u);
            ok(ctx);
            trace("GetAtracAu", ctx, movie);
        });
    // sceMpegAtracDecode(mpeg*, au*, buffer, init): 2048 stereo samples.
    rt.register_hle("sceMpeg", 0x800C44DFu,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            Movie *movie = movie_at(rt, ctx.gpr[4]);
            if (movie == nullptr) { ctx.set_gpr(2, 0xFFFFFFFFu); trace("AtracDecode", ctx, movie); return; }
            auto *out = reinterpret_cast<std::int16_t *>(rt.memory().raw_pointer(ctx.gpr[6], kAtracOutputSize));
            if (out != nullptr) {
                std::memset(out, 0, kAtracOutputSize);
                if (next_sound(*movie, out)) ++movie->audio_frames;
            }
            if (ctx.gpr[5] != 0u) write_au(rt, ctx.gpr[5], movie->first_timestamp + movie->audio_frames * kAudioStep,
                                           movie->first_timestamp + movie->audio_frames * kAudioStep);
            update_ring_space(rt, *movie);
            ok(ctx);
            trace("AtracDecode", ctx, movie);
        });
}

}  // namespace spongebob
