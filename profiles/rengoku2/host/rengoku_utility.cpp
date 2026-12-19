// Rengoku II: the PSP's system dialogs (sceUtility) other than saving.
//
// Every dialog follows the same steps: InitStart -> GetStatus says Init, then
// Visible -> Update while visible -> Quit -> ShutdownStart -> Finished -> None.
//
// * The on-screen keyboard (OSK) asks for the player's name: the player types it
//   (rengoku_keyboard.cpp). PSPRECOMP_PLAYER_NAME, or a test run, answers at once;
//   PSPRECOMP_KEYBOARD=1|0 forces the keyboard on or off.
// * Network setup and game sharing do not exist here: they close at once as
//   "cancelled", which the game handles like a player backing out.
// * The web browser opens the archived official site in the computer's browser,
//   then closes as cancelled too.
//
// Layouts follow the PSP library as PPSSPP documents it (used only as the reference).

#include "rengoku_utility.hpp"
#include "rengoku_keyboard.hpp"

#include <SDL.h>

#ifndef _WIN32
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

#include <cstdio>
#include <cstring>

#include "psprecomp/common.hpp"

#include <cstdlib>
#include <fstream>
#include <optional>
#include <vector>
#include <iostream>
#include <string>
#include <thread>

namespace spongebob {
namespace {

enum class Status : std::uint32_t { None = 0, Init = 1, Visible = 2, Quit = 3, Finished = 4 };
constexpr std::uint32_t kInvalidStatus = 0x80110001u;
constexpr std::uint32_t kCommonResult = 0x1Cu;  // pspUtilityDialogCommon.result
constexpr std::uint32_t kResultCancelled = 1u;

struct Dialog {
    Status status{Status::None};
    std::uint32_t parameters{};
};

// --- Text in the game's UTF-16 buffers ---------------------------------------

std::string read_utf16(psprecomp::GuestMemory &memory, std::uint32_t address, std::uint32_t limit = 256u) {
    std::string text;
    if (address == 0u) return text;
    for (std::uint32_t i = 0u; i < limit; ++i) {
        const std::uint16_t c = memory.load16(address + i * 2u);
        if (c == 0u) break;
        if (c < 0x80u) text += static_cast<char>(c);
        else if (c < 0x800u) { text += static_cast<char>(0xC0u | (c >> 6u)); text += static_cast<char>(0x80u | (c & 0x3Fu)); }
        else { text += static_cast<char>(0xE0u | (c >> 12u)); text += static_cast<char>(0x80u | ((c >> 6u) & 0x3Fu)); text += static_cast<char>(0x80u | (c & 0x3Fu)); }
    }
    return text;
}

// ASCII only: names on the PSP keyboard's Latin layout.
void write_utf16(psprecomp::GuestMemory &memory, std::uint32_t address, const std::string &text, std::uint32_t limit) {
    if (address == 0u || limit == 0u) return;
    std::uint32_t i = 0u;
    for (; i + 1u < limit && i < text.size(); ++i) memory.store16(address + i * 2u, static_cast<unsigned char>(text[i]));
    memory.store16(address + i * 2u, 0u);
}

// --- The on-screen keyboard --------------------------------------------------
// SceUtilityOskParams: common (0x30), fieldCount, fields*, state.
// SceUtilityOskData: ..., inputType +0x10, lines +0x14, desc* +0x1C, inText* +0x20,
// outTextLength +0x24, outText* +0x28, result +0x2C, outTextLimit +0x30.

// Who answers: a replay gives back what the recording typed, after as many
// updates as it took then (so the game sees the same frames); PSPRECOMP_PLAYER_NAME
// or a test run answers at once; otherwise the player types it
// (rengoku_keyboard.cpp). A recording keeps each answer in <recording>.keyboard,
// one "<updates><tab><name>" line per keyboard.
struct KeyboardAnswer { std::uint32_t updates{}; std::string text; };

std::vector<KeyboardAnswer> recorded_answers() {
    std::vector<KeyboardAnswer> list;
    const char *replay = std::getenv("PSPRECOMP_INPUT_REPLAY");
    if (replay == nullptr || *replay == '\0') return list;
    std::ifstream file(std::string(replay) + ".keyboard");
    for (std::string line; std::getline(file, line);) {
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        list.push_back({static_cast<std::uint32_t>(std::strtoul(line.c_str(), nullptr, 10)), line.substr(tab + 1u)});
    }
    if (!list.empty()) std::cerr << "[osk] " << list.size() << " typed answer(s) from " << replay << ".keyboard\n";
    return list;
}

bool is_test_run() {
    const auto set = [](const char *name) { const char *v = std::getenv(name); return v != nullptr && *v != '\0'; };
    const char *driver = std::getenv("SDL_VIDEODRIVER");
    return set("PSPRECOMP_INPUT_SCRIPT") || set("PSPRECOMP_INPUT_REPLAY") || set("PSPRECOMP_SIMULATE_BUTTON") ||
           (driver != nullptr && std::string(driver) == "offscreen");
}

struct KeyboardSession {
    bool open{};
    std::uint32_t updates{};
    std::optional<KeyboardAnswer> recorded;  // replaying this one
};

// Called on every Update while the keyboard is visible; true when answered.
bool answer_keyboard(psprecomp::GuestMemory &memory, std::uint32_t parameters) {
    static std::vector<KeyboardAnswer> replay = recorded_answers();
    static std::size_t replay_next = 0u;
    static KeyboardSession session;
    const std::uint32_t count = memory.load32(parameters + 0x30u);
    const std::uint32_t fields = memory.load32(parameters + 0x34u);
    if (count == 0u || fields == 0u) {
        memory.store32(parameters + kCommonResult, 0u);
        return true;
    }
    // The first field is the one the player types; Rengoku II has only one.
    const std::uint32_t field = fields;
    const std::string prompt = read_utf16(memory, memory.load32(field + 0x1Cu));
    const std::string suggested = read_utf16(memory, memory.load32(field + 0x20u));
    // outTextLimit counts characters (Rengoku II: 8); outTextLength is the
    // buffer, terminator included (17).
    const std::uint32_t length = memory.load32(field + 0x24u) != 0u ? memory.load32(field + 0x24u) : 17u;
    std::size_t room = memory.load32(field + 0x30u);
    if (room == 0u || room > length - 1u) room = length - 1u;
    const std::uint32_t limit = static_cast<std::uint32_t>(room) + 1u;

    std::optional<std::string> answer;
    if (!session.open) {
        session = KeyboardSession{true, 0u, std::nullopt};
        const char *name = std::getenv("PSPRECOMP_PLAYER_NAME");
        const char *force = std::getenv("PSPRECOMP_KEYBOARD");
        const bool interactive = force != nullptr ? std::string(force) != "0" : !is_test_run();
        if (replay_next < replay.size()) session.recorded = replay[replay_next++];
        else if (name != nullptr && *name != '\0') answer = name;
        else if (!interactive) answer = suggested;
        else keyboard_open(prompt, suggested, room);
    }
    ++session.updates;
    if (session.recorded) {
        if (session.updates >= session.recorded->updates) answer = session.recorded->text;
    } else if (!answer) {
        answer = keyboard_take_result();
    }
    if (!answer) return false;

    write_utf16(memory, memory.load32(field + 0x28u), *answer, limit);
    memory.store32(field + 0x2Cu, *answer == suggested ? 0u : 2u);  // unchanged / changed
    memory.store32(parameters + kCommonResult, 0u);
    std::cerr << "[osk] \"" << prompt << "\" suggested \"" << suggested << "\" limit " << room << " -> \""
              << answer->substr(0, room) << "\" after " << session.updates << " update(s)\n";
    if (const char *record = std::getenv("PSPRECOMP_INPUT_RECORD"); record != nullptr && *record != '\0') {
        static std::ofstream file(std::string(record) + ".keyboard");
        file << session.updates << '\t' << answer->substr(0, room) << std::endl;
    }
    session = KeyboardSession{};
    return true;
}

bool cancel(psprecomp::GuestMemory &memory, std::uint32_t parameters) {
    memory.store32(parameters + kCommonResult, kResultCancelled);
    return true;
}

// --- The web browser ("Official Site" on the title) ---------------------------
// The game opens http://rengoku.jp/en/top, which is gone and was never archived.
// The Wayback Machine kept the Japanese site made for the PSP's browser, so that
// opens in the computer's browser instead, and the PSP's browser closes as
// cancelled. PSPRECOMP_OFFICIAL_SITE=<url> opens another page, =off none; test
// runs (scripted or replayed input, no window) open none unless it is set.
constexpr const char *kArchivedSite = "https://web.archive.org/web/2007/http://rengoku.jp/psp/top/";

bool open_official_site(psprecomp::GuestMemory &memory, std::uint32_t parameters) {
    cancel(memory, parameters);
    const char *chosen = std::getenv("PSPRECOMP_OFFICIAL_SITE");
    std::string url = chosen != nullptr && *chosen != '\0' ? chosen : (is_test_run() ? "off" : kArchivedSite);
    if (url == "off" || url == "0") {
        std::cerr << "[utility] official site: not opened (test run or PSPRECOMP_OFFICIAL_SITE=off)\n";
        return true;
    }
#ifdef _WIN32
    const bool opened = SDL_OpenURL(url.c_str()) == 0;
#else
    // xdg-open, started directly: SDL_OpenURL reported success here without ever
    // running it. A thread waits for it so it leaves no zombie behind.
    pid_t child = 0;
    char program[] = "xdg-open";
    char *arguments[] = {program, url.data(), nullptr};
    const bool opened = posix_spawnp(&child, program, nullptr, nullptr, arguments, environ) == 0;
    if (opened) std::thread([child] { int status = 0; waitpid(child, &status, 0); }).detach();
#endif
    std::cerr << "[utility] official site: " << url << (opened ? "" : " (could not open it)") << "\n";
    return true;
}

// Registers the five calls of one dialog. `respond` fills in the answer on Update;
// the dialog stays visible until it returns true.
template <std::size_t N>
void register_dialog(psprecomp::Runtime &rt, const char *name, Dialog &dialog, const std::uint32_t (&nids)[N],
                     bool (*respond)(psprecomp::GuestMemory &, std::uint32_t)) {
    static_assert(N == 4u);  // InitStart, GetStatus, Update, ShutdownStart
    rt.register_hle("sceUtility", nids[0],
        [name, &dialog](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            if (dialog.status != Status::None) { ctx.set_gpr(2, kInvalidStatus); return; }
            dialog = Dialog{Status::Init, ctx.gpr[4]};
            std::cerr << "[utility] " << name << " opened\n";
            ctx.set_gpr(2, 0u);
        });
    rt.register_hle("sceUtility", nids[1],
        [&dialog](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ctx.set_gpr(2, static_cast<std::uint32_t>(dialog.status));
            if (dialog.status == Status::Init) dialog.status = Status::Visible;
            else if (dialog.status == Status::Finished) dialog = Dialog{};
        });
    rt.register_hle("sceUtility", nids[2],
        [&dialog, respond](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            if (dialog.status == Status::Visible && respond(rt.memory(), dialog.parameters))
                dialog.status = Status::Quit;
            ctx.set_gpr(2, 0u);
        });
    rt.register_hle("sceUtility", nids[3],
        [&dialog](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            if (dialog.status != Status::Quit) { ctx.set_gpr(2, kInvalidStatus); return; }
            dialog.status = Status::Finished;
            ctx.set_gpr(2, 0u);
        });
}

Dialog keyboard, network, sharing, browser;

}  // namespace

void register_utility_hle(psprecomp::Runtime &rt) {
    static constexpr std::uint32_t kKeyboard[4]{0xF6269B82u, 0xF3F76017u, 0x4B85C861u, 0x3DFAEBA9u};
    static constexpr std::uint32_t kNetwork[4]{0x4DB1E739u, 0x6332AA39u, 0x91E70E35u, 0xF88155F6u};
    static constexpr std::uint32_t kSharing[4]{0xC492F751u, 0x946963F3u, 0x7853182Du, 0xEFC6F80Fu};
    static constexpr std::uint32_t kBrowser[4]{0xCDC3AA41u, 0xBDA7D894u, 0x05AFB9E4u, 0xF5CE1134u};
    register_dialog(rt, "keyboard", keyboard, kKeyboard, answer_keyboard);
    register_dialog(rt, "network setup", network, kNetwork, cancel);
    register_dialog(rt, "game sharing", sharing, kSharing, cancel);
    register_dialog(rt, "web browser", browser, kBrowser, open_official_site);
    // sceUtilityLoadNetModule / UnloadNetModule: nothing to load.
    const auto succeed = [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); };
    rt.register_hle("sceUtility", 0x1579A159u, succeed);
    rt.register_hle("sceUtility", 0x64D50C56u, succeed);

