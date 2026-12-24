#include "texts.hpp"

#include <cctype>
#include <cstring>

namespace spookycerberus {

const char *const kLanguageNames[kLanguages] = {"English", "French", "German", "Italian", "Spanish"};

namespace {

std::uint32_t u32(const std::uint8_t *p) { return p[0] | (p[1] << 8u) | (p[2] << 16u) | (std::uint32_t{p[3]} << 24u); }

void put_utf8(std::string &out, std::uint32_t c) {
    if (c < 0x80u) out += static_cast<char>(c);
    else if (c < 0x800u) out += static_cast<char>(0xC0u | (c >> 6u)), out += static_cast<char>(0x80u | (c & 63u));
    else out += static_cast<char>(0xE0u | (c >> 12u)), out += static_cast<char>(0x80u | ((c >> 6u) & 63u)), out += static_cast<char>(0x80u | (c & 63u));
}

// The game font's own characters, as what they show.
std::uint32_t shown_as(std::uint32_t c) {
    switch (c) {
    case 0x015A: case 0x011A: return 0xE001;  // circle
    case 0x013E: return 0xE002;               // cross
    case 0x0161: return 0xE003;               // triangle
    case 0x015F: return 0xE004;               // square
    case 0x0167: return 0x203A;               // the arrow between buttons (shown as ›)
    case 0x016A: return 0x2026;               // the "more below" mark
    case 0x0123: return 0x2026;               // …
    case 0x0105: case 0x0100: return 0x2022;  // bullets
    case 0x027A: return 0x2122;               // ™
    case 0x027B: return 0x00AB;               // «
    case 0x027C: return 0x00BB;               // »
    case 0x0084: return 0x201E;               // „
    case 0x009C: return 0x0153;               // œ
    default: return c;
    }
}

std::string decode(const std::uint8_t *p, std::size_t length) {
    std::string out;
    for (std::size_t i = 0; i < length; ++i) {
        const std::uint32_t c = p[2 * i] | (p[2 * i + 1] << 8u);
        if (c == 0u) break;
        if (c == '\r') continue;
        put_utf8(out, shown_as(c));
    }
    return out;
}

// Every string of a record, in order. Empty when it is not one.
bool record_strings(const std::uint8_t *r, std::size_t size, std::vector<std::string> &out, int &groups_out) {
    if (size < 12u) return true;
    const std::uint32_t groups = u32(r + 4);
    if (groups > 64u || 8u + 4u * groups > size) return false;
    groups_out = static_cast<int>(groups);
    for (std::uint32_t g = 0; g < groups; ++g) {
        const std::uint32_t at = u32(r + 8 + 4 * g);
        if (at + 8u > size) return false;
        const std::uint32_t kind = u32(r + at), count = u32(r + at + 4);
        if (kind != 2u) continue;
        if (count > 1000u || at + 8u + 4u * count > size) return false;
        for (std::uint32_t k = 0; k < count; ++k) {
            const std::uint32_t s = at + u32(r + at + 8 + 4 * k);
            if (s + 2u > size) return false;
            const std::size_t length = std::min<std::size_t>(r[s] | (r[s + 1] << 8u), (size - s - 2u) / 2u);
            out.push_back(decode(r + s + 2, length));
        }
    }
    return true;
}

}  // namespace

std::vector<TextBook> read_texts(GameArchive &archive) {
    struct Known {
        int number;
        const char *title, *about;
    };
    static const Known kBooks[] = {
        {0, "Language choice", "The first screen: the game asks which language to use."},
        {10, "System messages", "Loading, saving, the memory stick and the DLC download."},
        {18, "Tutorial and hints", "The tutorial's instructions and the hints on each floor."},
        {23, "Dialogue", "What the androids and the bosses say: the story, in their words."},
        {29, "Robot parts", "Every part an android can wear, and what each is called."},
        {30, "Weapons and terms", "The weapons, the parts' slots and the game's other names."},
        {31, "The in-game manual", "The help pages: status, weapons, terminals, menus, controls."},
        {67, "Network", "Ad hoc play: the WLAN switch, matches and connections."},
        {1090, "Story scripts", "The scenes' scripts: who speaks, the music (#bgm), the floors (#start)."},
    };
    std::vector<TextBook> books;
    for (const Known &known : kBooks) {
        const ArchiveEntry *file = archive.find(known.number);
        if (file == nullptr) continue;
        const std::vector<std::uint8_t> d = archive.read(*file);
        if (d.size() < 16u || u32(d.data()) != 0u) continue;
        const std::uint32_t count = u32(d.data() + 4);
        if (count == 0u || 8u + 4u * count > d.size()) continue;
        TextBook book{known.title, known.about, known.number, {}};
        for (std::uint32_t k = 0; k < count; ++k) {
            const std::uint32_t from = u32(d.data() + 8 + 4 * k);
            const std::uint32_t to = k + 1u < count ? u32(d.data() + 12 + 4 * k) : static_cast<std::uint32_t>(d.size());
            if (from >= to || to > d.size()) continue;
            std::vector<std::string> strings;
            int groups = 0;
            if (!record_strings(d.data() + from, to - from, strings, groups)) continue;
            TextLine line;
            line.record = static_cast<int>(k);
            if (groups == kLanguages && strings.size() >= kLanguages) {  // a group per language: its first string
                std::size_t at = 0;
                const std::size_t each = strings.size() / kLanguages;
                for (int l = 0; l < kLanguages; ++l, at += each) line.text[l] = strings[at];
            } else if (strings.size() == 2u * kLanguages || strings.size() == 2u * kLanguages - 1u) {  // the last may lack its second
                for (int l = 0; l < kLanguages; ++l) line.text[l] = strings[2 * l];
            } else if (strings.size() == kLanguages) {
                for (int l = 0; l < kLanguages; ++l) line.text[l] = strings[l];
            } else if (!strings.empty()) {
                line.text[0] = strings[0];
            }
            bool any = false;
            for (const std::string &t : line.text) any |= !t.empty();
            if (any) book.lines.push_back(std::move(line));
        }
        if (!book.lines.empty()) books.push_back(std::move(book));
    }
    return books;
}

std::string plain_text(const std::string &text) {
    static const std::pair<const char *, const char *> kButtons[] = {
        {"\xEE\x80\x81", "(Circle)"}, {"\xEE\x80\x82", "(Cross)"}, {"\xEE\x80\x83", "(Triangle)"}, {"\xEE\x80\x84", "(Square)"}};
    std::string out = text;
    for (const auto &[code, words] : kButtons)
        for (std::size_t at = out.find(code); at != std::string::npos; at = out.find(code, at)) out.replace(at, 3, words);
    return out;
}

namespace {

std::string latin1_to_utf8(const std::uint8_t *p, std::size_t len) {
    std::string out;
    out.reserve(len + len / 8u);
    for (std::size_t i = 0; i < len; ++i) {
        const std::uint8_t c = p[i];
        if (c == '\r') continue;
        put_utf8(out, c);
    }
    return out;
}

// TT Fusion .loc file: starts with u32 key_off (8), u32 val_off, then null-terminated Latin-1 strings.
std::vector<std::string> parse_loc_entries(const std::vector<std::uint8_t> &bytes) {
    std::vector<std::string> out;
    if (bytes.size() < 12u) return out;
    const std::uint32_t key_off = u32(bytes.data());
    const std::uint32_t val_off = u32(bytes.data() + 4u);
    if (key_off != 8u || val_off >= bytes.size()) {
        // Fallback: split printable null-terminated chunks.
        std::size_t start = 0u;
        for (std::size_t i = 0u; i <= bytes.size(); ++i) {
            if (i == bytes.size() || bytes[i] == 0u) {
                if (i > start) out.push_back(latin1_to_utf8(bytes.data() + start, i - start));
                start = i + 1u;
            }
        }
        return out;
    }
    std::size_t pos = val_off;
    while (pos < bytes.size()) {
        std::size_t end = pos;
        while (end < bytes.size() && bytes[end] != 0u) ++end;
        if (end > pos) out.push_back(latin1_to_utf8(bytes.data() + pos, end - pos));
        pos = end + 1u;
    }
    return out;
}

}  // namespace

std::vector<TextBook> read_fib_texts(FibArchive &archive) {
    std::vector<TextBook> books;
    struct LocLang {
        const char *code;
        int slot;  // index into kLanguageNames (0..4), or -1 for standalone book
        const char *label;
    };
    static constexpr LocLang kLangs[] = {
        {"uk", 0, "English (UK)"},
        {"us", 0, "English (US)"},
        {"fr", 1, "French"},
        {"de", 2, "German"},
        {"it", 3, "Italian"},
        {"es", 4, "Spanish"},
        {"da", -1, "Danish"},
    };
    static const char *const kStems[] = {
        "credits", "text", "game", "main", "ui", "frontend", "menu", "menus", "hud", "help",
        "tutorial", "story", "system", "common", "global", "misc", "spells", "potions", "items",
    };

    for (const char *stem : kStems) {
        TextBook merged;
        merged.title = std::string(stem);
        if (!merged.title.empty()) merged.title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(merged.title[0])));
        merged.about = "localisation/" + std::string(stem) + "_*.loc (FUSE1.00 archive)";
        std::vector<std::string> base_lines;

