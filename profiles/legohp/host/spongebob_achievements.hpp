#pragma once
// Spooky Cerberus's own achievements (F1 > Game > Achievements), from Ocean Crab's: goals the
// port adds, checked every VBlank from what rengoku_game.hpp reads (floors reached, bosses
// beaten, H.E.A.V.E.N., health) and from the port's features (photo mode, the speedrun
// timer). Unlocked ones are kept in <data>/achievements.txt (PSPRECOMP_ACHIEVEMENTS=<file>)
// with their date; a banner shows each new one for a few seconds. Nothing unlocks in a run
// where the floor select was used (game_run_is_practice). PSPRECOMP_ACHIEVEMENTS_LOG traces.

namespace spongebob {

struct GameView;

// Every VBlank (rengoku_game_tick).
void achievements_tick(const GameView &view);

// The speedrun timer started in Primordium (true) or was reset (false).
void achievements_note_speedrun(bool running_from_the_start);

// Whether a banner is up (the menu then draws even when closed).
[[nodiscard]] bool achievements_banner_visible();
void achievements_overlay();

// F1 > Game > Achievements.
void achievements_menu();

}  // namespace spongebob
