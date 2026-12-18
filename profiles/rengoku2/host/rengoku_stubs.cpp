// Rengoku II: stand-ins for the SpongeBob-only modules the shared runtime still
// calls (co-op, cheats, the world scanner, levels, music, subtitles...). They do
// nothing and report "off", so the shared code paths behave as with the feature
// disabled. Each one goes away when its caller is cut down for Rengoku.

#include "display_window.hpp"
#include "spongebob_achievements.hpp"
#include "spongebob_appearance.hpp"
#include "spongebob_camera_stick.hpp"
#include "spongebob_cheats.hpp"
#include "spongebob_controls.hpp"
#include "spongebob_coop.hpp"
#include "spongebob_cut_levels.hpp"
#include "spongebob_difficulty.hpp"
#include "spongebob_discord.hpp"
#include "spongebob_level.hpp"
#include "spongebob_menu_tools.hpp"
#include "spongebob_music.hpp"
#include "spongebob_puppet.hpp"
#include "spongebob_speedrun.hpp"
#include "spongebob_subtitles.hpp"
#include "spongebob_world.hpp"

namespace spongebob {

// Achievements, speedrun timer, difficulty.
bool achievements_banner_visible() { return false; }
void achievements_menu() {}
void achievements_overlay() {}
void speedrun_menu() {}
void speedrun_overlay() {}
bool speedrun_overlay_visible() { return false; }
void difficulty_menu() {}
bool apply_difficulty_key(DifficultyConfiguration &, const std::string &, const std::string &) { return false; }
bool apply_speedrun_key(SpeedrunConfiguration &, const std::string &, const std::string &) { return false; }

// cheats() and take_local_cheats() live in spongebob_menu.cpp.

// Co-op: always off.
std::string coop_message() { return {}; }
bool coop_online() noexcept { return false; }
void coop_request_session(CoopRole, const std::string &, std::uint16_t) {}
bool coop_split_screen() { return false; }
void coop_start_local() {}
const CoopStatus &coop_status() {
    static const CoopStatus status{};
    return status;
}
void coop_stop() {}
std::uint32_t coop_draw_distance() noexcept { return 0u; }
std::uint32_t coop_frame_rate() noexcept { return 0u; }
std::uint32_t coop_object_distance() noexcept { return 0u; }
HostInputState coop_player1_input() { return display_window_input(); }
bool coop_restart_requested() noexcept { return false; }
void coop_connect() {}
void coop_shutdown() {}
const PuppetStatus &puppet_status() {
    static const PuppetStatus status{};
    return status;
}

// Discord Rich Presence: not set up for Rengoku.
void discord_set_enabled(bool) {}
std::string discord_status() { return "Not available for Rengoku II yet"; }
void discord_shutdown() {}

// SpongeBob's levels, cut levels and music.
bool incoming_prototype_terrain() noexcept { return false; }
void set_incoming_prototype_terrain(bool) noexcept {}
bool level_can_change(psprecomp::GuestMemory &) noexcept { return false; }
const LevelInfo *level_info(const std::string &) noexcept { return nullptr; }
std::span<const LevelInfo> level_list() noexcept { return {}; }
std::string level_music_playing() { return {}; }
std::string level_music_title(const std::string &file) { return file; }
const std::vector<std::string> &level_music_tracks(const psprecomp::Runtime &) {
    static const std::vector<std::string> none;
    return none;
}
std::shared_ptr<const std::string> level_music_replacement(const psprecomp::GuestMemory &, std::uint32_t,
                                                           std::int32_t) {
    return nullptr;
}
std::filesystem::path cut_level_file(const psprecomp::Runtime &, const std::string &) { return {}; }

// Subtitles (SpongeBob's voice files).
void subtitles_load_font() {}
void subtitles_overlay() {}
bool subtitles_showing() { return false; }
void subtitles_menu() {}

// F1 > Developer windows (SpongeBob's player and entities).
void tools_menu() {}
bool tools_overlay_visible() { return false; }
void tools_render(bool) {}
void tools_show(const std::string &) {}

// The world scanner (SpongeBob's objects).
std::string world_level_name() { return {}; }
psprecomp::Runtime *world_runtime() noexcept { return nullptr; }
std::uint64_t presented_frame_count() noexcept;
std::uint64_t world_frame() noexcept { return presented_frame_count(); }  // frames shown so far
void world_dump_heap_blocks(psprecomp::GuestMemory &, const char *) {}
void world_log_line(std::string) {}
void world_log_set_capturing(bool) noexcept {}
const std::vector<EnemyRef> &world_enemies(bool) {
    static const std::vector<EnemyRef> none;
    return none;
}

// SpongeBob's camera and vehicle hooks.
void camera_stick_set(std::uint8_t, std::uint8_t) {}
bool spongebob_camera_hook_enabled() noexcept { return false; }
bool spongebob_camera_in_use() noexcept { return false; }
void spongebob_camera_set_axes(int, int) noexcept {}
bool spongebob_player_in_vehicle() noexcept { return false; }
void spongebob_set_host_drive_inputs(bool, bool) noexcept {}

// Character colors (SpongeBob's texture).
std::uint64_t appearance_for_draw(const psprecomp::GuestMemory &, float, float, float) { return 0u; }
void appearance_recolor(std::span<std::byte>) {}

}  // namespace spongebob

namespace spongebob {
void spongebob_add_mouse_camera_delta(int, int) noexcept {}
}  // namespace spongebob