        for (const LocLang &lang : kLangs) {
            const std::string path = std::string("localisation/") + stem + "_" + lang.code + ".loc";
            const std::vector<std::uint8_t> bytes = archive.read(path);
            if (bytes.empty()) continue;
            // Skip duplicate US file if UK already populated English.
            if (std::strcmp(lang.code, "us") == 0 && !merged.lines.empty() && !merged.lines[0].text[0].empty()) {
                continue;
            }
            const std::vector<std::string> raw = parse_loc_entries(bytes);
            if (raw.empty()) continue;

            // Split multi-line blocks (like credits) into readable lines grouped in chunks.
            std::vector<std::string> chunks;
            for (const std::string &block : raw) {
                std::string cur;
                std::size_t line_count = 0u;
                for (std::size_t i = 0u; i <= block.size(); ++i) {
                    if (i == block.size() || block[i] == '\n') {
                        if (!cur.empty()) {
                            chunks.push_back(cur);
                            cur.clear();
                        }
                        ++line_count;
                        continue;
                    }
                    cur += block[i];
                }
                (void)line_count;
            }
            if (chunks.empty()) continue;

            if (lang.slot < 0) {
                TextBook extra;
                extra.title = merged.title + " (" + lang.label + ")";
                extra.about = path;
                for (std::size_t i = 0u; i < chunks.size(); ++i) {
                    TextLine line;
                    line.record = static_cast<int>(i);
                    line.text[0] = chunks[i];
                    extra.lines.push_back(std::move(line));
                }
                books.push_back(std::move(extra));
                continue;
            }

            if (merged.lines.size() < chunks.size()) merged.lines.resize(chunks.size());
            for (std::size_t i = 0u; i < chunks.size(); ++i) {
                merged.lines[i].record = static_cast<int>(i);
                merged.lines[i].text[lang.slot] = chunks[i];
            }
        }
        if (!merged.lines.empty()) books.push_back(std::move(merged));
    }
    return books;
}

}  // namespace spookycerberus
