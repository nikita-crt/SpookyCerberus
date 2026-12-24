#pragma once
// The museum's Text room: every line of the game's text, in its five languages
// (docs/formats/rengoku2.md). The text sits in tables: u32 0, u32 count, then
// where each record starts; a record is u32 1, u32 groups, where each group
// starts (from the record); a group is u32 kind (2: text), u32 count, where each
// string starts (from the group); a string is u16 length, then UTF-16.
// A record has its languages (English, French, German, Italian, Spanish) as five
// groups, or as ten strings (each with a second, mostly "OK"; the last may
// lack it) in one group.
// Some characters are the game font's own: the PSP's buttons and a few signs.

#include "archive.hpp"
#include "fib.hpp"

#include <array>
#include <string>
#include <vector>

namespace spookycerberus {

constexpr int kLanguages = 5;
extern const char *const kLanguageNames[kLanguages];

struct TextLine {
    int record{};
    std::array<std::string, kLanguages> text;  // UTF-8; buttons as U+E001 circle, U+E002 cross, U+E003 triangle, U+E004 square
};

struct TextBook {
    std::string title, about;
    int number{};  // archive file
    std::vector<TextLine> lines;
};

std::vector<TextBook> read_texts(GameArchive &archive);
std::vector<TextBook> read_fib_texts(FibArchive &archive);
// The text with the buttons written out ("(Circle)"), for lists and files.
std::string plain_text(const std::string &text);

}  // namespace spookycerberus
