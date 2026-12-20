#include "catalog.hpp"

#include <algorithm>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

namespace spookycerberus {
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
            folders[3].movies.push_back({entry.number, "Movie " + std::to_string(entry.number), {}, false, {}});
            continue;
        }
        const Known &k = known->second;
        folders[static_cast<std::size_t>(k.folder)].movies.push_back({entry.number, k.title, k.note, k.background, {}});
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

namespace {

// The cutscenes' file names run their words together: here split, in the order
// of the books (the sort order of each year's list).
constexpr std::pair<const char *, const char *> kCutsceneLevels[] = {
    {"mainintro", "Main Intro"},
    {"privetdrive", "Privet Drive"},
    {"gringotts", "Gringotts"},
    {"platform9", "Platform 9"},
    {"gryffindor", "Gryffindor"},
    {"quidditchmatch", "Quidditch Match"},
    {"mountaintroll", "Mountain Troll"},
    {"restrictedsection", "Restricted Section"},
    {"theforbiddenforest", "The Forbidden Forest"},
    {"forbiddencorridor", "Forbidden Corridor"},
    {"theburrow", "The Burrow"},
    {"borginburkes", "Borgin Burkes"},
    {"slytherin", "Slytherin"},
    {"thepolyjuicepotion", "The Polyjuice Potion"},
    {"collectingingredients", "Collecting Ingredients"},
    {"tomriddlesdiary", "Tom Riddles Diary"},
    {"spiderhollow", "Spider Hollow"},
    {"chamberofsecrets", "Chamber of Secrets"},
    {"hogwartsexpress", "Hogwarts Express"},
    {"hogsmeade", "Hogsmeade"},
    {"timeturner", "Time Turner"},
    {"shriekingshack", "Shrieking Shack"},
    {"peterpettigrew", "Peter Pettigrew"},
    {"freeingsirius", "Freeing Sirius"},
    {"quidditchworldcup", "Quidditch World Cup"},
    {"thefirstchallenge", "The First Challenge"},
    {"prefectbathroom", "Prefect Bathroom"},
    {"thesecondchallenge", "The Second Challenge"},
    {"thethirdchallenge", "The Third Challenge"},
};

}  // namespace

std::vector<MovieFolder> find_cutscenes(const std::filesystem::path &folder) {
    struct Found {
        int year, level, part;  // part: the number after the last '_' (none: 1), 99 for an "outro"
        std::string name;       // the level's part of the file name
        MovieFile movie;
    };
    std::vector<Found> found;
    std::error_code error;
    for (const auto &item : std::filesystem::directory_iterator(folder, error)) {
        const std::string stem = item.path().stem().string();
        if (item.path().extension() != ".fmv" || stem.size() < 4u || stem[0] != 'y' || stem[2] != '_') continue;
        Found f{stem[1] - '0', 1000, 1, stem.substr(3u), {}};
        if (const std::size_t under = f.name.rfind('_'); under != std::string::npos) {
            f.part = std::atoi(f.name.c_str() + under + 1u);
            f.name.resize(under);
        } else if (f.name.size() > 5u && f.name.ends_with("outro")) {
            f.part = 99;
            f.name.resize(f.name.size() - 5u);
        }
        std::string title = f.name;
        for (std::size_t i = 0u; i < std::size(kCutsceneLevels); ++i)
            if (f.name == kCutsceneLevels[i].first) f.level = static_cast<int>(i), title = kCutsceneLevels[i].second;
        f.movie = {-1, title, "cutscenes/" + item.path().filename().string(), true, item.path()};
        found.push_back(std::move(f));
    }
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) {
        return std::tie(a.year, a.level, a.name, a.part) < std::tie(b.year, b.level, b.name, b.part);
    });
    // Numbered when a level has more than one.
    for (std::size_t i = 0u; i < found.size();) {
        std::size_t end = i;
        while (end < found.size() && found[end].year == found[i].year && found[end].name == found[i].name) ++end;
        for (std::size_t k = i; end - i > 1u && k < end; ++k) {
            MovieFile &movie = found[k].movie;
            movie.title += found[k].part == 99 ? " (outro)" : " (part " + std::to_string(k - i + 1u) + ")";
        }
        i = end;
    }
    std::vector<MovieFolder> folders;
    for (const Found &f : found) {
        const std::string title = "Year " + std::to_string(f.year);
        if (folders.empty() || folders.back().title != title) folders.push_back({title, {}});
        folders.back().movies.push_back(f.movie);
    }
    return folders;
}

