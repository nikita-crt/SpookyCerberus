#pragma once
// The museum's sound test: the game's music (catalog.hpp) and its sound effects,
// 119 VAG sounds (Sony's ADPCM) one after another in one archive file, each
// with its 48-byte "VAGp" header: data size (big-endian u32 at +0x0C), rate
// (+0x10) and its file name (+0x20, "001_decision.wav").

#include "archive.hpp"
#include "catalog.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace spookycerberus {

struct SoundEntry {
    std::string name;
    bool music{};           // an ATRAC3plus track, else a VAG effect
    int number{};           // archive file (-1 for a loose file on the disc)
    std::uint32_t offset{}, size{};
    std::uint32_t rate{};
    double seconds{};       // effects only
    std::string code;       // music: the program's name for it (BGM_BOSS)
    std::filesystem::path file;  // loose file on the disc (LEGO Harry Potter's music/*.at3); empty: in archive
};

struct Sound {
    std::uint32_t rate{};
    std::vector<std::int16_t> samples;  // mono
};

// The music, then the effects.
std::vector<SoundEntry> find_sounds(GameArchive &archive, const std::vector<MusicTrack> &music);
std::optional<Sound> decode_vag(const std::uint8_t *data, std::size_t size);
// Stereo at the mixer's rate.
std::vector<float> sound_for_mixer(const Sound &sound);
// A RIFF WAVE file (16-bit PCM, mono).
std::vector<std::uint8_t> wave_file(const Sound &sound);

}  // namespace spookycerberus
