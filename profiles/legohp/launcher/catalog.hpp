#pragma once
// What the launcher shows from the game's archive (archive.hpp): its movies and
// its music, with names. The archive has none: these come from watching and
// listening to each file.

#include "archive.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace spookycerberus {

struct MovieFile {
    int number{};       // the archive entry
    std::string title;
    std::string note;   // a line for its tooltip
    bool background{};  // one of those that play behind the main page
    std::filesystem::path file;  // a loose file on the disc (LEGO Harry Potter's cutscenes); empty: in the archive
};

struct MovieFolder {
    std::string title;
    std::vector<MovieFile> movies;
};

// The story first, then the other languages, then the trailers; a movie the list
// does not know goes to "Other".
std::vector<MovieFolder> find_movies(const GameArchive &archive);
// LEGO Harry Potter's cutscenes (USRDIR/cutscenes/y<year>_<level>[_<part>].fmv), by year.
std::vector<MovieFolder> find_cutscenes(const std::filesystem::path &folder);

struct MusicTrack {
    int number{-1};  // the archive entry; -1 = the disc's SND0.AT3
    std::string title;
    std::string code;  // the program's own name for it (BGM_BOSS); empty when it has none
    std::filesystem::path file;  // a loose file on the disc (LEGO Harry Potter's music/*.at3); empty: in the archive
};

// Every piece of the game's music (44 ATRAC3plus tracks), the title theme first.
std::vector<MusicTrack> find_music(const GameArchive &archive);

}  // namespace spookycerberus
