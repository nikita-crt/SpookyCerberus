#pragma once
// Rengoku II's controls, made friendlier (F1 > Settings > Controls > Rengoku II):
//
// - Western buttons ([Controls] WesternButtons): Cross accepts and Circle goes back, as
//   in Western PSP games (Rengoku II uses the Japanese layout everywhere). The game's
//   on-screen prompts still show the PSP's own buttons.
// - Modern controls ([Controls] ModernControlScheme), only while walking around:
//   the left stick moves without turning (forward, back and sideways: the game's own
//   strafe, as when R is held), the right stick turns (and the camera follows: it sits
//   behind the robot). The D-pad keeps the original controls (left/right turn).
//   Turning writes the robot's facing (player +0xB64...; rengoku_game.hpp), at
//   [Controls] CameraStickSpeed % of one turn a second.
//
// Recordings (PSPRECOMP_INPUT_RECORD) keep the controller as it was: replay them with
// the same two settings.

#include "psprecomp/runtime.hpp"

#include <cstdint>

namespace spongebob {

// What the game reads from the pad, changed by the settings above (on the game's thread,
// at every pad read). `walking`: the player is in a room, free to move.
void controls_adjust_pad(bool walking, std::uint32_t &buttons, std::uint8_t &lx, std::uint8_t &ly,
                         std::uint8_t rx, std::uint8_t ry);

// Once per VBlank, on the game's thread: the right stick turns the robot.
void controls_tick(psprecomp::Runtime &rt);

}  // namespace spongebob
