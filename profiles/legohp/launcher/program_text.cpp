#include "program_text.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <fstream>
#include <iterator>
#include <set>

namespace spookycerberus {
namespace {

// A whole, valid UTF-8 run, its letters' code points in `points`.
bool utf8(const std::string &text, std::vector<char32_t> &points) {
    points.clear();
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const int extra = c < 0x80u ? 0 : (c >> 5u) == 6u ? 1 : (c >> 4u) == 14u ? 2 : (c >> 3u) == 30u ? 3 : -1;
        if (extra < 0 || (extra > 0 && c < 0xC2u) || i + static_cast<std::size_t>(extra) >= text.size()) return false;
        char32_t point = extra == 0 ? c : c & (0x3Fu >> extra);
        for (int k = 1; k <= extra; ++k) {
            const unsigned char next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0u) != 0x80u) return false;
            point = (point << 6u) | (next & 0x3Fu);
        }
        points.push_back(point);
        i += static_cast<std::size_t>(extra) + 1u;
    }
    return true;
}

bool is_vowel(char32_t c) {
    switch (c | 0x20u) {
    case 'a': case 'e': case 'i': case 'o': case 'u': case 'y': return true;
    default: return false;
    }
}

// Words a person wrote, not numbers or code bytes that happen to be printable.
bool readable(const std::vector<char32_t> &points) {
    if (points.size() < 5u) return false;
    std::size_t good = 0u, letters = 0u, run = 0u, best = 0u;
    bool vowel_in_run = false, word = false;
    std::size_t cjk = 0u;
    for (const char32_t c : points) {
        if (c < 0x20u && c != '\r' && c != '\n' && c != '\t') return false;
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        cjk += c >= 0x3000u ? 1u : 0u;
        if (letter) {
            ++letters;
            vowel_in_run = run == 0u ? is_vowel(c) : vowel_in_run || is_vowel(c);
            if (++run >= 3u && vowel_in_run) word = true;
        } else {
            run = 0u;
        }
        best = std::max(best, run);
        good += letter || (c >= '0' && c <= '9') || c >= 0x80u || std::string_view(" .,:;%!?/_-()'\"\r\n\t#[]<>=+*&@").find(static_cast<char>(c)) != std::string_view::npos;
    }
    const bool japanese = cjk >= 4u;
    if (cjk != 0u && !japanese) return false;  // a stray one: code bytes, not text
    return (word || japanese) && good * 10u >= points.size() * 9u && (japanese || letters * 2u >= points.size() || best >= 4u);
}

bool identifier(const std::string &text) {
    return !text.empty() && !std::isdigit(static_cast<unsigned char>(text[0])) &&
           std::all_of(text.begin(), text.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

ProgramTextKind kind_of(const std::string &text, const std::vector<char32_t> &points) {
    if (std::count_if(points.begin(), points.end(), [](char32_t c) { return c >= 0x3000u; }) >= 4) return ProgramTextKind::Japanese;
    const bool path = text.find(":/") != std::string::npos;
    const auto ends = [&](std::string_view end) { return text.size() > end.size() && text.ends_with(end); };
    if (path && (ends(".c") || ends(".cpp") || ends(".h"))) return ProgramTextKind::Source;
    if (identifier(text)) return ProgramTextKind::Names;
    // Whole sentences, line breaks for the screen, accented letters: what the player reads.
    const bool accents = std::any_of(points.begin(), points.end(), [](char32_t c) { return c >= 0x80u; });
    const bool sentence = std::isupper(static_cast<unsigned char>(text[0])) && (text.back() == '.' || text.back() == '?') &&
                          text.find('%') == std::string::npos && text.find(':') == std::string::npos;
    if (text.find("\r\n") != std::string::npos || accents || (sentence && text.find(' ') != std::string::npos))
        return ProgramTextKind::Player;
    return ProgramTextKind::Developers;
}

}  // namespace

std::vector<ProgramText> read_program_text(const std::filesystem::path &eboot) {
    std::ifstream in(eboot, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::vector<ProgramText> found;
    std::set<std::string> seen;
    std::vector<char32_t> points;
    for (std::size_t at = 0; at < bytes.size();) {
        const std::size_t end = std::min(bytes.find('\0', at), bytes.size());
        std::string text = bytes.substr(at, end - at);
        at = end + 1u;
        // Section names (.rodata) and the program's own symbol tables are the compiler's, not the developers'.
        if (text.empty() || text[0] == '.' || !utf8(text, points) || !readable(points)) continue;
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (!seen.insert(text).second) continue;
        found.push_back({text, kind_of(text, points)});
    }
    return found;
}

}  // namespace spookycerberus
