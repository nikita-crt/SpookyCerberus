#include "history.hpp"

#include <cstring>

namespace spookycerberus {

// A first version, kept to what is well known about the game or can be read on the disc itself
// (folder and file names, the credits). Reviews and sales are left for when they can be checked.
const std::vector<HistoryChapter> &history_chapters() {
    static const std::vector<HistoryChapter> chapters = {
        {"Four years in bricks",
         {
             "LEGO Harry Potter: Years 1-4 retells the first four books and films in toy bricks: the Philosopher's "
             "(Sorcerer's) Stone, the Chamber of Secrets, the Prisoner of Azkaban and the Goblet of Fire. Warner Bros. "
             "Interactive Entertainment published it in June 2010.",
             "@versions",
             "Like the earlier LEGO games, it is played with a friend or alone, swapping between characters. Each "
             "character can do something the others cannot, and almost everything in a room can be broken into studs "
             "or built into something new. Here the tools are spells, potions and creatures instead of lightsabers "
             "and whips.",
         }},
        {"Two games with one name",
         {
             "There were really two games. Traveller's Tales made the one for the home consoles and computers. Its "
             "sister studio TT Fusion made a different game for the handhelds, the Nintendo DS and the PSP: smaller "
             "levels, its own hub and puzzles built for a small screen.",
             "The PSP version says so itself. Its credits, on the disc, begin: \"LEGO Harry Potter: Years 1-4. "
             "Developed by TT Fusion\".",
             "# The engine",
             "TT Fusion's engine names its files after itself, with \"fn\" in front: models are .fnmdl, skeletons "
             ".bfnskl and animations .bfnanm. Levels are .lvl files and pictures .tga. They are all packed in one "
             "archive on the disc.",
         }},
        {"What is on the UMD",
         {
             "Spooky Cerberus can read the disc directly, so this chapter is counted, not quoted.",
             "@disc",
             "# The movies",
             "The fifty cutscenes are named after the moments they tell, one folder of names per year:",
             "- Year 1: the main intro, Privet Drive, Gringotts, Platform 9 3/4, Gryffindor, the mountain troll, the "
             "Quidditch match, the Restricted Section, the Forbidden Forest and the forbidden corridor.",
             "- Year 2: The Burrow, Borgin and Burkes, Slytherin, collecting ingredients, the Polyjuice Potion, the "
             "spider hollow, Tom Riddle's diary and the Chamber of Secrets.",
             "- Year 3: the Hogwarts Express, Hogsmeade, the Time-Turner, Peter Pettigrew, the Shrieking Shack and "
             "freeing Sirius.",
             "- Year 4: the Quidditch World Cup, the prefects' bathroom and the three challenges of the Triwizard "
             "Tournament.",
             "# The music",
             "The nineteen pieces of music have the names the developers gave them, typos included: \"privit_drive\", "
             "\"diagon_ally\", \"gringots\", \"libray_restricted_section\", \"voldermort\". One is called "
             "\"harrys_wondrous_world\", the name of a theme from the first film's score. They play behind this "
             "launcher: pick one next to the Music box.",
         }},
        {"Afterwards",
         {
             "The story went on in LEGO Harry Potter: Years 5-7, at the end of 2011, again with a PSP version by "
             "TT Fusion.",
             "In 2016 both games came back as LEGO Harry Potter Collection, first on the PlayStation 4 and in 2018 on "
             "the Nintendo Switch and the Xbox One. The collection is built from the home console games. The handheld "
             "versions, this one included, were left out.",
         }},
        {"Why this project",
         {
             "> It was the first video game I ever played. It came on my brother's PSP, and when he gave me the "
             "console it was the only game on it. Years later the game was remastered, but the PSP version was left "
             "out. This project is my way of giving that version the respect it deserves.",
             "Spooky Cerberus translates the PSP game's own program to run on a computer, without an emulator. It "
             "started as a challenge, a recompilation in less than a day, built on Cyborg Kitty (Rengoku II) and "
             "Ocean Crab (SpongeBob's Truth or Square).",
             "This page will grow: how the game was received, and more of what the disc holds as Spooky Cerberus "
             "learns to read it.",
         }},
        {"Sources",
         {
             "- The disc itself: its folders and file names (cutscenes, music, the archive), the program's own "
             "strings and the game's credits (localisation/credits_uk.loc, inside the archive).",
             "- The publisher, the developers, the dates and the systems are the game's widely known release facts; "
             "they still need to be checked against citable sources.",
             "- \"Why this project\" is in the words of Spooky Cerberus's author.",
         }},
    };
    return chapters;
}

const HistoryTable *history_table(const char *name) {
    static const HistoryTable versions = {
        {"", "Made by", "Systems"},
        {
            {"Home versions", "Traveller's Tales", "PlayStation 3, Xbox 360, Wii, Windows"},
            {"Handheld versions", "TT Fusion", "Nintendo DS, PSP (this one)"},
        },
    };
    static const HistoryTable disc = {
        {"On the disc", "", ""},
        {
            {"The game", "legoharrypotterpsp.fib", "One archive of 559 MB: 9,236 files, many stored several times"},
            {"Cutscenes", "cutscenes/*.fmv", "50: 14 for Year 1, 14 for Year 2, 12 for Year 3, 10 for Year 4"},
            {"Music", "music/*.at3", "19 pieces, ATRAC3plus"},
            {"Program", "EBOOT.BIN", "LEGOHarryPSP, encrypted on the disc"},
        },
    };
    if (std::strcmp(name, "@versions") == 0) return &versions;
    if (std::strcmp(name, "@disc") == 0) return &disc;
    return nullptr;
}

}  // namespace spookycerberus
