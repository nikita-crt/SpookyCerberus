#pragma once
// Speedrun timer ([Speedrun], F1 > Game > Speedrun): an on-screen timer with real time and
// time spent walking (no menus, scenes or loading), a split at every floor change and the
// run's end in Beatrice's meadow (after Gryphus). It starts the first time the player walks
// after a reset (New Game: Primordium; any floor for practice). With [Speedrun] LiveSplit =
// <host:port> (LiveSplit Server, default port 16834) it also drives LiveSplit.

#include <string>

namespace spongebob {

struct GameView;
struct SpeedrunConfiguration;

// One [Speedrun] key (lowercase). False if unknown or out of range.
bool apply_speedrun_key(SpeedrunConfiguration &settings, const std::string &key, const std::string &value);

// Every VBlank (rengoku_game_tick).
void speedrun_tick(const GameView &view);

// Whether the timer is drawn (the menu then draws even when closed).
[[nodiscard]] bool speedrun_overlay_visible();
void speedrun_overlay();

// F1 > Game > Speedrun.
void speedrun_menu();

}  // namespace spongebob
