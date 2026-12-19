#include "history.hpp"

#include <cstring>

namespace spookycerberus {

// Translated from the Spanish original. The font has no Japanese glyphs, so Japanese titles
// are given in romaji.
const std::vector<HistoryChapter> &history_chapters() {
    static const std::vector<HistoryChapter> chapters = {
        {"A tower of androids",
         {
             "Rengoku II: The Stairway to H.E.A.V.E.N. (Rengoku Ni in Japan) is an action game for the PlayStation "
             "Portable, made by Neverland and released in 2006. It is the sequel to Rengoku: The Tower of Purgatory, "
             "which came out in Japan in January 2005. The player controls a combat android, an A.D.A.M., that climbs "
             "a tower while piecing its past back together.",
             "It brought together two things rarely seen on an early handheld. It adapts the moral architecture of a "
             "fourteenth-century poem, and it makes the character's own body the thing the player customises.",
             "This page follows four questions: what can be documented about how the game was made and published; how "
             "its structure relates to Dante's Purgatory; what critics thought of its systems; and what changed from "
             "the first game.",
             "The main finding is structural: the tower's first seven floors follow the seven sins in the same order as "
             "the Purgatory. Critics were divided, with 51/100 on Metacritic. Personalisation kept their interest; "
             "repetitive combat wore it down.",
         }},
        {"Making and release",
         {
             "Neverland developed the game; Hudson published it in Japan and Konami everywhere else. It came out in "
             "Japan on April 27, 2006, at 5,040 yen. Konami showed it, playable, at E3 that May. It then reached North "
             "America on September 12, Europe on October 20 and Australia on December 8.",
             "@dates",
             "# Art and music",
             "Jun Suemi designed the characters and the stages, as in the first game. The illustrator is also known for "
             "his work on the Wizardry series. GAME Watch noted that the android's gear looks futuristic, but that its "
             "organic shapes bring it closer to fantasy than to science fiction.",
             "Hong Kong composer Chan Kwong-wing, known for the film Infernal Affairs, took part in the music. How much "
             "is unclear: GAME Watch credits him with image songs, not the whole soundtrack, while a Japanese game music "
             "wiki lists him as the game's composer.",
             "# What changed from the first game",
             "The previews promised more than 300 weapons, four-player wireless modes and downloadable content, and a "
             "more colourful look. No statement from the developers was found that presents these changes as an answer "
             "to the first game's reviews, so that link remains a guess.",
         }},
        {"Gram and the tower",
         {
             "The A.D.A.M.s (Autonomous Dueling Armed Machines) were so effective that they ended war. With no conflicts "
             "left, they were locked in a tower to fight as gladiators. Humanity died out centuries ago, so the fights "
             "go on with no one to watch.",
             "The hero is a unit that recovers fragments of the memory of Captain Gram, a human mercenary. Three figures "
             "explain why the tower exists:",
             "- Beatrice, an operator who loved Gram, designed the tower to wake his memories.",
             "- Virgil, president of the Deucalion group, wanted the androids to become conscious and go out into the "
             "world.",
             "- Deucalion, the artificial intelligence Gram faces at the end, hopes he will fight for ever.",
             "The floor bosses are Gram's old comrades, turned into androids. Giant Bomb agrees, but tells their origin "
             "differently: a virtual-reality combat program built from the memories of dead soldiers. Both are "
             "community sources, and the difference could not be settled.",
         }},
        {"Dante's Purgatory",
         {
             "The Japanese press recognised the Divine Comedy behind the game. A direct comparison shows how precise the "
             "debt is: the seven floors follow the order of the seven terraces of Mount Purgatory.",
             "@purgatory",
             "The tower is often compared with the circles of Hell, but its logic is the opposite: you climb, and the "
             "sins go from the gravest at the bottom to the lightest near the top. Three bosses (Mars, Briareos and "
             "Alcmaeon) may also share one source: the carvings of the proud punished that Dante sees in canto XII.",
             "# The guides, turned around",
             "The game keeps the poem's main figures, but swaps their religious role for human motives:",
             "- Gram as Dante. Both are pilgrims climbing a moral structure. Gram starts with no memory, and the "
             "strongest sword in the game is called Dante.",
             "- Beatrice, from guide to maker. In the poem Beatrice appears in canto XXX and leads Dante to God. In the "
             "game she brings Gram's comrades back so he will fight them and remember. When she explains this, Gram "
             "attacks her hologram.",
             "- Virgil, from guide to schemer. Virgil walks with Dante and vanishes in canto XXX, when Beatrice arrives. "
             "In the game, Virgil hides the tower's real purpose: to make conscious androids.",
             "- Deucalion, the false god. In Ovid, Deucalion survives the flood and repopulates the earth. In the game, "
             "the name belongs to an artificial intelligence presiding over a world without people. It calls Gram "
             "\"god of war\" and barely fights back.",
             "The secondary characters follow the same pattern. Statius walks with the poets towards the summit, while "
             "the game's Statius guards lust. The Griffin, \"one person in two natures\" (canto XXXI), is usually read as "
             "a symbol of Christ; Gryphus is a traitor.",
             "# A purgatory with no redemption",
             "The title sums up the reversal: rengoku means \"purgatory\". In Dante, suffering in Purgatory has an end: it "
             "cleanses souls so they can rise to God. In Rengoku II that horizon has vanished along with humanity.",
             "Gram does not move up through penance but through violence. He defeats his old comrades, takes their "
             "weapons and gets his memory back with them. The climb keeps the poem's shape, but not its promise.",
         }},
        {"How it plays",
         {
             "# A body to build",
             "The android's body has five sections: head, torso, left arm, right arm and legs. Each weapon works only on "
             "some sections and changes how that part looks. Weapons are fixed to the body instead of held, and can be "
             "chained into combos.",
             "# Combat and resources",
             "Fighting means managing two resources: each weapon's energy and the heat it builds up. Using the same "
             "weapon over and over overheats it and puts it out of action for a while. The sequel added weapon "
             "attributes, such as stun, and stages that shape tactics.",
             "# Progress",
             "The currency is elixir skin, which raises health, resistances and the number of equipment slots. To move "
             "on you beat each floor's sub-bosses and then its boss.",
             "Losing has a price: your gear stays where you fell, except in boss fights. The manual sends you back to the "
             "tower's lower level, though TV Tropes says the entrance of the current floor. The H.E.A.V.E.N. mode "
             "stretches the climb to floor 99.",
             "# Playing together",
             "Up to four people can fight wirelessly with a single copy of the game. Infrastructure mode also let "
             "players download weapon data from the official site.",
         }},
        {"Built for the PSP",
         {
             "The first PSP had 32 MB of memory and a 480 x 272 screen. It had a single analog stick, which made the "
             "camera hard to control in 3D games. Rengoku II answers with a lock-on system.",
             "Without lock-on, left and right turn the android on the spot and up and down move it forward and back. "
             "With lock-on, sideways movement circles the enemy.",
             "@controls",
             "Davis (GameSpot) puts lock-on on the right button; GamerNode and Robotic_Attack agree on the left. The "
             "double-tap dodge costs precision: Robotic_Attack reported frequent accidental dodges with the analog stick, "
             "and tank-like handling with the d-pad.",
             "# Heat, ammunition and overkill",
             "Each body part has its own heat gauge, which turns red when it overheats. When a weapon runs out of uses, "
             "the game takes it away for a while and equips the next one in the slot, if there is one. Damage heals "
             "gradually.",
             "Hitting an enemy that is already beaten, before it falls apart, raises a reward percentage. This overkill "
             "mechanic rewards aggression with more elixir skin.",
             "Not everyone liked the feel. One player review called the combat stiff and noted that knockdowns break the "
             "lock-on, while praising how fast it comes back.",
             "# Models and rooms",
             "The android's look changes with the weapons fitted to each part, and the status screen lets you turn the "
             "model and change its colour. It is the game's most distinctive visual trait: every equipment choice shows.",
             "The stages are plainer. Worthplaying described them as repeated squares and rectangles with different "
             "textures. Each room's doors lock until the enemies are gone. That split may also have eased the load on "
             "the hardware, but no technical source confirms it.",
             "# Frame rate",
             "The PPSSPP community lists the game among the PSP titles that run at 30 frames per second, and made a "
             "patch for 60. One user said it doubled the speed of almost every animation, which suggests the game's "
             "logic is tied to its original frame rate.",
             "# Presentation",
             "The story is told with text over illustrated backgrounds, in short scenes. The music split reviewers: "
             "Robotic_Attack compared it favourably with European techno, while Worthplaying found it irritating.",
             "Pancratium mode offers local ad hoc battles for four players. The official site mode downloaded equipment "
             "data to the Memory Stick over an infrastructure connection.",
         }},
        {"The H.E.A.V.E.N. challenge",
         {
             "H.E.A.V.E.N. is what comes after the campaign, and holds the story's true ending. It opens after beating "
             "Gryphus on floor 8 and walking through the door behind you when you return to Primordium, floor zero. It "
             "has 99 floors in three stretches, with a boss every 11:",
             "- H.E.A.V.E.N.-A (floors 1 to 33). Gear and upgrades are lost. Losing sends you four floors down.",
             "- H.E.A.V.E.N.-B (floors 34 to 66). Stats go back to basic. Losing destroys the gear you wear and sends you "
             "back to floor 34.",
             "- H.E.A.V.E.N.-C (floors 67 to 99). Stats are kept, but not the campaign's gear. Losing throws you out of "
             "the tower.",
             "TV Tropes differs on one point: it says losing in stretch B also throws you out. Taken together, these "
             "penalties bring the mode close to a roguelike, though no source uses the word.",
             "# HEAVEN-99 and the final choice",
             "The H.E.A.V.E.N. tower is a copy of the first game's, with the same music. Its last guardian wears the "
             "first hero's gear. Then comes a wave of lesser enemies and, at last, Deucalion.",
             "Deucalion does not attack. It wishes Gram joy in fighting for ever and offers him a teleporter back into the "
             "game. If the player attacks, it falls in a few hits and the final scene begins. Gram understands that "
             "fighting on is pointless, walks through the door it guarded and looks at the world from the top of the "
             "tower. After the credits he is gone, and his fate is left open.",
             "In the first game, Deucalion also watches over the tower and Gryphus is its guardian; at the end the hero "
             "is allowed to leave. Meeting an android with his gear on HEAVEN-99 suggests he never escaped the fighting, "
             "if it is the same character.",
             "The mode turns a dungeon-crawler habit on its head. The reward for clearing 99 floors is not a weapon or a "
             "throne, but the chance to stop fighting.",
         }},
        {"Reception",
         {
             "Rengoku II scored 51/100 on Metacritic from 24 reviews: one positive (4%), 14 mixed (58%) and nine "
             "negative (38%). Ten individual scores, from highest to lowest:",
             "@scores",
             "The mean is 52.1 (standard deviation 20.0) and the median 57.0. The average hides a wide disagreement: 60 "
             "points separate the highest score from the lowest. The three lowest come from American print magazines, "
             "though Hardcore Gamer, also a magazine, gave the highest.",
             "GameSpot's review sums up that ambivalence. Davis praised the level design, the colour and a "
             "customisation he compared with Diablo and Armored Core. He also pointed out repetitive enemies, combat "
             "that runs out of steam before the end, and overwrought, poorly translated text. His verdict: the sequel "
             "refines the original idea without fully making up for its tedium.",
         }},
        {"Two towers",
         {
             "Rengoku II works almost as an expanded retelling of the original: it keeps the premise and the structure, "
             "but changes the stage design and the focus of the story.",
             "@sequel",
             "The critical improvement was uneven. None of the first game's 30 reviews on Metacritic were positive, "
             "against one of 24 for the sequel. Metacritic rose eight points and GameSpot 1.2, but Famitsu gave both "
             "games the same score and IGN rated the sequel a tenth lower. Nor was the original's control a matter of "
             "agreement: GameSpot found it clumsy, while PSX Extreme gave it 8 out of 10.",
             "The two stories stand alone, so the sequel can be played without knowing the first. With its variety of "
             "gear and its fuller story, it is arguably the best way into the series. It also looks back: the boss of "
             "HEAVEN-99 is the first hero or, at least, an A.D.A.M. with his gear.",
         }},
        {"What came after",
         {
             "# The third game that never was",
             "The series was to continue with Rengoku: The End of the Century, an action-adventure game for "
             "PlayStation 3, with Neverland as developer and Hudson as publisher. It was cancelled before release. No "
             "official announcement, cancellation date or images were found.",
             "Both companies disappeared soon after. Konami absorbed Hudson Soft on March 1, 2012. Neverland suspended "
             "operations on November 29, 2013 and filed for bankruptcy.",
             "# The mobile version",
             "On February 6, 2006, Hudson began offering Rengoku: The Network of Deucalion in Japan, an adaptation of "
             "the first game for FOMA 901i and 902i phones, on its HUDSON Real3D service for 315 yen a month. It kept "
             "the eight floors and let players save at any time, but had no wireless battles. No evidence was found that "
             "a copy survives.",
             "# Prototypes and DLC",
             "No sources were found documenting prototypes, cut levels or unused files in Rengoku II, nor any record of "
             "the downloadable content promised before release or of whether it can still be had. The manual already "
             "warned that the online service was temporary and could end without notice. Finding nothing does not prove "
             "that material does not exist, but it marks a gap in the game's preservation.",
         }},
        {"Fighting for ever",
         {
             "Repetition, the flaw GameSpot pointed to most, matches the story's theme: androids condemned to fight "
             "without end. That makes the monotony readable as true to the story. Still, no source says the effect was "
             "deliberate, and fitting the theme does not take away the fatigue critics described.",
             "Customisation works the other way. The body you can rebuild gives the player variety inside a repetitive "
             "structure. It also extends the hero's identity crisis: he looks for who he was while replacing every part "
             "of himself.",
             "Rengoku II is a sequel that widened its predecessor's arsenal, colour and stage variety without changing "
             "its basic combat. Its debt to Dante goes beyond the setting: it keeps the order of the seven sins, reuses "
             "the poem's guides and turns a redeeming climb into a loop.",
             "With the third game cancelled, the H.E.A.V.E.N. challenge became the series' last word. That ending fits "
             "its theme: the story ends when the player chooses to stop fighting.",
             "# Limits of this account",
             "- The story was rebuilt mostly from community sources, without editorial review.",
             "- Nine of the ten scores come from a secondary compilation; only GameSpot's review was read directly.",
             "- The sample of scores is small and not random: its statistics only describe it.",
             "- No interviews with the developers or sales figures were found.",
             "- The game itself was not played for this research. Spooky Cerberus may change that.",
         }},
        {"Sources",
         {
             "Agustin (2006, October 31). PSP review: Rengoku II: The Stairway to H.E.A.V.E.N. Worthplaying.",
             "Alicia (2005, May 10). PSP review: Rengoku: The Tower of Purgatory. Worthplaying.",
             "Alighieri, D. Divine Comedy, Purgatory (H. W. Longfellow and C. E. Norton, trans.). Project Gutenberg. "
             "(Original work c. 1321.)",
             "Aniwota Wiki. Rengoku Ni: The Stairway to H.E.A.V.E.N. Retrieved December 17, 2026.",
             "Asteriamon (2016, December 16). Rengoku II: The Stairway to Heaven [60FPS Patch] - PSP gameplay (PPSSPP). "
             "YouTube.",
             "Cheat Code Central. Hudson Soft closing.",
             "Cocker, G. (2006, May 9). E3 06: Konami unveils Rengoku 2. GameSpot.",
             "Davis, R. (2005, April 26). Rengoku: Tower of Purgatory review. GameSpot.",
             "Davis, R. (2006, May 9). E3 06: Rengoku 2 preshow report. GameSpot.",
             "Davis, R. (2006, September 29). Rengoku II: The Stairway to H.E.A.V.E.N. review. GameSpot.",
             "Dengeki Online. Rengoku Ni: The Stairway to H.E.A.V.E.N. special page.",
             "GameFAQs. Rengoku II: The Stairway to H.E.A.V.E.N. - Cheats; Rengoku: The End of the Century. Retrieved "
             "December 17, 2026.",
             "GamerNode. Rengoku II: Stairway to H.E.A.V.E.N. review.",
             "Giant Bomb. Rengoku (franchise); Rengoku II: The Stairway to H.E.A.V.E.N. (game). Retrieved December 17, "
             "2026.",
             "Gram. Rengoku Wiki (Fandom). Retrieved December 17, 2026.",
             "Hodgkins, C. (2013, November 29). Rune Factory's Neverland Company suspends operations, files for "
             "bankruptcy. Anime News Network.",
             "Ishida, K. (2006, April 21). Hudson's PSP Rengoku Ni: The Stairway to H.E.A.V.E.N., the latest in its "
             "original SF action RPG. GAME Watch.",
             "ivory_soul. Some great ideas shoved into an awful package [user review]. GameFAQs.",
             "Konami Digital Entertainment (2006). Rengoku II [instruction manual]. Internet Archive.",
             "K-tai Watch (2006). Hudson's i-appli version of the action RPG Rengoku.",
             "Metacritic. Rengoku II: The Stairway to H.E.A.V.E.N. and Rengoku: The Tower of Purgatory critic reviews. "
             "Retrieved December 17, 2026.",
             "Minna de Kimeru Game Ongaku Best 100. Rengoku Ni. Retrieved December 17, 2026.",
             "MobyGames. Rengoku II: Stairway to H.E.A.V.E.N. Retrieved December 17, 2026.",
             "Nico Nico Daihyakka. Rengoku Ni. Retrieved December 17, 2026.",
             "Ovid. The Metamorphoses of Ovid, Books I-VII (H. T. Riley, trans.). Project Gutenberg. (Original work "
             "c. 8.)",
             "PPSSPP Forums. 60FPS patches for PSP games that run at 30FPS; 60 FPS patches master list (2017).",
             "Provo, F. (2005, May 27). Rengoku: Tower of Purgatory review. PSX Extreme.",
             "PSP Developer Wiki. SKU models. Retrieved December 17, 2026.",
             "Rengoku. TV Tropes. Retrieved December 17, 2026.",
             "Rengoku II: The Stairway to H.E.A.V.E.N.; Rengoku: The Tower of Purgatory. Wikipedia. Retrieved December "
             "17, 2026.",
             "Rengoku: The End of the Century. Rengoku Wiki (Fandom). Retrieved December 17, 2026.",
             "Robotic_Attack (2015, May 30). Rengoku II: The Stairway to H.E.A.V.E.N. (PSP) review [user review]. "
             "HonestGamers.",
             "The Video Game Console Library. 7th generation.",
         }},
    };
    return chapters;
}

const HistoryTable *history_table(const char *name) {
    static const HistoryTable dates = {
        {"", "Date", "Notes"},
        {
            {"Japan", "April 27, 2006", "Hudson, 5,040 yen"},
            {"E3", "May 2006", "Shown by Konami, playable"},
            {"North America", "September 12, 2006", "Konami"},
            {"Europe", "October 20, 2006", "Konami"},
            {"Australia", "December 8, 2006", "Konami"},
        },
    };
    static const HistoryTable purgatory = {
        {"Floor", "Sin", "Boss", "Reference", "In the game"},
        {
            {"1", "Pride", "Mars", "God of war; in the carvings of canto XII", "Abused his AI suit and was consumed by it"},
            {"2", "Envy", "Lycaon", "Impious king punished by Jupiter (Ovid, book I)", "Envied Gram's strength"},
            {"3", "Wrath", "Minos", "Judge of Hell, mentioned in canto I", "Acted in fury and chased Gryphus alone"},
            {"4", "Sloth", "Briareos", "Fallen giant, carvings of canto XII", "Avoided every effort; died fleeing"},
            {"5", "Avarice", "Sphinx", "Sphinx, named by Beatrice in canto XXXIII", "Coveted his comrades' suits"},
            {"6", "Gluttony", "Alcmaeon", "Matricide, carvings of canto XII", "Sees Gram as his food"},
            {"7", "Lust", "Statius", "The poet Statius, present from canto XXI", "Lusts for the thrill of combat"},
            {"8", "Paradise", "Gryphus", "The Griffin that draws the chariot, cantos XXIX-XXXII", "The tower's champion, a traitor comrade"},
        },
    };
    static const HistoryTable controls = {
        {"Action", "Input", "Source"},
        {
            {"Lock on, or switch enemy", "L", "Robotic_Attack (2015)"},
            {"Strafe", "R, held", "GamerNode"},
            {"Turn 180 degrees", "Unreadable in the manual consulted", "Konami (2006)"},
            {"Dodge or dash", "Double-tap a direction", "Konami (2006)"},
            {"Head weapon", "Triangle", "Robotic_Attack (2015)"},
            {"Left arm weapon", "Square", "Robotic_Attack (2015)"},
            {"Right arm weapon", "Circle", "Robotic_Attack (2015)"},
            {"Torso weapon", "Cross", "Robotic_Attack (2015)"},
            {"Change slot", "SELECT", "Konami (2006)"},
        },
    };
    static const HistoryTable scores = {
        {"Publication", "Score", "Out of 100"},
        {
            {"Hardcore Gamer", "4/5", "80.0"},
            {"GameSpy", "3.5/5", "70.0"},
            {"Famitsu", "27/40", "67.5"},
            {"GameSpot", "6.4/10", "64.0"},
            {"IGN", "5.9/10", "59.0"},
            {"GameZone", "5.5/10", "55.0"},
            {"Jeuxvideo.com", "9/20", "45.0"},
            {"Electronic Gaming Monthly", "3/10", "30.0"},
            {"PlayStation: The Official Magazine", "3/10", "30.0"},
            {"Official U.S. PlayStation Magazine", "2/10", "20.0"},
        },
    };
    static const HistoryTable sequel = {
        {"", "The Tower of Purgatory (2005)", "The Stairway to H.E.A.V.E.N. (2006)"},
        {
            {"Release", "Japan: Jan 27, 2005; North America: Apr 26, 2005; Europe: Feb 10, 2006",
             "Japan: Apr 27, 2006; North America: Sep 12, 2006; Europe: Oct 20, 2006"},
            {"Story", "An android becomes conscious and tries to escape the tower",
             "A tragic story of love and memory between Gram and Beatrice"},
            {"Tower", "Random floors, rectangular rooms in browns and greys", "Eight themed floors, wider and more colourful"},
            {"Bosses", "Closer to high-level enemies", "Unique characters, Gram's old comrades; Minos and Gryphus return"},
            {"Control and combat", "Clumsy and simple, says GameSpot", "Better pace, though combat is still repetitive"},
            {"Losing", "Gear lost for good", "Gear can be recovered, except against floor bosses"},
            {"Content", "Four-player multiplayer", "300+ weapons, DLC, four-player multiplayer and H.E.A.V.E.N. mode"},
            {"Metacritic", "43/100 (unfavourable)", "51/100 (mixed)"},
            {"Famitsu", "27/40", "27/40"},
            {"GameSpot", "5.2/10", "6.4/10"},
            {"IGN", "6.0/10", "5.9/10"},
        },
    };
    if (std::strcmp(name, "@dates") == 0) return &dates;
    if (std::strcmp(name, "@purgatory") == 0) return &purgatory;
    if (std::strcmp(name, "@controls") == 0) return &controls;
    if (std::strcmp(name, "@scores") == 0) return &scores;
    if (std::strcmp(name, "@sequel") == 0) return &sequel;
    return nullptr;
}

}  // namespace spookycerberus
