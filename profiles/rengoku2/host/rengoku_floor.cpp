// Floor select for Rengoku II (F1 > Game > Floor select). See rengoku_floor.hpp
// for how the game moves between towers, floors and rooms.
#include "rengoku_floor.hpp"

#include "rengoku_game.hpp"

#include "psprecomp/common.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace spongebob {
namespace {

// [0x0892F2B8] = the game's state; its "where am I" block starts at +0x40.
constexpr std::uint32_t kGameStatePointer = 0x0892F2B8u;
constexpr std::uint32_t kPlaceBlock = 0x40u;
// Offsets inside that block.
constexpr std::uint32_t kScene = 0x04u;      // scene running now
constexpr std::uint32_t kNextScene = 0x08u;  // scene asked for (0 = none); the scene manager switches to it
constexpr std::uint32_t kTower = 0x0Cu;
constexpr std::uint32_t kFloor = 0x10u;
constexpr std::uint32_t kRoom = 0x14u;
constexpr std::uint32_t kGoTower = 0x1Cu;  // where the next fade-out takes the player
constexpr std::uint32_t kGoFloor = 0x20u;
constexpr std::uint32_t kGoRoom = 0x24u;

constexpr std::uint32_t kSceneField = 2u;    // walking around a room
constexpr std::uint32_t kSceneFadeOut = 9u;  // fade out, then load the place in kGo*

// The story tower, by floor number (= the index of its data in table 0x0896C398): each
// floor's rooms (archive files 0x841-0x848, models R2_F1_map01...) and, after it, its boss
// room (0x849-0x850, R2_F1_boss...). Floor bosses from the History page.
const std::array<const char *, 19> kStoryFloors = {
    "Primordium (floor 0)",
    "Floor 1: Pride",
    "Floor 1 boss: Mars",
    "Floor 2: Envy",
    "Floor 2 boss: Lycaon",
    "Floor 3: Wrath",
    "Floor 3 boss: Minos",
    "Floor 4: Sloth",
    "Floor 4 boss: Briareos",
    "Floor 5: Avarice",
    "Floor 5 boss: Sphinx",
    "Floor 6: Gluttony",
    "Floor 6 boss: Alcmaeon",
    "Floor 7: Lust",
    "Floor 7 boss: Statius",
    "Floor 8",
    "Floor 8 boss: Gryphus",
    "Beatrice's meadow (ending)",              // 0x851: the story's last scene
    "Room behind Primordium's special door",  // 0x864: where door type 11 leads (tagMapGetNextFloor)
};
// H.E.A.V.E.N.-A/B/C (towers 2-4): 33 floors each, a boss every 11 (tables 0x0896C3E4...).
constexpr std::uint32_t kHeavenFloors = 33u;

std::atomic<std::uint32_t> g_request_tower{0u};  // 0 = no request
std::atomic<std::uint32_t> g_request_floor{0u};
std::atomic<std::uint32_t> g_here_tower{0u}, g_here_floor{0u}, g_here_room{0u}, g_here_scene{0u};

std::uint32_t place_block(psprecomp::GuestMemory &mem) {
    const std::uint32_t state = mem.load32(kGameStatePointer);
    return state == 0u ? 0u : state + kPlaceBlock;
}

// PSPRECOMP_FLOOR_AT=<frame>:<tower>.<floor>[,...]: ask for a floor at that frame (headless tests).
void scripted_requests(std::uint64_t frame) {
    struct Request { std::uint64_t frame; std::uint32_t tower, floor; };
    static const std::vector<Request> requests = [] {
        std::vector<Request> out;
        const char *text = std::getenv("PSPRECOMP_FLOOR_AT");
        const std::string all = text != nullptr ? text : "";
        for (std::size_t at = 0u; at < all.size();) {
            const std::size_t end = std::min(all.find(',', at), all.size());
            unsigned long long f = 0u;
            unsigned tower = 0u, floor = 0u;
            if (std::sscanf(all.substr(at, end - at).c_str(), "%llu:%u.%u", &f, &tower, &floor) == 3)
                out.push_back({f, tower, floor});
            at = end + 1u;
        }
        return out;
    }();
    static std::uint64_t last_frame = ~std::uint64_t{0};
    if (frame == last_frame) return;  // a frame lasts two VBlanks at 30 fps: ask only once
    last_frame = frame;
    for (const Request &r : requests)
        if (r.frame == frame) floor_request(r.tower, r.floor);
}

void log_place(psprecomp::GuestMemory &mem, std::uint32_t block, std::uint64_t frame) {
    static std::array<std::uint32_t, 10> last{};
    std::array<std::uint32_t, 10> now{};
    for (std::size_t i = 0; i < now.size(); ++i) now[i] = mem.load32(block + 4u * static_cast<std::uint32_t>(i));
    if (now == last) return;
    last = now;
    std::cerr << "[floor] frame " << frame << " scene " << now[1] << " (asked " << now[2] << ") tower " << now[3]
              << " floor " << now[4] << " room " << now[5] << " -> going to " << now[7] << "." << now[8] << "."
              << now[9] << "\n";
}

}  // namespace

