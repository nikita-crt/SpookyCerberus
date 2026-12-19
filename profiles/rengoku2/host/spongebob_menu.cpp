#include "spongebob_savedata.hpp"
#include "spongebob_menu.hpp"
#include "spongebob_accessibility.hpp"
#include "spongebob_subtitles.hpp"
#include "spongebob_cut_levels.hpp"
#include "spongebob_level.hpp"
#include "spongebob_photo.hpp"
#include "spongebob_world.hpp"
#include "spongebob_post_process.hpp"
#include "spongebob_user_shader.hpp"

#include "spongebob_render_config.hpp"
#include "ge_gpu_backend.hpp"
#include "spongebob_cheats.hpp"
#include "spongebob_difficulty.hpp"
#include "spongebob_speedrun.hpp"
#include "spongebob_achievements.hpp"
#include "spongebob_gamepad.hpp"
#include "spongebob_texture_pack.hpp"
#include "spongebob_audio_output.hpp"
#include "spongebob_keymap.hpp"
#include "spongebob_game_control.hpp"
#include "spongebob_texture_inspector.hpp"
#include "display_window.hpp"
#include "spongebob_coop.hpp"
#include "spongebob_adhoc.hpp"
#include "spongebob_music.hpp"
#include "spongebob_rooms.hpp"
#include "spongebob_shared_world.hpp"
#include "spongebob_discord.hpp"
#include "rengoku_floor.hpp"
#include "rengoku_keyboard.hpp"

#include <SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <imgui_impl_sdlrenderer2.h>
#include <imgui_impl_vulkan.h>

#include "ge_vulkan_ui.hpp"
#include <unordered_map>

#include <algorithm>
#include <cctype>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

