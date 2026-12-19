// Spooky Cerberus's achievements (spongebob_achievements.hpp), on Ocean Crab's list, file and
// banner, checked against Rengoku II's floors (rengoku_floor.hpp) and the robot (rengoku_game.hpp).
#include "spongebob_achievements.hpp"

#include "rengoku_floor.hpp"
#include "rengoku_game.hpp"
#include "spongebob_photo.hpp"

#include <imgui.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <string>

namespace spongebob {
namespace fs = std::filesystem;
namespace {

using Clock = std::chrono::steady_clock;

struct Achievement {
    const char *id;  // stable key in achievements.txt
    const char *name;
    const char *how;
};

// The story tower: floor k+1 starts at floor number 2k+1 (rengoku_floor.cpp), so standing
// there means floor k's boss is beaten; Beatrice's meadow (17) comes after Gryphus.
constexpr std::uint32_t kMeadow = 17u;
constexpr std::uint32_t kHeavenTop = 32u;  // H.E.A.V.E.N.-C's last floor number: floor 99
constexpr std::uint32_t kVersusTower = 5u;

constexpr Achievement kAll[] = {
    {"awakening", "Awakening", "Walk around Primordium."},
    {"boss_1", "Pride falls", "Beat Mars, the boss of floor 1."},
    {"boss_2", "Envy falls", "Beat Lycaon, the boss of floor 2."},
    {"boss_3", "Wrath falls", "Beat Minos, the boss of floor 3."},
    {"boss_4", "Sloth falls", "Beat Briareos, the boss of floor 4."},
    {"boss_5", "Avarice falls", "Beat the Sphinx, the boss of floor 5."},
    {"boss_6", "Gluttony falls", "Beat Alcmaeon, the boss of floor 6."},
    {"boss_7", "Lust falls", "Beat Statius, the boss of floor 7."},
    {"boss_8", "The meeting", "Beat Gryphus and reach Beatrice's meadow."},
    {"untouchable", "Untouchable", "Beat a floor's boss without losing any health."},
    {"scrap", "Scrap metal", "Lose all your health."},
    {"heaven", "The stairway", "Enter H.E.A.V.E.N."},
    {"heaven_a", "Past A", "Clear H.E.A.V.E.N.-A (floors 1 to 33)."},
    {"heaven_b", "Past B", "Clear H.E.A.V.E.N.-B (floors 34 to 66)."},
    {"heaven_99", "Floor 99", "Reach the top of H.E.A.V.E.N."},
    {"versus", "Gladiator", "Fight in Purgatorium Mode."},
    {"photo", "Say cheese", "Save a photo in photo mode (F2)."},
    {"speedrun", "Against the clock", "Reach Beatrice's meadow with the speedrun timer running from Primordium."},
};

std::mutex g_mutex;
bool g_loaded = false;
std::map<std::string, std::string> g_unlocked;  // id -> date
std::deque<std::pair<std::string, Clock::time_point>> g_banners;  // names to show, oldest first
std::uint32_t g_photos_at_start = 0u;
bool g_speedrun_from_start = false;

// The boss fight being watched for "Untouchable": the boss room's floor number, 0 = none.
std::uint32_t g_boss_floor = 0u;
bool g_boss_hit = false;
std::int32_t g_last_health = 0;

bool log_enabled() {
    static const bool on = std::getenv("PSPRECOMP_ACHIEVEMENTS_LOG") != nullptr;
    return on;
}

fs::path file_path() {
    const auto has_text = [](const char *text) { return text != nullptr && *text != '\0'; };
    if (const char *path = std::getenv("PSPRECOMP_ACHIEVEMENTS"); has_text(path)) return path;
#ifdef _WIN32
    if (const char *data = std::getenv("LOCALAPPDATA"); has_text(data)) return fs::path(data) / "SpookyCerberus" / "achievements.txt";
#endif
    if (const char *data = std::getenv("XDG_DATA_HOME"); has_text(data)) return fs::path(data) / "spookycerberus" / "achievements.txt";
    if (const char *home = std::getenv("HOME"); has_text(home))
        return fs::path(home) / ".local" / "share" / "spookycerberus" / "achievements.txt";
    return "achievements.txt";
}

// achievements.txt: "id<tab>date" per unlocked one.
void load() {
    if (g_loaded) return;
    g_loaded = true;
    g_photos_at_start = photo_saved_count();
    std::ifstream in(file_path());
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto tab = line.find('\t');
        g_unlocked[line.substr(0u, tab)] = tab == std::string::npos ? "" : line.substr(tab + 1u);
    }
}

void save() {
    const fs::path path = file_path();
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary);
    out << "# Spooky Cerberus achievements: id<tab>date unlocked\n";
    for (const auto &[id, date] : g_unlocked) out << id << '\t' << date << '\n';
}

