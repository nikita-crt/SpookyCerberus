// See rengoku_controls.hpp.
#include "rengoku_controls.hpp"

#include "rengoku_game.hpp"
#include "spongebob_render_config.hpp"

#include <atomic>
#include <cmath>
#include <cstdlib>

namespace spongebob {
namespace {

constexpr std::uint32_t kCross = 0x4000u, kCircle = 0x2000u;
constexpr std::uint32_t kRTrigger = 0x0200u;
constexpr std::uint32_t kLeft = 0x0080u, kRight = 0x0020u;
constexpr int kDeadZone = 24;  // of 127: a resting stick never drifts

// The robot's facing (u16, 0x10000 = a full turn; 0 = +z, more = turning left). +0xB62 is the
// smoothed one the model shows, which follows these.
constexpr std::uint32_t kGameStatePointer = 0x0892F2B8u;
constexpr std::uint32_t kPlayer = 0x2C0u;
constexpr std::uint32_t kFacings[] = {0xB64u, 0xB66u, 0xB6Au, 0xB6Cu, 0xB6Eu};

std::atomic<int> g_turn{0};  // the right stick's x at the last pad read, -127..127 (0 = still)

}  // namespace

void controls_adjust_pad(bool walking, std::uint32_t &buttons, std::uint8_t &lx, std::uint8_t &ly,
                         std::uint8_t rx, std::uint8_t ry) {
    (void)ly;
    (void)ry;
    const ControlsConfiguration &controls = spongebob_render_configuration().controls;
    if (controls.western_buttons) {
        const std::uint32_t cross = buttons & kCross, circle = buttons & kCircle;
        buttons = (buttons & ~(kCross | kCircle)) | (cross ? kCircle : 0u) | (circle ? kCross : 0u);
    }
    int turn = 0;
    if (controls.modern_control_scheme && walking) {
        const int x = static_cast<int>(lx) - 128;
        const bool dpad_turning = (buttons & (kLeft | kRight)) != 0u;
        if (std::abs(x) > kDeadZone && !dpad_turning) {
            // Sideways: the game's strafe (R held + left/right); the stick itself stops turning.
            buttons |= kRTrigger | (x < 0 ? kLeft : kRight);
            lx = 128u;
        }
        const int r = static_cast<int>(rx) - 128;
        if (std::abs(r) > kDeadZone) turn = r;
    }
    g_turn = turn;
}

void controls_tick(psprecomp::Runtime &rt) {
    const int turn = g_turn.load();
    if (turn == 0) return;
    const GameView view = game_view();
    if (!view.walking) return;
    auto &mem = rt.memory();
    const std::uint32_t state = mem.load32(kGameStatePointer);
    if (state < 0x08800000u || state >= 0x0A000000u) return;
    // CameraStickSpeed: % of a full turn a second, at 60 VBlanks a second; past the dead
    // zone the speed grows with the stick.
    const double speed = spongebob_render_configuration().controls.camera_stick_speed / 100.0;
    const double amount = (std::abs(turn) - kDeadZone) / double(127 - kDeadZone);
    const int step = static_cast<int>(std::lround(65536.0 / 60.0 * speed * amount));
    const std::uint32_t player = state + kPlayer;
    const std::uint16_t facing = mem.load16(player + kFacings[0]);
    // Right on the stick turns right, which lowers the angle.
    const auto next = static_cast<std::uint16_t>(facing + (turn > 0 ? -step : step));
    for (const std::uint32_t at : kFacings) mem.store16(player + at, next);
}

}  // namespace spongebob
