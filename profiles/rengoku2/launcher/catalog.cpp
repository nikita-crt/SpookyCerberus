#include "catalog.hpp"

#include <cstdio>
#include <map>
#include <vector>

namespace cyborgkitty {
namespace {

struct Known {
    int folder;  // 0 the story, 1 other languages, 2 trailers
    const char *title;
    const char *note;
    bool background;
};

// ULUS-10127's movies, by archive entry. The ones in five languages come in the
// order English, French, Italian, German, Spanish.
const std::map<int, Known> &known_movies() {
    static const std::map<int, Known> movies = {
        {3, {0, "Opening", "The tower, and the A.D.A.M. fighting. It plays when the game starts.", true}},
        {70, {0, "Open your eyes", "Beatrice calls Gram back.", true}},
        {78, {0, "A legacy of slaughter", "The prologue: how the androids' war began.", true}},
        {75, {0, "The A.D.A.M. and the tower", "An android in the dark, then before the round tower.", true}},
        {76, {0, "Ending and credits", "With the staff, Heaven movie staff included.", false}},
        {77, {0, "Ending and credits (second copy)", "The same ending, kept twice on the disc.", false}},
        {85, {0, "Staff credits", "The full credits, on black.", false}},
        {4, {1, "Opening (copy 2)", "The opening is kept once per language; the picture is the same.", false}},
        {5, {1, "Opening (copy 3)", "The opening is kept once per language; the picture is the same.", false}},
        {6, {1, "Opening (copy 4)", "The opening is kept once per language; the picture is the same.", false}},
        {7, {1, "Opening (copy 5)", "The opening is kept once per language; the picture is the same.", false}},
        {71, {1, "Open your eyes (French)", "Ouvre les yeux...", false}},
        {72, {1, "Open your eyes (Italian)", "Apri gli occhi...", false}},
        {73, {1, "Open your eyes (German)", "Öffne deine Augen...", false}},
        {74, {1, "Open your eyes (Spanish)", "Abre tus ojos...", false}},
        {79, {1, "A legacy of slaughter (French)", "Tous ces siècles de massacres...", false}},
        {80, {1, "A legacy of slaughter (Italian)", "Poteva un retaggio di stragi...", false}},
        {81, {1, "A legacy of slaughter (German)", "Wenn das Vermächtnis aus Zerstörung besteht...", false}},
        {82, {1, "A legacy of slaughter (Spanish)", "¿Puede la masacre y la destrucción...", false}},
        {83, {2, "Japanese trailer", "Text in Japanese: left from the Japanese release.", false}},
        {84, {2, "Hudson trailer", "\"Hudson presents\": fights, and Neverland's name at the end.", true}},
    };
    return movies;
}

}  // namespace

std::vector<MovieFolder> find_movies(const GameArchive &archive) {
    std::vector<MovieFolder> folders{{"The story", {}}, {"Other languages", {}}, {"Trailers", {}}, {"Other", {}}};
    for (const ArchiveEntry &entry : archive.entries()) {
        if (!entry.is("PSMF")) continue;
        const auto known = known_movies().find(entry.number);
        if (known == known_movies().end()) {
            folders[3].movies.push_back({entry.number, "Movie " + std::to_string(entry.number), {}, false});
            continue;
        }
        const Known &k = known->second;
        folders[static_cast<std::size_t>(k.folder)].movies.push_back({entry.number, k.title, k.note, k.background});
    }
    // The story in the order it is told.
    static const int order[] = {3, 70, 78, 75, 76, 77, 85};
    std::vector<MovieFile> sorted;
    for (const int number : order)
        for (const MovieFile &movie : folders[0].movies)
            if (movie.number == number) sorted.push_back(movie);
    folders[0].movies = sorted;
    std::erase_if(folders, [](const MovieFolder &folder) { return folder.movies.empty(); });
    return folders;
}

std::vector<MusicTrack> find_music(const GameArchive &archive) {
    std::vector<MusicTrack> tracks;
    int count = 0;
    for (const ArchiveEntry &entry : archive.entries()) {
        if (!entry.is("RIFF")) continue;
        // Entry 13 is what the title screen plays (979,096 samples, as the game's log shows).
        if (entry.number == 13) {
            tracks.insert(tracks.begin(), {entry.number, "Title theme"});
            continue;
        }
        char title[24];
        std::snprintf(title, sizeof title, "Track %02d", ++count);
        tracks.push_back({entry.number, title});
    }
    return tracks;
}

}  // namespace cyborgkitty