std::uint32_t floor_count(std::uint32_t tower) {
    if (tower == kStoryTower) return static_cast<std::uint32_t>(kStoryFloors.size());
    if (tower >= kHeavenA && tower <= kHeavenC) return kHeavenFloors;
    return 0u;
}

std::string floor_name(std::uint32_t tower, std::uint32_t floor) {
    if (floor >= floor_count(tower)) return "Floor index " + std::to_string(floor);
    if (tower == kStoryTower) return kStoryFloors[floor];
    const std::uint32_t number = (tower - kHeavenA) * kHeavenFloors + floor + 1u;  // A: 1-33, B: 34-66, C: 67-99
    std::string name = "Floor " + std::to_string(number);
    if ((floor + 1u) % 11u == 0u) name += " (boss)";
    return name;
}

std::string tower_name(std::uint32_t tower) {
    switch (tower) {
    case kStoryTower: return "The tower (story)";
    case kHeavenA: return "H.E.A.V.E.N.-A";
    case kHeavenB: return "H.E.A.V.E.N.-B";
    case kHeavenC: return "H.E.A.V.E.N.-C";
    case 5u: return "Purgatorium (versus)";
    default: return "Tower " + std::to_string(tower);
    }
}

void floor_request(std::uint32_t tower, std::uint32_t floor) {
    game_mark_practice();  // no achievements or speedrun credit for jumping around
    g_request_floor = floor;
    g_request_tower = tower;
}

bool floor_request_pending() { return g_request_tower.load() != 0u; }

FloorPlace floor_here() {
    return {g_here_tower.load(), g_here_floor.load(), g_here_room.load(), g_here_scene.load() == kSceneField};
}

void floor_tick(psprecomp::Runtime &rt, std::uint64_t frame) {
    auto &mem = rt.memory();
    const std::uint32_t block = place_block(mem);
    if (block == 0u) return;
    g_here_tower = mem.load32(block + kTower);
    g_here_floor = mem.load32(block + kFloor);
    g_here_room = mem.load32(block + kRoom);
    g_here_scene = mem.load32(block + kScene);

    static const bool log = std::getenv("PSPRECOMP_FLOOR_LOG") != nullptr;
    scripted_requests(frame);
    const std::uint32_t tower = g_request_tower.load();
    // Only while walking around, with no other scene on its way (as a door would).
    if (tower != 0u && g_here_scene.load() == kSceneField && mem.load32(block + kNextScene) == 0u) {
        const std::uint32_t floor = g_request_floor.load();
        g_request_tower = 0u;
        // What the game's terminal does (0x088BCAA4): the destination, then the fade-out. The
        // fade-out compares it with the current place (0x088BCAD8): another floor or tower goes
        // through scenes 7 and 6, which load that floor's data and start it in room 0.
        mem.store32(block + kGoTower, tower);
        mem.store32(block + kGoFloor, floor);
        mem.store32(block + kGoRoom, 0u);
        mem.store32(block + kNextScene, kSceneFadeOut);
        std::cerr << "[floor] frame " << frame << ": going to tower " << tower << " floor " << floor << "\n";
    }
    if (log) log_place(mem, block, frame);
}

}  // namespace spongebob
