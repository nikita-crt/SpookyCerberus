// See rengoku_game.hpp.
#include "rengoku_game.hpp"

#include "spongebob_achievements.hpp"
#include "spongebob_discord.hpp"
#include "spongebob_speedrun.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace spongebob {
namespace {

constexpr std::uint32_t kGameStatePointer = 0x0892F2B8u;
constexpr std::uint32_t kPlaceBlock = 0x40u;
constexpr std::uint32_t kPlayer = 0x2C0u;
namespace player {
constexpr std::uint32_t kPosition = 0x40u;
constexpr std::uint32_t kHealth = 0x4F8u;
constexpr std::uint32_t kHealthMax = 0x4FCu;
constexpr std::uint32_t kFacing = 0xB62u;
}  // namespace player

std::mutex g_mutex;
GameView g_view;
std::atomic<bool> g_practice{false};

float load_float(psprecomp::GuestMemory &mem, std::uint32_t at) {
    const std::uint32_t bits = mem.load32(at);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

GameView read_view(psprecomp::GuestMemory &mem) {
    GameView v;
    const std::uint32_t state = mem.load32(kGameStatePointer);
    if (state < 0x08800000u || state >= 0x0A000000u) return v;
    const std::uint32_t place = state + kPlaceBlock, me = state + kPlayer;
    v.valid = true;
    v.scene = mem.load32(place + 0x04u);
    v.tower = mem.load32(place + 0x0Cu);
    v.floor = mem.load32(place + 0x10u);
    v.room = mem.load32(place + 0x14u);
    v.walking = v.scene == 2u;
    v.health = static_cast<std::int32_t>(mem.load32(me + player::kHealth));
    v.health_max = static_cast<std::int32_t>(mem.load32(me + player::kHealthMax));
    v.x = load_float(mem, me + player::kPosition);
    v.y = load_float(mem, me + player::kPosition + 4u);
    v.z = load_float(mem, me + player::kPosition + 8u);
    v.facing = mem.load16(me + player::kFacing);
    return v;
}

// PSPRECOMP_RAM_DUMP=<frame>,...[:<dir>]: the whole user RAM at those frames, ram_<frame>.bin.
void ram_dump(psprecomp::Runtime &rt, std::uint64_t frame) {
    struct Config { std::set<std::uint64_t> frames; std::string dir = "."; };
    static const Config config = [] {
        Config c;
        const char *text = std::getenv("PSPRECOMP_RAM_DUMP");
        if (text == nullptr) return c;
        std::string all = text;
        if (const std::size_t colon = all.find(':'); colon != std::string::npos) {
            c.dir = all.substr(colon + 1u);
            all.resize(colon);
        }
        for (std::size_t at = 0u; at < all.size();) {
            const std::size_t comma = std::min(all.find(',', at), all.size());
            c.frames.insert(std::strtoull(all.substr(at, comma - at).c_str(), nullptr, 10));
            at = comma + 1u;
        }
        return c;
    }();
    static std::uint64_t last = ~std::uint64_t{0};
    if (config.frames.count(frame) == 0u || frame == last) return;
    last = frame;
    constexpr std::uint32_t kBegin = 0x08800000u, kEnd = 0x0A000000u;
    const std::uint8_t *ram = rt.memory().raw_pointer(kBegin, kEnd - kBegin);
    if (ram == nullptr) return;
    const std::string path = config.dir + "/ram_" + std::to_string(frame) + ".bin";
    if (std::FILE *f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(ram, 1u, kEnd - kBegin, f);
        std::fclose(f);
        std::cerr << "[ram] frame " << frame << " -> " << path << "\n";
    }
    // VRAM too (2 MiB at 0x04000000): what the software renderer drew.
    if (const std::uint8_t *vram = rt.memory().raw_pointer(0x04000000u, 0x00200000u)) {
        const std::string vram_path = config.dir + "/vram_" + std::to_string(frame) + ".bin";
        if (std::FILE *f = std::fopen(vram_path.c_str(), "wb")) {
            std::fwrite(vram, 1u, 0x00200000u, f);
            std::fclose(f);
        }
    }
}

// PSPRECOMP_POKE16=<frame>:<address>=<value>[,...]: write a 16-bit value at that frame (research).
void scripted_pokes(psprecomp::GuestMemory &mem, std::uint64_t frame) {
    struct Poke { std::uint64_t frame; std::uint32_t address, value; };
    static const std::vector<Poke> pokes = [] {
        std::vector<Poke> out;
        const char *text = std::getenv("PSPRECOMP_POKE16");
        const std::string all = text != nullptr ? text : "";
        for (std::size_t at = 0u; at < all.size();) {
            const std::size_t end = std::min(all.find(',', at), all.size());
            unsigned long long f = 0u;
            unsigned address = 0u, value = 0u;
            if (std::sscanf(all.substr(at, end - at).c_str(), "%llu:%x=%x", &f, &address, &value) == 3)
                out.push_back({f, address, value});
            at = end + 1u;
        }
        return out;
    }();
    for (const Poke &p : pokes)
        if (p.frame == frame) mem.store16(p.address, static_cast<std::uint16_t>(p.value));
}

}  // namespace

GameView game_view() {
    std::lock_guard lock(g_mutex);
    return g_view;
}

bool game_run_is_practice() { return g_practice.load(); }
void game_mark_practice() { g_practice = true; }

// Only the research tools (RAM dumps, pokes), for games other than Rengoku II.
void research_tick(psprecomp::Runtime &rt, std::uint64_t frame) {
    ram_dump(rt, frame);
    scripted_pokes(rt.memory(), frame);
}

void rengoku_game_tick(psprecomp::Runtime &rt, std::uint64_t frame) {
    ram_dump(rt, frame);
    scripted_pokes(rt.memory(), frame);
    const GameView view = read_view(rt.memory());
    {
        std::lock_guard lock(g_mutex);
        g_view = view;
    }
    discord_tick(rt, frame);
    achievements_tick(view);
    speedrun_tick(view);
    static const bool log = std::getenv("PSPRECOMP_PLAYER_LOG") != nullptr;
    static std::uint64_t last_log = 0u;
    if (log && view.valid && frame >= last_log + 30u) {
        last_log = frame;
        char line[200];
        std::snprintf(line, sizeof line, "[player] frame %llu scene %u tower %u floor %u room %u health %d/%d at %.1f %.1f %.1f facing %.1f",
                      static_cast<unsigned long long>(frame), view.scene, view.tower, view.floor, view.room, view.health,
                      view.health_max, view.x, view.y, view.z, view.facing * 360.0 / 65536.0);
        std::cerr << line << "\n";
    }
}

}  // namespace spongebob