    // The internet stack. "Official Site" on the title starts all of it before it
    // opens the browser; a missing call stopped the game. Starting and stopping
    // succeed (there is nothing to start), and the browser then closes as cancelled.
    static constexpr struct { const char *library; std::uint32_t nid; } kInternet[]{
        {"sceNetInet", 0x17943399u},      // sceNetInetInit
        {"sceNetInet", 0xA9ED66B9u},      // sceNetInetTerm
        {"sceNetResolver", 0xF3370E61u},  // sceNetResolverInit
        {"sceNetResolver", 0x6138194Au},  // sceNetResolverTerm
        {"sceNetApctl", 0xE2F91F9Bu},     // sceNetApctlInit
        {"sceNetApctl", 0xB3EDD0ECu},     // sceNetApctlTerm
        {"sceSsl", 0x957ECBE2u},          // sceSslInit
        {"sceSsl", 0x191CDEFFu},          // sceSslEnd
        {"sceHttp", 0xAB1ABE07u},         // sceHttpInit
        {"sceHttp", 0xD1C8945Eu},         // sceHttpEnd
        {"sceHttp", 0xE4D21302u},         // sceHttpsInit
        {"sceHttp", 0xF9D8EB63u},         // sceHttpsEnd
        {"sceHttp", 0x87797BDDu},         // sceHttpsLoadDefaultCert
        {"sceHttp", 0xF1657B22u},         // sceHttpLoadSystemCookie
        {"sceHttp", 0x76D1363Bu},         // sceHttpSaveSystemCookie
    };
    for (const auto &call : kInternet) rt.register_hle(call.library, call.nid, succeed);
    // sceNetEtherNtostr(mac, text): a MAC address as "aa:bb:cc:dd:ee:ff".
    rt.register_hle("sceNet", 0x89360950u, [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        const std::uint8_t *mac = rt.memory().raw_pointer(ctx.gpr[4], 6u);
        char text[18] = "00:00:00:00:00:00";
        if (mac != nullptr)
            std::snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        if (std::uint8_t *out = rt.memory().raw_pointer(ctx.gpr[5], sizeof text); out != nullptr)
            std::memcpy(out, text, sizeof text);
        ctx.set_gpr(2, 0u);
    });
}

}  // namespace spongebob
