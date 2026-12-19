// Rengoku II: the on-screen keyboard for the player's name (see rengoku_keyboard.hpp).
//
// The keys are a grid, like on the PSP: four rows of characters and a row of
// actions. A highlight shows where the controller is; the computer's keyboard
// types directly and the mouse clicks keys, so the highlight only matters with
// a controller.
//
// PSPRECOMP_KEYBOARD_TYPE=<text> types that text by itself, one character every
// 10 frames, then presses Done (headless tests; see rengoku_utility.cpp).

#include "rengoku_keyboard.hpp"

#include <SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cstdlib>
#include <mutex>

namespace spongebob {
namespace {

constexpr int kColumns = 10;
constexpr int kCharacterRows = 4;
constexpr const char *kUpper[kCharacterRows]{"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ-.'!", "0123456789"};
constexpr const char *kLower[kCharacterRows]{"abcdefghij", "klmnopqrst", "uvwxyz-.'!", "0123456789"};

// The last row: each action covers some columns.
enum class Action { Case, Space, Delete, Done };
struct ActionKey { Action action; const char *label; int first, last; };
constexpr ActionKey kActions[]{
    {Action::Case, "Aa", 0, 1}, {Action::Space, "Space", 2, 5}, {Action::Delete, "Delete", 6, 7}, {Action::Done, "Done", 8, 9},
};

struct Keyboard {
    std::mutex mutex;
    bool active{};
    std::string prompt, text, suggested;
    std::size_t max_characters{};
    int row{}, column{};
    bool upper{true};
    std::optional<std::string> result;
    int stick_x{}, stick_y{};  // -1, 0, 1: a move happens when the stick leaves the centre
    // PSPRECOMP_KEYBOARD_TYPE
    std::string auto_text;
    std::size_t auto_next{};
    int auto_frames{};
};

Keyboard &keyboard() {
    static Keyboard state;
    return state;
}

const ActionKey &action_at(int column) {
    for (const ActionKey &key : kActions)
        if (column >= key.first && column <= key.last) return key;
    return kActions[0];
}

// Everything below runs with the mutex held.
void type(Keyboard &k, char c) {
    if (c < 0x20 || c > 0x7E || k.text.size() >= k.max_characters) return;
    k.text += c;
}

void finish(Keyboard &k, std::string answer) {
    k.result = std::move(answer);
    k.active = false;
}

void press(Keyboard &k, Action action) {
    switch (action) {
    case Action::Case: k.upper = !k.upper; break;
    case Action::Space: type(k, ' '); break;
    case Action::Delete: if (!k.text.empty()) k.text.pop_back(); break;
    case Action::Done: finish(k, k.text); break;
    }
}

void press_highlighted(Keyboard &k) {
    if (k.row < kCharacterRows) type(k, (k.upper ? kUpper : kLower)[k.row][k.column]);
    else press(k, action_at(k.column).action);
}

void move(Keyboard &k, int dx, int dy) {
    if (dy != 0) {
        // From the action row, go back to the middle of the action's columns.
        k.row = (k.row + dy + kCharacterRows + 1) % (kCharacterRows + 1);
    }
    if (dx != 0) {
        if (k.row == kCharacterRows) {
            const ActionKey &key = action_at(k.column);
            k.column = dx > 0 ? (key.last + 1) % kColumns : (key.first + kColumns - 1) % kColumns;
            k.column = action_at(k.column).first;
        } else {
            k.column = (k.column + dx + kColumns) % kColumns;
        }
    }
}

}  // namespace

void keyboard_open(const std::string &prompt, const std::string &text, std::size_t max_characters) {
    Keyboard &k = keyboard();
    std::lock_guard lock(k.mutex);
    k.active = true;
    k.prompt = prompt;
    k.suggested = text;
    k.max_characters = std::max<std::size_t>(max_characters, 1u);
    k.text = text.substr(0, k.max_characters);
    k.row = k.column = 0;
    k.upper = true;
    k.result.reset();
    k.stick_x = k.stick_y = 0;
    const char *auto_text = std::getenv("PSPRECOMP_KEYBOARD_TYPE");
    k.auto_text = auto_text != nullptr ? auto_text : "";
    k.auto_next = 0u;
    k.auto_frames = 0;
    if (!k.auto_text.empty()) k.text.clear();
    SDL_StartTextInput();
}

bool keyboard_active() {
    Keyboard &k = keyboard();
    std::lock_guard lock(k.mutex);
    return k.active;
}

std::optional<std::string> keyboard_take_result() {
    Keyboard &k = keyboard();
    std::lock_guard lock(k.mutex);
    std::optional<std::string> result = std::move(k.result);
    k.result.reset();
    return result;
}

bool keyboard_handle_event(const SDL_Event &event) {
    Keyboard &k = keyboard();
    std::lock_guard lock(k.mutex);
    if (!k.active) return false;
    switch (event.type) {
    case SDL_TEXTINPUT:
        for (const char *c = event.text.text; *c != '\0'; ++c) type(k, *c);
        return true;
    case SDL_KEYDOWN:
        switch (event.key.keysym.scancode) {
        case SDL_SCANCODE_BACKSPACE: press(k, Action::Delete); break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: press(k, Action::Done); break;
        case SDL_SCANCODE_ESCAPE: finish(k, k.suggested); break;
        default: break;
        }
        return true;  // the game gets no keys while the keyboard is open
    case SDL_KEYUP:
        return true;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (event.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(k, 0, -1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(k, 0, 1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: move(k, -1, 0); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: move(k, 1, 0); break;
        case SDL_CONTROLLER_BUTTON_A: press_highlighted(k); break;           // Cross
        case SDL_CONTROLLER_BUTTON_X: press(k, Action::Delete); break;       // Square
        case SDL_CONTROLLER_BUTTON_Y: press(k, Action::Space); break;        // Triangle
        case SDL_CONTROLLER_BUTTON_B: finish(k, k.suggested); break;         // Circle
        case SDL_CONTROLLER_BUTTON_BACK: press(k, Action::Case); break;      // Select
        case SDL_CONTROLLER_BUTTON_START: press(k, Action::Done); break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP:
        return true;
    case SDL_CONTROLLERAXISMOTION: {
        constexpr int kThreshold = 16000;
        const int value = event.caxis.value;
        const int direction = value > kThreshold ? 1 : value < -kThreshold ? -1 : 0;
        if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
            if (direction != 0 && direction != k.stick_x) move(k, direction, 0);
            k.stick_x = direction;
        } else if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            if (direction != 0 && direction != k.stick_y) move(k, 0, direction);
            k.stick_y = direction;
        }
        return true;
    }
    default:
        return false;  // the mouse goes on to ImGui, which draws the keys
    }
}

void keyboard_draw() {
    Keyboard &k = keyboard();
    std::lock_guard lock(k.mutex);
    if (!k.active) return;
    if (!k.auto_text.empty() && ++k.auto_frames % 10 == 0) {
        if (k.auto_next < k.auto_text.size()) type(k, k.auto_text[k.auto_next++]);
        else if (k.auto_frames > static_cast<int>(k.auto_text.size() + 6u) * 10) press(k, Action::Done);
    }
    if (!k.active) return;

    const ImGuiIO &io = ImGui::GetIO();
    // Sized to the window: about 60% of its width, whatever the resolution.
    const float scale = std::max(1.0f, io.DisplaySize.y / 540.0f);
    const float key = 34.0f * scale, gap = 6.0f * scale;
    const float width = kColumns * key + (kColumns - 1) * gap;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 14.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.05f, 0.07f, 0.09f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.85f, 0.55f, 0.15f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##keyboard", nullptr, flags)) {
        ImGui::SetWindowFontScale(scale);
        ImGui::TextUnformatted(k.prompt.c_str());
        // The name so far, with a cursor and how much room is left.
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
        ImGui::BeginChild("##text", ImVec2(width, key * 1.1f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        const bool blink = static_cast<int>(ImGui::GetTime() * 2.0) % 2 == 0;
        const std::string shown = k.text + (blink && k.text.size() < k.max_characters ? "_" : " ");
        ImGui::SetCursorPosY((key * 1.1f - ImGui::GetTextLineHeight()) * 0.5f);
        ImGui::TextUnformatted(shown.c_str());
        const std::string count = std::to_string(k.text.size()) + "/" + std::to_string(k.max_characters);
        ImGui::SameLine(width - ImGui::CalcTextSize(count.c_str()).x - 12.0f * scale);
        ImGui::TextDisabled("%s", count.c_str());
        ImGui::EndChild();
        ImGui::PopStyleColor();

        const ImVec4 lit(0.85f, 0.55f, 0.15f, 1.0f);
        const auto key_button = [&](const char *label, float w, bool highlighted) {
            if (highlighted) ImGui::PushStyleColor(ImGuiCol_Button, lit);
            const bool clicked = ImGui::Button(label, ImVec2(w, key));
            if (highlighted) ImGui::PopStyleColor();
            return clicked;
        };
        for (int row = 0; row < kCharacterRows; ++row) {
            for (int column = 0; column < kColumns; ++column) {
                if (column > 0) ImGui::SameLine();
                const char c = (k.upper ? kUpper : kLower)[row][column];
                const char label[] = {c, '#', '#', static_cast<char>('0' + row), static_cast<char>('0' + column), '\0'};
                if (key_button(label, key, k.row == row && k.column == column)) {
                    k.row = row;
                    k.column = column;
                    type(k, c);
                }
            }
        }
        for (const ActionKey &action : kActions) {
            if (action.first > 0) ImGui::SameLine();
            const int span = action.last - action.first + 1;
            const bool highlighted = k.row == kCharacterRows && action_at(k.column).first == action.first;
            if (key_button(action.label, span * key + (span - 1) * gap, highlighted)) {
                k.row = kCharacterRows;
                k.column = action.first;
                press(k, action.action);
            }
        }
        ImGui::TextDisabled("Keyboard: type, Enter = done, Esc = keep \"%s\"", k.suggested.c_str());
        ImGui::TextDisabled("Controller: Cross = key, Square = delete, Triangle = space");
        ImGui::TextDisabled("            Select = Aa, Start = done, Circle = keep");
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

}  // namespace spongebob