void unlock(const std::string &id) {
    if (g_unlocked.count(id) != 0u) return;
    const std::time_t now = std::time(nullptr);
    char date[32];
    std::strftime(date, sizeof date, "%Y-%m-%d", std::localtime(&now));
    g_unlocked[id] = date;
    for (const Achievement &a : kAll)
        if (id == a.id) {
            g_banners.emplace_back(a.name, Clock::time_point{});
            std::cerr << "[achievements] unlocked: " << a.name << "\n";
        }
    save();
}

bool is_boss_room(std::uint32_t floor) { return floor >= 2u && floor <= 16u && floor % 2u == 0u; }

}  // namespace

void achievements_tick(const GameView &view) {
    const std::lock_guard lock(g_mutex);
    load();
    if (photo_saved_count() > g_photos_at_start) unlock("photo");
    if (!view.valid || game_run_is_practice()) {
        g_boss_floor = 0u;
        return;
    }
    if (view.walking && view.tower == kVersusTower) unlock("versus");
    if (view.walking && view.tower == kStoryTower) {
        unlock("awakening");
        // Standing on floor k+1 (floor number 2k+1 or more) means floor k's boss is beaten.
        for (std::uint32_t boss = 1u; boss <= 7u; ++boss)
            if (view.floor >= 2u * boss + 1u && view.floor <= kMeadow) unlock("boss_" + std::to_string(boss));
        if (view.floor == kMeadow) {
            unlock("boss_8");
            if (g_speedrun_from_start) unlock("speedrun");
        }
    }
    if (view.walking && view.tower >= kHeavenA && view.tower <= kHeavenC) {
        unlock("heaven");
        if (view.tower >= kHeavenB) unlock("heaven_a");
        if (view.tower >= kHeavenC) unlock("heaven_b");
        if (view.tower == kHeavenC && view.floor == kHeavenTop) unlock("heaven_99");
    }
    // Health: 0 while in a room is a lost fight.
    if (view.walking && view.health_max > 0 && view.health <= 0) unlock("scrap");

    // "Untouchable": from the first step in a boss room to the next floor, health never drops.
    if (view.walking && view.tower == kStoryTower) {
        if (is_boss_room(view.floor)) {
            if (g_boss_floor != view.floor) {
                g_boss_floor = view.floor;
                g_boss_hit = false;
                if (log_enabled()) std::cerr << "[achievements] boss room " << view.floor << ", health " << view.health << "\n";
            } else if (view.health < g_last_health) {
                if (!g_boss_hit && log_enabled()) std::cerr << "[achievements] hit in the boss room\n";
                g_boss_hit = true;
            }
        } else if (g_boss_floor != 0u) {
            if (view.floor == g_boss_floor + 1u || (g_boss_floor == 16u && view.floor == kMeadow)) {
                if (!g_boss_hit) unlock("untouchable");
            }
            g_boss_floor = 0u;  // left some other way (a defeat, the terminal): no luck this time
        }
    }
    if (view.walking) g_last_health = view.health;
}

void achievements_note_speedrun(bool running_from_the_start) {
    const std::lock_guard lock(g_mutex);
    g_speedrun_from_start = running_from_the_start;
}

bool achievements_banner_visible() {
    const std::lock_guard lock(g_mutex);
    return !g_banners.empty();
}

void achievements_overlay() {
    std::string name;
    float alpha = 1.0f;
    {
        const std::lock_guard lock(g_mutex);
        if (g_banners.empty()) return;
        auto &[text, since] = g_banners.front();
        const Clock::time_point now = Clock::now();
        if (since == Clock::time_point{}) since = now;
        const float age = std::chrono::duration<float>(now - since).count();
        if (age > 5.0f) {
            g_banners.pop_front();
            return;
        }
        alpha = age < 0.3f ? age / 0.3f : age > 4.4f ? (5.0f - age) / 0.6f : 1.0f;
        name = text;
    }
    const ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.06f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.8f * alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::Begin("##achievement", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.25f, 1.0f), "Achievement unlocked");
    ImGui::SetWindowFontScale(1.4f);
    ImGui::TextUnformatted(name.c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::End();
    ImGui::PopStyleVar();
}

void achievements_menu() {
    const std::lock_guard lock(g_mutex);
    load();
    std::size_t done = 0u;
    for (const Achievement &a : kAll) done += g_unlocked.count(a.id);
    ImGui::SeparatorText("Achievements");
    ImGui::Text("%zu of %zu", done, std::size(kAll));
    if (game_run_is_practice()) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "Paused: the floor select was used in this session.");
    }
    if (ImGui::BeginTable("achievements", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        for (const Achievement &a : kAll) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto found = g_unlocked.find(a.id);
            const bool got = found != g_unlocked.end();
            if (got) ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.25f, 1.0f), "%s", a.name);
            else ImGui::TextDisabled("%s", a.name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(a.how);
            ImGui::TableNextColumn();
            if (got) ImGui::TextDisabled("%s", found->second.c_str());
        }
        ImGui::EndTable();
    }
}

}  // namespace spongebob
