#pragma once
// Floor select for Rengoku II (F1 > Game > Floor select).
//
// How the game knows where the player is ([0x0892F2B8] + 0x40, NOTES 2026-12-19):
//   +0x04 scene now, +0x08 scene asked for (2 = walking around, 9 = fade-out,
//         7 and 6 = load another floor, 8 = load a room, 0x0C = terminal);
//   +0x0C tower (1 = the story, 2-4 = H.E.A.V.E.N.-A/B/C, 5 = versus),
//   +0x10 floor (index of its data), +0x14 room;
//   +0x1C/+0x20/+0x24 where the next fade-out goes (tower, floor, room).
// Doors and the terminal write the destination and ask for scene 9 (0x088BCAA4);
// the select does the same, so the game loads the floor its own way.
// It does not touch the story's progress: bosses, doors and items stay as saved.

#include "psprecomp/runtime.hpp"

#include <cstdint>
#include <string>

namespace spongebob {

inline constexpr std::uint32_t kStoryTower = 1u;
inline constexpr std::uint32_t kHeavenA = 2u, kHeavenB = 3u, kHeavenC = 4u;

// Floors the select offers in a tower (0 for versus and unknown towers).
[[nodiscard]] std::uint32_t floor_count(std::uint32_t tower);
// "Floor 3 boss: Minos", "Floor 45"...
[[nodiscard]] std::string floor_name(std::uint32_t tower, std::uint32_t floor);
[[nodiscard]] std::string tower_name(std::uint32_t tower);

struct FloorPlace {
    std::uint32_t tower, floor, room;
    bool walking;  // in a room, free to move (the select only works then)
};
[[nodiscard]] FloorPlace floor_here();

// Go to that floor at the next moment the player is walking around (any thread).
void floor_request(std::uint32_t tower, std::uint32_t floor);
[[nodiscard]] bool floor_request_pending();

// Once per VBlank, on the game's thread. PSPRECOMP_FLOOR_LOG prints every change of
// place; PSPRECOMP_FLOOR_AT=<frame>:<tower>.<floor>[,...] asks for floors (tests).
void floor_tick(psprecomp::Runtime &rt, std::uint64_t frame);

}  // namespace spongebob