namespace spongebob {
namespace {

SDL_Window *g_window{};
SDL_Renderer *g_renderer{};
SDL_Texture *g_game_texture{};
bool g_vulkan{};  // ImGui draws with Vulkan in the GE backend's swapchain pass
std::unordered_map<std::uint64_t, GeVulkanUiTexture> g_ui_textures;
bool g_ready{};
bool g_open{};
bool g_quit{};
bool g_ask_restart{};  // open the "Restart the game?" question on the next frame
// Settings > Controls: the slot waiting for a key press (-1 = none).
int g_capture_action = -1;
std::size_t g_capture_slot = 0u;
bool g_controls_drawn = false;  // the panel was visible this frame

// PSPRECOMP_MENU_OPEN=<panel>: that panel is also shown as a window (headless screenshots).
std::string g_debug_panel;


void apply_texture_filter() {
    if (g_game_texture == nullptr) return;
    const bool nearest = spongebob_render_configuration().display.upscale_filter == DisplayUpscaleFilter::Nearest;
    SDL_SetTextureScaleMode(g_game_texture, nearest ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
}

// A combo over discrete values; returns true when the selection changed.
template <std::size_t N>
bool value_combo(const char *label, std::uint32_t &value, const std::array<std::uint32_t, N> &values,
                 const std::array<const char *, N> &names) {
    std::size_t current = 0u;
    for (std::size_t i = 0u; i < N; ++i)
        if (values[i] == value) current = i;
    bool changed = false;
    if (ImGui::BeginCombo(label, names[current])) {
        for (std::size_t i = 0u; i < N; ++i) {
            if (ImGui::Selectable(names[i], i == current)) {
                changed = values[i] != value;
                value = values[i];
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// The game as a PSP showed it: 480x272, sharp pixels with the screen's grid, the engine's own frame rate and
// draw distance, and no effects. Every option stays where the player can change it again.
void apply_original_experience(SpongebobConfiguration &config) {
    RenderingConfiguration &rendering = config.rendering;
    rendering.internal_resolution_mode = InternalResolutionMode::PspNative;
    rendering.internal_scale = 1u;
    rendering.msaa = 1u;
    rendering.anisotropic_filtering = 1u;
    save_spongebob_setting("Rendering", "InternalResolutionMode", "PSP");
    save_spongebob_setting("Rendering", "InternalScale", "1");
    save_spongebob_setting("Rendering", "MSAA", "1");
    save_spongebob_setting("Rendering", "AnisotropicFiltering", "1");

    DisplayConfiguration &display = config.display;
    display.upscale_filter = DisplayUpscaleFilter::Nearest;
    display.aspect_mode = DisplayAspectMode::Preserve;
    display.integer_scale = true;
    display.lcd_grid = 50u;
    apply_texture_filter();
    save_spongebob_setting("Display", "UpscaleFilter", "Nearest");
    save_spongebob_setting("Display", "AspectRatio", "Preserve");
    save_spongebob_setting("Display", "IntegerScale", "true");
    save_spongebob_setting("Display", "LcdGrid", "50");

    config.post = PostProcessConfiguration{};  // no effects, no custom shader
    post_process_save(config.post);
    config.rendering.draw_distance_scale = 1u;
    save_spongebob_setting("Rendering", "DrawDistance", "1");
    config.rendering.frame_interpolation = false;
    save_spongebob_setting("Rendering", "FrameInterpolation", "false");
}

void graphics_menu() {
    SpongebobConfiguration &config = spongebob_render_configuration_mutable();
    DisplayConfiguration &display = config.display;
    RenderingConfiguration &rendering = config.rendering;

    ImGui::SeparatorText("Original experience");
    ImGui::TextWrapped("Play it as the PSP showed it: 480x272 with sharp pixels and the screen's grid, the original "
                       "draw distance, no effects.");
    if (ImGui::Button("Use the original experience")) apply_original_experience(config);

    ImGui::SeparatorText("Rendering");
    if (!ge_gpu_backend_device_name().empty()) ImGui::TextDisabled("GPU: %s", ge_gpu_backend_device_name().c_str());
    // Internal resolution: PSP native or an integer multiple of 480x272.
    std::uint32_t scale = rendering.internal_resolution_mode == InternalResolutionMode::Scale
                              ? rendering.internal_scale : 1u;
    ImGui::SetNextItemWidth(200.0f);
    if (value_combo("Internal resolution", scale, std::array<std::uint32_t, 6>{1u, 2u, 3u, 4u, 5u, 6u},
                    std::array<const char *, 6>{"1x  PSP (480x272)", "2x  (960x544)", "3x  (1440x816)",
                                                "4x  (1920x1088)", "5x  (2400x1360)", "6x  (2880x1632)"})) {
        rendering.internal_resolution_mode = scale == 1u ? InternalResolutionMode::PspNative
                                                         : InternalResolutionMode::Scale;
        rendering.internal_scale = scale;
        save_spongebob_setting("Rendering", "InternalResolutionMode", scale == 1u ? "PSP" : "Scale");
        save_spongebob_setting("Rendering", "InternalScale", std::to_string(scale));
    }
    ImGui::SetNextItemWidth(200.0f);
    if (value_combo("Anti-aliasing (MSAA)", rendering.msaa, std::array<std::uint32_t, 4>{1u, 2u, 4u, 8u},
                    std::array<const char *, 4>{"Off", "2x", "4x", "8x"}))
        save_spongebob_setting("Rendering", "MSAA", std::to_string(rendering.msaa));
    ImGui::SetNextItemWidth(200.0f);
    if (value_combo("Anisotropic filtering", rendering.anisotropic_filtering,
                    std::array<std::uint32_t, 5>{1u, 2u, 4u, 8u, 16u},
                    std::array<const char *, 5>{"Off", "2x", "4x", "8x", "16x"}))
        save_spongebob_setting("Rendering", "AnisotropicFiltering",
                               std::to_string(rendering.anisotropic_filtering));

    ImGui::SeparatorText("Motion");
    if (ImGui::Checkbox("Smooth motion (60 fps)", &rendering.frame_interpolation))
        save_spongebob_setting("Rendering", "FrameInterpolation", rendering.frame_interpolation ? "true" : "false");
    ImGui::SameLine();
    ImGui::TextDisabled("(live)");
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetTooltip("The game moves 30 times a second. This draws a picture halfway between\n"
                          "each two, so the screen shows 60. The game itself does not change (it\n"
                          "cannot run faster: everything would move at double speed). Costs about\n"
                          "17 ms of delay and twice the GPU work. Only with the Vulkan window.");

    ImGui::SeparatorText("Draw distance");
    ImGui::SetNextItemWidth(200.0f);
    if (value_combo("View distance", rendering.draw_distance_scale,
                    std::array<std::uint32_t, 7>{1u, 2u, 4u, 8u, 16u, 32u, 64u},
                    std::array<const char *, 7>{"1x  (original)", "2x", "4x", "8x", "16x", "32x", "64x"}))
        save_spongebob_setting("Rendering", "DrawDistance", std::to_string(rendering.draw_distance_scale));
    ImGui::SameLine();
    ImGui::TextDisabled("(live)");
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetTooltip("Pushes the far edge of the view and the fog out, so the corridors fade\n"
                          "farther away. Only how the picture is drawn changes, not the game.");

    ImGui::SeparatorText("Screen");
    {
        // Widescreen shape ([Widescreen]): the original 16:9, or an ultrawide monitor's.
        WidescreenConfiguration &wide = config.widescreen;
        // 32:9 is left out: the game drops scenery past about 1.4x its 16:9 view, so the
        // sides would be empty (spongebob_profile.cpp, widen_for_ultrawide). The .ini takes any shape.
        static constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 3> kShapes{
            {{16u, 9u}, {64u, 27u}, {43u, 18u}}};
        static constexpr std::array<const char *, 4> kNames{"16:9  (original)", "21:9  (2560x1080)",
                                                            "21:9  (3440x1440)", "Custom"};
        int shape = 3;
        if (!wide.enabled) shape = 0;
        for (std::size_t i = 1; i < kShapes.size(); ++i)
            if (wide.enabled && wide.aspect_x == kShapes[i].first && wide.aspect_y == kShapes[i].second)
                shape = static_cast<int>(i);
        ImGui::SetNextItemWidth(200.0f);
        if (ImGui::BeginCombo("Screen shape", kNames[static_cast<std::size_t>(shape)])) {
            for (int i = 0; i < static_cast<int>(kShapes.size()); ++i) {
                if (ImGui::Selectable(kNames[static_cast<std::size_t>(i)], i == shape)) {
                    wide.enabled = i != 0;
                    wide.aspect_x = i == 0 ? 0u : kShapes[static_cast<std::size_t>(i)].first;
                    wide.aspect_y = i == 0 ? 0u : kShapes[static_cast<std::size_t>(i)].second;
                    save_spongebob_setting("Widescreen", "Enabled", wide.enabled ? "true" : "false");
                    save_spongebob_setting("Widescreen", "AspectRatio",
                                           i == 0 ? "auto" : std::to_string(wide.aspect_x) + ":" +
                                                                 std::to_string(wide.aspect_y));
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("For ultrawide monitors: the game shows more to the sides instead of\n"
                              "black bars (more pixels, not a stretch), and the HUD keeps its shape.\n"
                              "The game leaves out scenery past 21:9, so wider screens are not offered.");
    }
    bool smooth = display.upscale_filter == DisplayUpscaleFilter::Bilinear;
    if (ImGui::Checkbox("Smooth scaling (bilinear)", &smooth)) {
        display.upscale_filter = smooth ? DisplayUpscaleFilter::Bilinear : DisplayUpscaleFilter::Nearest;
        apply_texture_filter();
        save_spongebob_setting("Display", "UpscaleFilter", smooth ? "Bilinear" : "Nearest");
    }
    bool keep_aspect = display.aspect_mode == DisplayAspectMode::Preserve;
    if (ImGui::Checkbox("Keep aspect ratio", &keep_aspect)) {
        display.aspect_mode = keep_aspect ? DisplayAspectMode::Preserve : DisplayAspectMode::Stretch;
        save_spongebob_setting("Display", "AspectRatio", keep_aspect ? "Preserve" : "Stretch");
    }
    ImGui::BeginDisabled(!keep_aspect);
    if (ImGui::Checkbox("Integer scaling", &display.integer_scale))
        save_spongebob_setting("Display", "IntegerScale", display.integer_scale ? "true" : "false");
    ImGui::EndDisabled();
    int lcd = static_cast<int>(display.lcd_grid);
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::SliderInt("PSP screen grid", &lcd, 0, 100, lcd == 0 ? "Off" : "%d%%"))
        display.lcd_grid = static_cast<std::uint32_t>(lcd);
    if (ImGui::IsItemDeactivatedAfterEdit()) save_spongebob_setting("Display", "LcdGrid", std::to_string(display.lcd_grid));
    ImGui::SetItemTooltip("The pixels of the PSP's screen, each with its dark rim and color stripes.\n"
                          "Shows when the window is at least twice the PSP's size (best with integer scaling).");
    if (!ge_gpu_backend_presents_directly() && display.lcd_grid != 0u) {
        ImGui::SameLine();
        ImGui::TextDisabled("(Vulkan window only)");
    }
    bool fullscreen = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    if (ImGui::Checkbox("Fullscreen (F11)", &fullscreen)) {
        SDL_SetWindowFullscreen(g_window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
        display.fullscreen = fullscreen;
        save_spongebob_setting("Display", "Fullscreen", fullscreen ? "true" : "false");
    }

    texture_pack_menu();
    ImGui::SeparatorText("Post-processing");
    if (!ge_gpu_backend_presents_directly())
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Needs the Vulkan window (not PSPRECOMP_PRESENT=sdl).");
    post_process_editor(config.post, true);
    ImGui::Spacing();
    user_shader_editor();

}

// A percent slider saved to the .ini on release.
bool percent_slider(const char *label, std::uint32_t &value, std::uint32_t max, const char *section,
                    const char *key) {
    int v = static_cast<int>(value);
    ImGui::SetNextItemWidth(200.0f);
    const bool changed = ImGui::SliderInt(label, &v, 0, static_cast<int>(max), "%d%%");
    if (changed) value = static_cast<std::uint32_t>(v);
    if (ImGui::IsItemDeactivatedAfterEdit()) save_spongebob_setting(section, key, std::to_string(value));
    return changed;
}

void audio_menu() {
    AudioConfiguration &audio = spongebob_render_configuration_mutable().audio;
    if (!audio_output_enabled()) ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Audio output is off (PSPRECOMP_AUDIO=0).");
    percent_slider("Master volume", audio.volume, 200u, "Audio", "Volume");
    percent_slider("Game (music, effects)", audio.game_volume, 200u, "Audio", "GameVolume");
    percent_slider("Cutscenes (videos)", audio.video_volume, 200u, "Audio", "VideoVolume");
    if (ImGui::Checkbox("Mute when the window is in the background", &audio.mute_when_unfocused))
        save_spongebob_setting("Audio", "MuteWhenUnfocused", audio.mute_when_unfocused ? "true" : "false");
    ImGui::TextDisabled("Changes are heard after a short delay (queued audio).");
}

// Settings > Controls > Devices: what each player plays with ([Controls] Player1Device,
// Player2Device). Controllers are numbered in the order they were plugged in.
void devices_section(ControlsConfiguration &controls) {
    ImGui::SeparatorText("Devices");
    const auto device_label = [](int device) -> std::string {
        if (device == ControlsConfiguration::kDeviceAuto) return "Automatic";
        if (device == ControlsConfiguration::kDeviceKeyboard) return "Keyboard only";
        const std::string name = display_window_controller_name(device - 1);
        return "Controller " + std::to_string(device) + (name.empty() ? "  (not connected)" : "  (" + name + ")");
    };
    const auto device_key = [](int device) -> std::string {
        if (device == ControlsConfiguration::kDeviceAuto) return "auto";
        if (device == ControlsConfiguration::kDeviceKeyboard) return "keyboard";
        return "controller" + std::to_string(device);
    };
    // One player: Rengoku II's story has no co-op (PSPRECOMP_* Player2Device is SpongeBob's).
    int &device = controls.player_device[0];
    ImGui::SetNextItemWidth(320.0f);
    if (ImGui::BeginCombo("Plays with", device_label(device).c_str())) {
        for (int option = ControlsConfiguration::kDeviceAuto; option <= ControlsConfiguration::kMaxControllers; ++option) {
            const bool keyboard = option == ControlsConfiguration::kDeviceKeyboard;
            if (ImGui::Selectable(keyboard ? "Keyboard only" : device_label(option).c_str(), device == option)) {
                device = option;
                save_spongebob_setting("Controls", "Player1Device", device_key(option));
            }
        }
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("Automatic: the keyboard and the first controller both play.");
}

void controls_menu() {
    g_controls_drawn = true;
    ControlsConfiguration &controls = spongebob_render_configuration_mutable().controls;
    const auto save_bool = [](const char *key, bool value) {
        save_spongebob_setting("Controls", key, value ? "true" : "false");
    };
    ImGui::SeparatorText("Buttons and movement");
    if (ImGui::Checkbox("Western buttons (Cross accepts, Circle goes back)", &controls.western_buttons))
        save_bool("WesternButtons", controls.western_buttons);
    ImGui::SetItemTooltip("Rengoku II accepts with Circle, as in Japan. The game's prompts still show its own buttons.");
    if (ImGui::Checkbox("Modern controls (left stick moves, right stick turns)", &controls.modern_control_scheme))
        save_bool("ModernControlScheme", controls.modern_control_scheme);
    ImGui::SetItemTooltip("While walking: the left stick (W A S D) moves forward, back and sideways without\n"
                          "turning, and the right stick turns the robot; the camera follows. The D-pad\n"
                          "(arrow keys) keeps the original controls.");
    ImGui::BeginDisabled(!controls.modern_control_scheme);
    int turn_speed = static_cast<int>(controls.camera_stick_speed);
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::SliderInt("Turn speed", &turn_speed, 10, 100, "%d%%")) controls.camera_stick_speed = static_cast<std::uint32_t>(turn_speed);
    if (ImGui::IsItemDeactivatedAfterEdit())
        save_spongebob_setting("Controls", "CameraStickSpeed", std::to_string(controls.camera_stick_speed));
    ImGui::SetItemTooltip("100%% = one full turn a second with the stick all the way.");
    ImGui::EndDisabled();
    devices_section(controls);
    gamepad_menu();
    ImGui::SeparatorText("Keyboard");
    ImGui::TextDisabled("Click a key to rebind it; Esc cancels, Backspace clears.");
    ImGui::TextDisabled("The mouse and trackpad press nothing in the game.");
    if (ImGui::BeginTable("keys", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        for (std::size_t i = 0u; i < kKeyActionCount; ++i) {
            const auto action = static_cast<KeyAction>(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(key_action_info(action).label);
            for (std::size_t slot = 0u; slot < kKeysPerAction; ++slot) {
                ImGui::TableNextColumn();
                const SDL_Scancode code = key_binding(action)[slot];
                const bool waiting = g_capture_action == static_cast<int>(i) && g_capture_slot == slot;
                std::string text = waiting ? "Press a key..." : (code == SDL_SCANCODE_UNKNOWN ? "-" : SDL_GetScancodeName(code));
                text += "##" + std::to_string(i) + "_" + std::to_string(slot);
                if (ImGui::Button(text.c_str(), ImVec2(130.0f, 0.0f))) {
                    g_capture_action = static_cast<int>(i);
                    g_capture_slot = slot;
                }
                if (!waiting && key_reserved_by_host(code)) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "!");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also used by the host (F1/F2/F5/F6/F7/F11/`)");
                }
            }
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("Reset keyboard to defaults")) reset_key_bindings();
    ImGui::TextDisabled("Gamepads use the standard layout (A = Cross, B = Circle, ...).");
}

void restart_button(bool menu_item);  // below, next to the menu bar

// F1 > Game > Floor select: any floor of the story tower or of H.E.A.V.E.N. (rengoku_floor.hpp).
void floor_select() {
    static int tower = static_cast<int>(kStoryTower);
    static int floor = 0;
    ImGui::SeparatorText("Floor select");
    const FloorPlace here = floor_here();
    const bool in_tower = floor_count(here.tower) > 0u;
    if (in_tower)
        ImGui::Text("You are in: %s, %s (room %u)", tower_name(here.tower).c_str(),
                    floor_name(here.tower, here.floor).c_str(), here.room);
    else if (here.tower != 0u)
        ImGui::Text("You are in: %s", tower_name(here.tower).c_str());
    else
        ImGui::TextDisabled("Start or continue a game first.");

    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::BeginCombo("Tower", tower_name(static_cast<std::uint32_t>(tower)).c_str())) {
        for (std::uint32_t t = kStoryTower; t <= kHeavenC; ++t)
            if (ImGui::Selectable(tower_name(t).c_str(), tower == static_cast<int>(t))) {
                tower = static_cast<int>(t);
                floor = 0;
            }
        ImGui::EndCombo();
    }
    const std::uint32_t count = floor_count(static_cast<std::uint32_t>(tower));
    floor = std::clamp(floor, 0, static_cast<int>(count) - 1);
    ImGui::SetNextItemWidth(320.0f);
    if (ImGui::BeginCombo("Floor", floor_name(static_cast<std::uint32_t>(tower), static_cast<std::uint32_t>(floor)).c_str(),
                          ImGuiComboFlags_HeightLarge)) {
        for (std::uint32_t f = 0u; f < count; ++f)
            if (ImGui::Selectable(floor_name(static_cast<std::uint32_t>(tower), f).c_str(), floor == static_cast<int>(f)))
                floor = static_cast<int>(f);
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(!in_tower);
    if (ImGui::Button("Go there")) {
        floor_request(static_cast<std::uint32_t>(tower), static_cast<std::uint32_t>(floor));
        g_open = false;  // the game has to run to get there
    }
    ImGui::EndDisabled();
    if (floor_request_pending()) {
        ImGui::SameLine();
        ImGui::TextDisabled("On its way: it goes as soon as you are walking around.");
    }
    ImGui::TextDisabled("The game loads the floor its own way: some floors start with a scene (press circle,\n"
                        "or cross with Western buttons). Your progress (bosses beaten, doors, items) stays\n"
                        "as it is. H.E.A.V.E.N. has its own rules about gear: keep a save from before going there.\n"
                        "Achievements and the speedrun timer stop counting for the rest of this session.");
}

void game_menu() {
    GameControl &g = game_control();
    const auto toggle = [](const char *label, std::atomic<bool> &flag) {
        bool value = flag.load();
        const bool changed = ImGui::Checkbox(label, &value);
        if (changed) flag.store(value);
        return changed;
    };
    ImGui::SeparatorText("Photo mode");
    if (ImGui::Button(photo_mode_active() ? "Leave photo mode (F2)" : "Photo mode (F2)")) {
        photo_mode_toggle();
        if (photo_mode_active()) g_open = false;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("Photos go to %s", photo_folder().string().c_str());
    floor_select();
    ImGui::SeparatorText("Saved games");
    if (memory_stick_root().empty())
        ImGui::TextDisabled("No Memory Stick: this run does not save.");
    else
        ImGui::TextUnformatted((memory_stick_root() / "PSP" / "SAVEDATA").string().c_str());
    ImGui::SeparatorText("Restart");
    restart_button(false);
    ImGui::SeparatorText("Pause");
    toggle("Paused", g.paused);
    ImGui::SameLine();
    ImGui::BeginDisabled(!g.paused.load() && !(g.pause_with_menu.load() && g_open));
    if (ImGui::Button("Advance 1 frame")) g.advance_frames += 1u;
    ImGui::SameLine();
    if (ImGui::Button("+10")) g.advance_frames += 10u;
    ImGui::EndDisabled();
    if (toggle("Pause while this menu is open", g.pause_with_menu))
        save_spongebob_setting("Timing", "PauseWhenMenuOpen", g.pause_with_menu ? "true" : "false");

    ImGui::SeparatorText("Speed");
    int speed = static_cast<int>(g.speed_percent.load());
    ImGui::SetNextItemWidth(200.0f);
    ImGui::BeginDisabled(g.unlimited.load());
    if (ImGui::SliderInt("Game speed", &speed, 25, 300, "%d%%")) g.speed_percent = static_cast<std::uint32_t>(speed);
    ImGui::SameLine();
    if (ImGui::SmallButton("1x")) g.speed_percent = 100u;
    ImGui::EndDisabled();
    toggle("Unlimited (no frame pacing)", g.unlimited);
    toggle("Turbo while ` is held (the key left of 1)", cheats().turbo_enabled);
    ImGui::TextDisabled("Speeds other than 100%% are for testing: audio may crackle.");
    speedrun_menu();
    achievements_menu();
}

// F1 > Game > Restart and Cyborg Kitty > Restart game: asks first (unsaved progress is lost).
void restart_button(bool menu_item) {
    const bool pressed = menu_item ? ImGui::MenuItem("Restart game") : ImGui::Button("Restart the game");
    if (pressed) g_ask_restart = true;
}

void restart_question() {
    if (g_ask_restart) {
        ImGui::OpenPopup("Restart the game?");
        g_ask_restart = false;
    }
    if (!ImGui::BeginPopupModal("Restart the game?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted("The game starts again from the beginning.\nAnything since your last save is lost.");
    ImGui::Spacing();
    if (ImGui::Button("Restart")) {
        game_control().restart = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// F1 > Developer: tools that work with any game (the GE renderer's).
bool g_show_textures = false;

void developer_menu() {
    ImGui::Checkbox("Textures of this frame", &g_show_textures);
    ImGui::SetItemTooltip("Every texture drawn in the last frame: hide one, show only one, make it blink,\n"
                          "preview or save it. To find which texture a broken object uses.");
}

void draw_menu_bar() {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("Cyborg Kitty")) {
        ImGui::TextDisabled("Cyborg Kitty " CYBORGKITTY_VERSION);
        ImGui::TextDisabled("Rengoku II: The Stairway to H.E.A.V.E.N., native PC recomp");
        // Set by the launcher when it found a newer release (launcher/update.hpp).
        if (const char *update = std::getenv("OCEANCRAB_UPDATE_AVAILABLE"); update != nullptr && *update != '\0')
            ImGui::TextColored(ImVec4(1.f, 0.85f, 0.4f, 1.f), "Cyborg Kitty %s is available: quit, and update it from the launcher.",
                               update);
        if (discord_available()) {  // only in builds with Cyborg Kitty's Discord application
            ImGui::Separator();
            bool discord = discord_enabled();
            if (ImGui::Checkbox("Show on Discord", &discord)) {
                spongebob_render_configuration_mutable().discord.rich_presence = discord;
                save_spongebob_setting("Discord", "RichPresence", discord ? "true" : "false");
                discord_set_enabled(discord);
            }
            ImGui::SetItemTooltip("Discord shows the floor you are on and your health, through the Discord app on this computer.");
            ImGui::TextDisabled("  %s", discord_status().c_str());
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Close menu", "F1")) g_open = false;
        restart_button(true);
        if (ImGui::MenuItem("Quit")) g_quit = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Settings")) {
        if (ImGui::BeginMenu("Audio")) {
            audio_menu();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Controls")) {
            controls_menu();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Graphics")) {
            graphics_menu();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Accessibility")) {
            accessibility_menu();
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Game")) {
        game_menu();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Developer")) {
        developer_menu();
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

}  // namespace

void menu_start(SDL_Window *window);

void menu_init(SDL_Window *window, SDL_Renderer *renderer) {
    if (g_ready || window == nullptr || renderer == nullptr) return;
    g_renderer = renderer;
    ImGui::CreateContext();
    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer2_Init(renderer);
    menu_start(window);
}

bool menu_init_vulkan(SDL_Window *window) {
    GeVulkanUi ui{};
    if (g_ready || window == nullptr || !ge_gpu_backend_vulkan_ui(ui)) return false;
    ImGui::CreateContext();
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_0;
    info.Instance = ui.instance;
    info.PhysicalDevice = ui.physical_device;
    info.Device = ui.device;
    info.QueueFamily = ui.queue_family;
    info.Queue = ui.queue;
    info.RenderPass = ui.render_pass;
    info.MinImageCount = 2u;
    info.ImageCount = ui.image_count;  // >= frames in flight + 1: vertex buffers are reused
    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.DescriptorPoolSize = 64u;
    ImGui_ImplSDL2_InitForVulkan(window);
    if (!ImGui_ImplVulkan_Init(&info)) {
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    g_vulkan = true;
    menu_start(window);
    return true;
}

// Shared by both backends, once the ImGui context and backends exist.
void menu_start(SDL_Window *window) {
    g_window = window;
    IMGUI_CHECKVERSION();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;  // our settings live in SpongebobNative.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 6.0f;
    subtitles_load_font();
    game_control().pause_with_menu = spongebob_render_configuration().timing.pause_when_menu_open;
    if (const char *speed = std::getenv("PSPRECOMP_GAME_SPEED"))  // percent, e.g. 50
        game_control().speed_percent = static_cast<std::uint32_t>(std::max(10, std::atoi(speed)));
    g_ready = true;
    // PSPRECOMP_MENU_OPEN=1 starts with the menu open; =<panel> (graphics, audio,
    // controls, accessibility, game, developer) also shows that panel as a window, and
    // "textures" opens the texture window, for headless screenshots.
    if (const char *open = std::getenv("PSPRECOMP_MENU_OPEN")) {
        g_open = true;
        // Comma-separated: settings panels become a window, tool windows open.
        std::string list = open;
        for (std::size_t start = 0u; start <= list.size();) {
            std::size_t comma = list.find(',', start);
            if (comma == std::string::npos) comma = list.size();
            const std::string name = list.substr(start, comma - start);
            if (name == "textures")
                g_show_textures = true;
            else if (name != "1" && !name.empty())
                g_debug_panel = name;
            start = comma + 1u;
        }
    }
}

void menu_shutdown() {
    if (!g_ready) return;
    if (g_vulkan) {
        ge_gpu_backend_wait_idle();
        ImGui_ImplVulkan_Shutdown();
    } else {
        ImGui_ImplSDLRenderer2_Shutdown();
    }
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    g_ready = false;
}

GameControl &game_control() {
    static GameControl state;
    return state;
}

bool game_should_pause() {
    GameControl &g = game_control();
    if (!g.paused && !(g.pause_with_menu && menu_open())) return false;
    // One VBlank per advance step.
    std::uint32_t steps = g.advance_frames.load();
    while (steps > 0u && !g.advance_frames.compare_exchange_weak(steps, steps - 1u)) {}
    return steps == 0u;
}

CheatState &cheats() {
    static CheatState state;
    return state;
}

// Takes this computer's cheats: the toggles, and at most one one-shot request.
PlayerCheats take_local_cheats() {
    CheatState &c = cheats();
    PlayerCheats mine;
    if (c.infinite_health) mine.flags |= kCheatInfiniteHealth;
    if (c.infinite_lives) mine.flags |= kCheatInfiniteLives;
    if (c.moon_jump_enabled) mine.flags |= kCheatMoonJump;
    if (c.one_hit_kills) mine.flags |= kCheatOneHitKills;
    if (photo_wants_freeze()) mine.flags |= kCheatFreeze;
    mine.speed_percent = static_cast<std::uint16_t>(std::clamp<std::uint32_t>(c.move_speed_percent.load(), 5u, 1000u));
    if (c.save_position_request.exchange(false)) mine.event = CheatEvent::SavePosition;
    else if (c.load_position_request.exchange(false)) mine.event = CheatEvent::LoadPosition;
    else if (c.player2_to_player1_request.exchange(false)) mine.event = CheatEvent::Player2ToPlayer1;
    else if (c.player1_to_player2_request.exchange(false)) mine.event = CheatEvent::Player1ToPlayer2;
    else if (c.reset_camera_request.exchange(false)) mine.event = CheatEvent::ResetCamera;
    else if (c.reset_checkpoint_request.exchange(false)) mine.event = CheatEvent::ResetCheckpoint;
    else if (const std::int64_t level = c.load_level_request.exchange(-1); level >= 0) {
        mine.event = CheatEvent::LoadLevel;
        mine.value = static_cast<std::uint32_t>(level);
    }
    else if (const std::int64_t lives = c.set_lives_request.exchange(-1); lives >= 0) {
        mine.event = CheatEvent::SetLives;
        mine.value = static_cast<std::uint32_t>(std::min<std::int64_t>(lives, 99));
    } else if (const std::int64_t score = c.set_score_request.exchange(-1); score >= 0) {
        mine.event = CheatEvent::SetScore;
        mine.value = static_cast<std::uint32_t>(std::min<std::int64_t>(score, 999999));
    }
    return mine;
}

void menu_handle_event(const SDL_Event &event) {
    if (!g_ready) return;
    // The name keyboard comes first: typing there must not open menus or move the game.
    if (keyboard_handle_event(event)) return;
    // Settings > Controls is waiting for a key: take this press.
    if (g_open && g_capture_action >= 0 && event.type == SDL_KEYDOWN && event.key.repeat == 0) {
        const SDL_Scancode code = event.key.keysym.scancode;
        const auto action = static_cast<KeyAction>(g_capture_action);
        if (code == SDL_SCANCODE_BACKSPACE || code == SDL_SCANCODE_DELETE)
            set_key_binding(action, g_capture_slot, SDL_SCANCODE_UNKNOWN);
        else if (code != SDL_SCANCODE_ESCAPE)
            set_key_binding(action, g_capture_slot, code);
        g_capture_action = -1;
        return;
    }
    // Cheat hotkeys (keys the game does not use).
    if ((event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) && !ImGui::GetIO().WantCaptureKeyboard) {
        const bool down = event.type == SDL_KEYDOWN;
        switch (event.key.keysym.scancode) {
        case SDL_SCANCODE_F2: if (down && event.key.repeat == 0) photo_mode_toggle(); break;
        case SDL_SCANCODE_GRAVE: cheats().turbo_held = down; break;  // Rengoku II: Tab is Select
        default: break;
        }
    }
    if (event.type == SDL_KEYDOWN && event.key.keysym.scancode == SDL_SCANCODE_F1 && event.key.repeat == 0) {
        g_open = !g_open;
        g_capture_action = -1;
        return;
    }
    ImGui_ImplSDL2_ProcessEvent(&event);
}

void menu_render() {
    if (!g_vulkan && menu_build()) ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), g_renderer);
}

void menu_draw_vulkan(void *command_buffer) {
    if (g_vulkan) ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), static_cast<VkCommandBuffer>(command_buffer));
}

bool menu_build() {
    if (!g_ready || (!g_open && !g_show_textures && !photo_mode_active() && !keyboard_active() &&
                     !speedrun_overlay_visible() && !achievements_banner_visible()))
        return false;
    if (g_vulkan)
        ImGui_ImplVulkan_NewFrame();
    else
        ImGui_ImplSDLRenderer2_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    if (g_open) draw_menu_bar();
    if (g_open) restart_question();
    if (g_show_textures) texinspect::window(&g_show_textures);
    photo_overlay();
    speedrun_overlay();
    achievements_overlay();
    keyboard_draw();
    if (g_open && !g_debug_panel.empty()) {
        ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Once);
        bool keep = true;
        if (ImGui::Begin(g_debug_panel.c_str(), &keep, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (g_debug_panel == "graphics") graphics_menu();
            else if (g_debug_panel == "audio") audio_menu();
            else if (g_debug_panel == "controls") controls_menu();
            else if (g_debug_panel == "accessibility") accessibility_menu();
            else if (g_debug_panel == "game") game_menu();
            else if (g_debug_panel == "developer") developer_menu();
        }
        ImGui::End();
        if (!keep) g_debug_panel.clear();
    }
    if (!g_controls_drawn) g_capture_action = -1;  // the panel closed while waiting for a key
    g_controls_drawn = false;
    ImGui::Render();
    return true;
}

bool menu_open() { return g_ready && g_open; }

bool menu_quit_requested() { return g_quit; }

std::uint64_t menu_texture_create(const std::uint8_t *rgba, std::uint32_t width, std::uint32_t height) {
    if (!g_ready || rgba == nullptr || width == 0u || height == 0u) return 0u;
    if (g_vulkan) {
        GeVulkanUiTexture texture{};
        if (!ge_gpu_backend_create_ui_texture(rgba, width, height, texture)) return 0u;
        const VkDescriptorSet set =
            ImGui_ImplVulkan_AddTexture(texture.sampler, texture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        const auto id = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(set));
        g_ui_textures[id] = texture;
        return id;
    }
    // ABGR8888 on little endian = bytes R, G, B, A.
    SDL_Texture *texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC,
                                             static_cast<int>(width), static_cast<int>(height));
    if (texture == nullptr) return 0u;
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest);
    SDL_UpdateTexture(texture, nullptr, rgba, static_cast<int>(width * 4u));
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(texture));
}

void menu_texture_destroy(std::uint64_t texture) {
    if (texture == 0u) return;
    if (g_vulkan) {
        const auto found = g_ui_textures.find(texture);
        if (found == g_ui_textures.end()) return;
        ge_gpu_backend_wait_idle();
        ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(static_cast<std::uintptr_t>(texture)));
        ge_gpu_backend_destroy_ui_texture(found->second);
        g_ui_textures.erase(found);
        return;
    }
    SDL_DestroyTexture(reinterpret_cast<SDL_Texture *>(static_cast<std::uintptr_t>(texture)));
}

void menu_set_game_texture(SDL_Texture *texture) {
    g_game_texture = texture;
    apply_texture_filter();
}

}  // namespace spongebob
