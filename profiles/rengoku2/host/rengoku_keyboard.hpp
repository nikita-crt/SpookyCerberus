#pragma once
// Rengoku II: the on-screen keyboard the game opens for the player's name
// (the PSP's system keyboard, which is not on the disc). It is drawn with the F1
// menu's Dear ImGui over the game, and it takes:
//   * the computer's keyboard: type, Backspace deletes, Enter is done,
//     Escape keeps the name the game suggested;
//   * a controller, PSP style: D-pad or stick moves, Cross types the key,
//     Square deletes, Triangle is a space, Select switches upper/lower case,
//     Start is done, Circle keeps the suggested name;
//   * the mouse or trackpad: click the keys.
// rengoku_utility.cpp opens it and gives the answer to the game.

union SDL_Event;

#include <cstddef>
#include <optional>
#include <string>

namespace spongebob {

void keyboard_open(const std::string &prompt, const std::string &text, std::size_t max_characters);
[[nodiscard]] bool keyboard_active();

// The answer once the player is done (the suggested text if they backed out),
// and the keyboard closes; nothing while they are still typing.
[[nodiscard]] std::optional<std::string> keyboard_take_result();

// From menu_handle_event: true when the keyboard used the event.
bool keyboard_handle_event(const SDL_Event &event);

// Inside the menu's ImGui frame.
void keyboard_draw();

}  // namespace spongebob
