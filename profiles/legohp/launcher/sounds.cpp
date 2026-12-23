#include "sounds.hpp"

#include "media.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace spookycerberus {
namespace {

std::uint32_t be32(const std::uint8_t *p) { return (std::uint32_t{p[0]} << 24u) | (p[1] << 16u) | (p[2] << 8u) | p[3]; }

void put(std::vector<std::uint8_t> &out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

// "012_menu_open.wav" -> "menu open (12)".
std::string effect_name(std::string file) {
    if (const std::size_t dot = file.rfind('.'); dot != std::string::npos) file.resize(dot);
    std::string number;
    if (const std::size_t cut = file.find('_'); cut != std::string::npos && cut > 0u &&
        std::all_of(file.begin(), file.begin() + static_cast<long>(cut), [](char c) { return c >= '0' && c <= '9'; })) {
        number = file.substr(0, cut);
        file = file.substr(cut + 1u);
        number.erase(0, std::min(number.find_first_not_of('0'), number.size() - 1u));
    }
    std::replace(file.begin(), file.end(), '_', ' ');
    return number.empty() ? file : file + " (" + number + ")";
}

}  // namespace

std::vector<SoundEntry> find_sounds(GameArchive &archive, const std::vector<MusicTrack> &music) {
    std::vector<SoundEntry> out;
    for (const MusicTrack &track : music)
        if (track.number >= 0) out.push_back({track.title, true, track.number, 0u, 0u, 44100u, 0.0, track.code, {}});
    for (const ArchiveEntry &file : archive.entries()) {
        if (!file.is("VAGp")) continue;
        const std::vector<std::uint8_t> bytes = archive.read(file);
        const std::string_view all(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        for (std::size_t at = all.find("VAGp"); at != std::string_view::npos; at = all.find("VAGp", at + 4u)) {
            if (at + 0x30u > bytes.size()) break;
            const std::uint8_t *head = bytes.data() + at;
            const std::uint32_t size = be32(head + 0x0C), rate = std::clamp<std::uint32_t>(be32(head + 0x10), 4000u, 96000u);
            if (at + 0x30u + size > bytes.size()) continue;
            const std::string name(reinterpret_cast<const char *>(head + 0x20), strnlen(reinterpret_cast<const char *>(head + 0x20), 16));
            out.push_back({effect_name(name.empty() ? "sound" : name), false, file.number, static_cast<std::uint32_t>(at),
                           0x30u + size, rate, size / 16.0 * 28.0 / rate, {}, {}});
            at += 0x30u + size - 4u;
        }
    }
    return out;
}

std::optional<Sound> decode_vag(const std::uint8_t *data, std::size_t size) {
    if (size < 0x30u || std::memcmp(data, "VAGp", 4) != 0) return std::nullopt;
    Sound sound;
    sound.rate = std::clamp<std::uint32_t>(be32(data + 0x10), 4000u, 96000u);
    const std::size_t end = std::min<std::size_t>(size, 0x30u + be32(data + 0x0C));
    static constexpr int kFilter0[5] = {0, 60, 115, 98, 122}, kFilter1[5] = {0, 0, -52, -55, -60};
    int history1 = 0, history2 = 0;
    for (std::size_t block = 0x30u; block + 16u <= end; block += 16u) {
        const unsigned header = data[block], flags = data[block + 1u];
        if (flags == 7u) break;
        const int shift = static_cast<int>(header & 0x0Fu), filter = std::min(4, static_cast<int>(header >> 4u));
        for (int i = 0; i < 28; ++i) {
            const unsigned byte = data[block + 2u + static_cast<std::size_t>(i / 2)];
            int sample = static_cast<std::int16_t>(static_cast<std::uint16_t>(((i & 1) != 0 ? byte >> 4u : byte & 0x0Fu) << 12u));
            sample >>= shift;
            sample += (history1 * kFilter0[filter] + history2 * kFilter1[filter] + 32) / 64;
            sample = std::clamp(sample, -32768, 32767);
            history2 = history1;
            history1 = sample;
            sound.samples.push_back(static_cast<std::int16_t>(sample));
        }
        if (flags == 1u) break;
    }
    if (sound.samples.empty()) return std::nullopt;
    return sound;
}

std::vector<float> sound_for_mixer(const Sound &sound) {
    std::vector<float> out;
    if (sound.samples.size() < 2u) return out;
    const double step = static_cast<double>(sound.rate) / kMixRate;
    const auto frames = static_cast<std::size_t>(static_cast<double>(sound.samples.size() - 1u) / step);
    out.reserve(frames * 2u);
    for (std::size_t i = 0; i < frames; ++i) {
        const double at = static_cast<double>(i) * step;
        const auto index = static_cast<std::size_t>(at);
        const auto t = static_cast<float>(at - static_cast<double>(index));
        const float a = sound.samples[index] / 32768.f, b = sound.samples[index + 1u] / 32768.f;
        const float value = a + (b - a) * t;
        out.push_back(value);
        out.push_back(value);
    }
    return out;
}

std::vector<std::uint8_t> wave_file(const Sound &sound) {
    std::vector<std::uint8_t> out{'R', 'I', 'F', 'F'};
    const auto bytes = static_cast<std::uint32_t>(sound.samples.size() * 2u);
    put(out, 36u + bytes, 4);
    for (const char c : std::string_view("WAVEfmt ")) out.push_back(static_cast<std::uint8_t>(c));
    put(out, 16u, 4);
    put(out, 1u, 2);  // PCM
    put(out, 1u, 2);  // mono
    put(out, sound.rate, 4);
    put(out, sound.rate * 2u, 4);
    put(out, 2u, 2);
    put(out, 16u, 2);
    for (const char c : std::string_view("data")) out.push_back(static_cast<std::uint8_t>(c));
    put(out, bytes, 4);
    for (const std::int16_t sample : sound.samples) put(out, static_cast<std::uint16_t>(sample), 2);
    return out;
}

}  // namespace spookycerberus
