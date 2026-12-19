#pragma once
// What Spooky Cerberus knows about Rengoku II's memory (the player, the floor, the run),
// read once per VBlank on the game's thread, for Discord, achievements, the speedrun
// timer and the controls. Nothing here writes to the game.
//
// The game keeps its state behind [0x0892F2B8] (0x08AB4040 in practice; NOTES 2026-12-19):
//   +0x040  where the player is (rengoku_floor.hpp: scene, tower, floor, room)
//   +0x2C0  the player's character (RenChara.c, made by 0x088A8B90):
//           +0x040 position x, y, z (floats)       +0x050/+0x058 direction of the last move (sin, cos)
//           +0x4F8 health, +0x4FC most health       +0xB62 facing (u16, 0x10000 = a full turn)

#include "psprecomp/runtime.hpp"

#include <cstdint>

namespace spongebob {

struct GameView {
    bool valid = false;    // the state block exists (after the boot)
    std::uint32_t scene = 0u, tower = 0u, floor = 0u, room = 0u;
    bool walking = false;  // scene 2: in a room, free to move
    std::int32_t health = 0, health_max = 0;
    float x = 0.f, y = 0.f, z = 0.f;
    std::uint16_t facing = 0u;
};

// The latest view (the game's thread updates it every VBlank).
[[nodiscard]] GameView game_view();

// Whether the floor select (or anything else that jumps around) was used this run:
// achievements and the speedrun timer then stop counting until the game restarts.
[[nodiscard]] bool game_run_is_practice();
void game_mark_practice();

// Once per VBlank, on the game's thread. Also drives Discord, the achievements and the
// speedrun timer. PSPRECOMP_PLAYER_LOG prints the player every second;
// PSPRECOMP_RAM_DUMP=<frame>,...[:<dir>] saves the game's RAM (0x08800000-0x0A000000) at
// those frames, to compare them (research).
// PSPRECOMP_RAM_DUMP / PSPRECOMP_POKE16 only.
void research_tick(psprecomp::Runtime &rt, std::uint64_t frame);
void rengoku_game_tick(psprecomp::Runtime &rt, std::uint64_t frame);

}  // namespace spongebob