namespace {

// The program's music list (a table of name and archive file pairs in the EBOOT), in its order, with a title for each.
struct NamedTrack {
    int number;
    const char *code, *title;
};
constexpr NamedTrack kNamedTracks[] = {
    {13, "BGM_HK_OPEN", "Title theme"},
    {131, "BGM_0F", "Floor 0"},          {132, "BGM_1F", "Floor 1"},
    {133, "BGM_2F", "Floor 2"},          {134, "BGM_3F", "Floor 3"},
    {135, "BGM_4F", "Floor 4"},          {136, "BGM_5F", "Floor 5"},
    {137, "BGM_6F", "Floor 6"},          {138, "BGM_7F", "Floor 7"},
    {139, "BGM_8F", "Floor 8"},          {154, "BGM_HK_8F", "Floor 8, another version"},
    {140, "BGM_MIDBOSS", "Mid-boss"},    {141, "BGM_BOSS", "Boss"},
    {142, "BGM_GOD", "God"},             {143, "BGM_PRE_BOSS", "Before a boss"},
    {144, "BGM_POST_BOSS", "After a boss"},
    {145, "BGM_PRE_GOD", "Before a god"},
    {146, "BGM_POST_GOD", "After a god"},
    {147, "BGM_PRE_LASTBOSS", "Before the last boss"},
    {148, "BGM_POST_LASTBOSS", "After the last boss"},
    {149, "BGM_OLD_BOSS", "Old boss theme"},
    {150, "BGM_STAFFROLL", "Credits"},
    {151, "BGM_BEATRICE1", "Beatrice 1"}, {152, "BGM_BEATRICE2", "Beatrice 2"},
    {153, "BGM_BEATRICE3", "Beatrice 3"},
    {130, "BGM_VS_1", "Versus"},
    {155, "BGM_BGM_R1_MAIN_01", "R1 main 1"},     {156, "BGM_BGM_R1_MAIN_02", "R1 main 2"},
    {157, "BGM_BGM_R1_MAIN_03", "R1 main 3"},     {158, "BGM_BGM_R1_MAIN_04", "R1 main 4"},
    {159, "BGM_BGM_R1_BATTLE_01", "R1 battle 1"}, {160, "BGM_BGM_R1_BATTLE_02", "R1 battle 2"},
    {161, "BGM_BGM_R1_BATTLE_03", "R1 battle 3"}, {162, "BGM_BGM_R1_BATTLE_04", "R1 battle 4"},
    {163, "BGM_BGM_R1_BATTLE_05", "R1 battle 5"}, {164, "BGM_BGM_R1_BATTLE_06", "R1 battle 6"},
    {165, "BGM_BGM_R1_EVENT_01", "R1 event 1"},   {166, "BGM_BGM_R1_EVENT_02", "R1 event 2"},
    {167, "BGM_BGM_R1_EVENT_03", "R1 event 3"},   {168, "BGM_BGM_R1_EVENT_04", "R1 event 4"},
    {169, "BGM_BGM_R1_EVENT_05", "R1 event 5"},   {170, "BGM_BGM_R1_EVENT_06", "R1 event 6"},
    {171, "BGM_BGM_R1_EVENT_07", "R1 event 7"},   {172, "BGM_BGM_R1_EVENT_08", "R1 event 8"},
};

}  // namespace

std::vector<MusicTrack> find_music(const GameArchive &archive) {
    std::vector<MusicTrack> tracks;
    std::vector<bool> named;
    for (const NamedTrack &known : kNamedTracks)
        if (const ArchiveEntry *entry = archive.find(known.number); entry != nullptr && entry->is("RIFF"))
            tracks.push_back({known.number, known.title, known.code, {}});
    // Any other music on the disc, by its number.
    for (const ArchiveEntry &entry : archive.entries()) {
        if (!entry.is("RIFF")) continue;
        if (std::any_of(tracks.begin(), tracks.end(), [&](const MusicTrack &t) { return t.number == entry.number; })) continue;
        tracks.push_back({entry.number, "Unnamed track (" + std::to_string(entry.number) + ")", "", {}});
    }
    return tracks;
}

}  // namespace spookycerberus
