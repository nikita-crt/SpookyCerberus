#pragma once
// The text left inside the game's program (the decrypted EBOOT): its error messages, the paths of the developers'
// source files, the names of its parts, the messages it shows the player in five languages and in Japanese.

#include <filesystem>
#include <string>
#include <vector>

namespace spookycerberus {

enum class ProgramTextKind { Developers, Source, Names, Player, Japanese };
inline constexpr const char *kProgramTextKinds[] = {"Messages for the developers", "Source files", "Names of its parts",
                                                    "Messages for the player", "Japanese"};

struct ProgramText {
    std::string text;  // UTF-8, as stored
    ProgramTextKind kind{};
};

// Every readable line of the program, once each, in the program's order. Empty when it cannot be read.
std::vector<ProgramText> read_program_text(const std::filesystem::path &eboot);

}  // namespace spookycerberus
