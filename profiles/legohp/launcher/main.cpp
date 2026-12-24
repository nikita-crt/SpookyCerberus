// SpookyCerberus: the launcher's window, and the same steps from a terminal:
//   SpookyCerberus [--disc <iso>] [--eboot <decrypted EBOOT>] [--build] [--play]
// Adapted from Ocean Crab's launcher: the same steps, without its SpongeBob viewers.

#include "archive.hpp"
#include "catalog.hpp"
#include "collection.hpp"
#include "fib.hpp"
#include "media.hpp"
#include "history.hpp"
#include "models.hpp"
#include "platform.hpp"
#include "setup.hpp"
#include "program_text.hpp"
#include "sounds.hpp"
#include "texts.hpp"
#include "textures.hpp"
#include "update.hpp"

#include <SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <imgui_impl_sdlrenderer2.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <functional>
#include <atomic>
#include <future>
#include <random>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>

namespace {

namespace fs = std::filesystem;
using namespace spookycerberus;

// Work off the window's thread, one job at a time.
class Worker {
public:
    ~Worker() {
        progress.cancel = true;
        if (thread_.joinable()) thread_.join();
    }
    void run(std::function<void(Progress &)> job) {
        if (busy_) return;
        if (thread_.joinable()) thread_.join();
        error.clear();
        progress.cancel = false;
        progress.fraction = 0.f;
        progress.say("");
        busy_ = true;
        thread_ = std::thread([this, job = std::move(job)] {
            try {
                job(progress);
            } catch (const std::exception &e) {
                error = e.what();
            }
            busy_ = false;
        });
    }
    [[nodiscard]] bool busy() const { return busy_; }

    Progress progress;
    std::string error;  // read only when not busy

private:
    std::atomic<bool> busy_{false};
    std::thread thread_;
};

// A name that every file system takes.
std::string file_stem(std::string name) {
    for (char &c : name)
        if (std::strchr("<>:\"/\\|?*", c) != nullptr || static_cast<unsigned char>(c) < 32u) c = '_';
    return name;
}

bool write_bytes(const fs::path &file, const std::uint8_t *data, std::size_t size) {
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
    return static_cast<bool>(out);
}

// --extract: the game's pictures as PNG, its music (.at3, ATRAC3plus in WAV) and its movies (.pmf, PSMF) as they are.
std::vector<MusicTrack> loose_music(const fs::path &folder);

void extract_everything(const Locations &where, const fs::path &out, Progress &progress) {
    const fs::path usrdir = where.game() / "PSP_GAME" / "USRDIR";
    std::size_t tracks = 0u;
    for (const MusicTrack &track : loose_music(usrdir / "music")) {
        std::error_code ignored;
        fs::create_directories(out / "music", ignored);
        if (fs::copy_file(track.file, out / "music" / (file_stem(track.title) + ".at3"), fs::copy_options::overwrite_existing, ignored)) ++tracks;
    }
    // The models, for Blender.
    FibArchive archive(usrdir);
    progress.say("Looking for models...");
    ModelLibrary models(archive);
    while (!models.ready()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::size_t exported = 0u, listed = 0u;
    for (const ModelEntry &entry : models.entries()) {
        ++listed;
        std::string error;
        const std::optional<Model> model = models.load(entry, error);
        if (!model) continue;
        const fs::path file = out / "models" / file_stem(group_name(entry.group)) / (file_stem(entry.name) + ".glb");
        exported += export_glb(*model, 0u, file).empty() ? 1u : 0u;
        progress.say("Models: " + std::to_string(exported) + " of " + std::to_string(listed));
    }
    progress.say("Saved " + std::to_string(exported) + " models and " + std::to_string(tracks) + " pieces of music in " + out.string());
}

int terminal(const Locations &where, int argc, char **argv) {
    Progress progress;
    const auto watch = [&](const std::function<void()> &job) {
        auto done = std::async(std::launch::async, job);
        std::string last;
        while (done.wait_for(std::chrono::milliseconds(500)) != std::future_status::ready)
            if (const std::string text = progress.text(); text != last) std::cout << (last = text) << std::endl;
        done.get();
    };
    try {
        for (int i = 1; i < argc; ++i) {
            const std::string option = argv[i];
            const bool has_value = i + 1 < argc;
            if (option == "--disc" && has_value) {
                const fs::path iso = argv[++i];
                watch([&] { import_disc(where, iso, progress); });
            } else if (option == "--eboot" && has_value) {
                import_executable(where, argv[++i]);
            } else if (option == "--build") {
                if (what_is_missing(where) == Need::Disc) throw std::runtime_error("Give the disc first: --disc <iso>");
                if (what_is_missing(where) == Need::Executable && !find_executable(where))
                    throw std::runtime_error("Give the decrypted EBOOT first: --eboot <file>");
                if (what_is_missing(where) == Need::Build) watch([&] { build_game(where, progress); });
            } else if (option == "--check-update" || option == "--update") {
                Release release;
                watch([&] { release = latest_release(where, progress); });
                if (!is_newer(release.version)) {
                    std::cout << "Spooky Cerberus " << SPOOKYCERBERUS_VERSION << " is the latest version." << std::endl;
                } else if (option == "--check-update" || update_kind() == UpdateKind::Page) {
                    std::cout << "Spooky Cerberus " << release.version << " is available: " << release.page << std::endl;
                } else {
                    std::filesystem::path package;
                    watch([&] { package = download_update(release, progress); });
                    install_update(package);
                    if (update_kind() == UpdateKind::Installer) start_updated(package);
                    std::cout << "Updated to Spooky Cerberus " << release.version
                              << (update_kind() == UpdateKind::Installer ? ": follow the installer." : ".") << std::endl;
                }
            } else if (option == "--extract" && has_value) {
                const fs::path out = argv[++i];
                if (!fs::is_directory(where.game() / "PSP_GAME" / "USRDIR")) throw std::runtime_error("Give the disc first: --disc <iso>");
                watch([&] { extract_everything(where, out, progress); });
                std::cout << progress.text() << std::endl;
            } else if (option == "--play") {
                if (what_is_missing(where) != Need::Nothing) throw std::runtime_error("The game is not ready: --build");
                if (!play(where)) throw std::runtime_error("The game stopped: " + (where.data / "game.log").string());
            } else {
                std::cerr << "SpookyCerberus [--disc <iso>] [--eboot <decrypted EBOOT>] [--build] [--play]\n"
                             "          [--check-update] [--update] [--extract <folder>]\n";
                return option == "--help" ? 0 : 2;
            }
        }
        std::cout << "Done." << std::endl;
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    return 0;
}

#ifdef __linux__
fs::path program_path() {
    const char *image = std::getenv("APPIMAGE");
    return image != nullptr ? fs::path(image) : executable_path();
}

std::string shell_quoted(const std::string &text) {
    std::string quoted = "'";
    for (const char c : text) {
        if (c == '\'') quoted += "'\\''";
        else quoted += c;
    }
    return quoted + "'";
}
#endif

// Null (the first font) when the font file is missing.
ImFont *title_font = nullptr;
ImFont *step_font = nullptr;
ImFont *reading_font = nullptr;  // the History page

std::u32string utf32(const std::string &text) {
    std::u32string out;
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const int extra = c < 0x80u ? 0 : c < 0xE0u ? 1 : c < 0xF0u ? 2 : 3;
        char32_t point = extra == 0 ? c : c & (0x3Fu >> extra);
        for (int k = 1; k <= extra && i + k < text.size(); ++k) point = (point << 6u) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        out += point;
        i += static_cast<std::size_t>(extra) + 1u;
    }
    return out;
}

// A Japanese font of the system's, for the few Japanese lines the museum shows. Empty when there is none.
fs::path japanese_font() {
    static const char *const kCandidates[] = {
#ifdef _WIN32
        "C:/Windows/Fonts/YuGothM.ttc", "C:/Windows/Fonts/meiryo.ttc", "C:/Windows/Fonts/msgothic.ttc",
#else
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto/NotoSansJP-Regular.otf",
        "/usr/share/fonts/truetype/fonts-japanese-gothic.ttf", "/usr/share/fonts/vl-gothic/VL-Gothic-Regular.ttf",
#endif
    };
    for (const char *candidate : kCandidates)
        if (std::error_code error; fs::exists(candidate, error)) return candidate;
    return {};
}

// `extra`: characters beyond the usual ones that the pages will show (the program's Japanese lines).
void style(float scale, const fs::path &font, const std::u32string &extra) {
    ImGuiIO &io = ImGui::GetIO();
    if (fs::exists(font)) {
        // Latin-1 and the punctuation the game's text and these pages use (… ™ “ ” – ’ ›).
        static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0152, 0x0153, 0x2010, 0x203A, 0x2122, 0x2122, 0};
        io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(18.f * scale), nullptr, ranges);
        static std::vector<ImWchar> japanese;  // ImGui keeps the pointer until the atlas is built
        const fs::path other = extra.empty() ? fs::path() : japanese_font();
        if (!other.empty()) {
            for (const char32_t c : extra)
                if (c >= 0x2460u && c <= 0xFFEFu) japanese.insert(japanese.end(), {static_cast<ImWchar>(c), static_cast<ImWchar>(c)});
            if (!japanese.empty()) {
                japanese.push_back(0);
                ImFontConfig merge;
                merge.MergeMode = true;
                io.Fonts->AddFontFromFileTTF(other.string().c_str(), std::floor(18.f * scale), &merge, japanese.data());
            }
        }
        title_font = io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(44.f * scale));
        step_font = io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(24.f * scale));
        reading_font = io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(20.f * scale), nullptr, ranges);
    }
    ImGui::StyleColorsDark();
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowPadding = {40, 32};
    s.FramePadding = {18, 10};
    s.ItemSpacing = {12, 12};
    s.FrameRounding = 5;  // a brick's corners: only a little round
    s.GrabRounding = 4;
    s.ScrollbarRounding = 4;
    s.ScaleAllSizes(scale);
    // Toy-brick colours on Hogwarts' night: red buttons, yellow ticks and highlights, blue
    // frames and lists. (The plain colours of toy bricks; no brand's logo or lettering.)
    const ImVec4 red{0.79f, 0.10f, 0.04f, 1.f}, yellow{1.f, 0.80f, 0.f, 1.f}, blue{0.f, 0.33f, 0.75f, 1.f};
    s.Colors[ImGuiCol_WindowBg] = {0.04f, 0.06f, 0.13f, 1.f};
    s.Colors[ImGuiCol_ChildBg] = {0.03f, 0.05f, 0.11f, 0.6f};
    s.Colors[ImGuiCol_PopupBg] = {0.04f, 0.06f, 0.13f, 0.97f};
    s.Colors[ImGuiCol_Border] = {0.f, 0.33f, 0.75f, 0.45f};
    s.Colors[ImGuiCol_FrameBg] = {0.05f, 0.16f, 0.36f, 1.f};
    s.Colors[ImGuiCol_FrameBgHovered] = {0.06f, 0.24f, 0.50f, 1.f};
    s.Colors[ImGuiCol_FrameBgActive] = {0.07f, 0.30f, 0.62f, 1.f};
    s.Colors[ImGuiCol_PlotHistogram] = yellow;
    s.Colors[ImGuiCol_Button] = red;
    s.Colors[ImGuiCol_ButtonHovered] = {0.92f, 0.20f, 0.12f, 1.f};
    s.Colors[ImGuiCol_ButtonActive] = {0.58f, 0.06f, 0.02f, 1.f};
    s.Colors[ImGuiCol_Header] = {0.f, 0.33f, 0.75f, 0.55f};
    s.Colors[ImGuiCol_HeaderHovered] = {0.f, 0.40f, 0.85f, 0.8f};
    s.Colors[ImGuiCol_HeaderActive] = blue;
    s.Colors[ImGuiCol_Tab] = {0.03f, 0.20f, 0.46f, 1.f};
    s.Colors[ImGuiCol_TabHovered] = {0.f, 0.40f, 0.85f, 1.f};
    s.Colors[ImGuiCol_TabSelected] = blue;
    s.Colors[ImGuiCol_TabSelectedOverline] = yellow;
    s.Colors[ImGuiCol_SliderGrab] = yellow;
    s.Colors[ImGuiCol_SliderGrabActive] = {1.f, 0.90f, 0.40f, 1.f};
    s.Colors[ImGuiCol_CheckMark] = yellow;
    s.Colors[ImGuiCol_TitleBg] = {0.03f, 0.14f, 0.32f, 1.f};
    s.Colors[ImGuiCol_TitleBgActive] = {0.f, 0.24f, 0.55f, 1.f};
    s.Colors[ImGuiCol_ScrollbarGrab] = {0.f, 0.33f, 0.75f, 0.8f};
    s.Colors[ImGuiCol_ScrollbarGrabHovered] = blue;
    s.Colors[ImGuiCol_Separator] = {0.f, 0.33f, 0.75f, 0.5f};
    s.Colors[ImGuiCol_TextSelectedBg] = {1.f, 0.80f, 0.f, 0.35f};
    s.Colors[ImGuiCol_NavCursor] = yellow;
    s.Colors[ImGuiCol_TextDisabled] = {0.66f, 0.72f, 0.84f, 1.f};
}

// Toy-brick studs along the top of the last item (a button), in its own colour, so it
// looks like a brick. `count` 0: as many as fit.
void studs(int count = 0) {
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const float height = b.y - a.y, width = b.x - a.x;
    if (height <= 0.f || width <= 0.f) return;
    const float stud = std::clamp(height * 0.42f, 8.f, 26.f);   // across
    const float rise = stud * 0.28f;                             // how far above the top
    if (count <= 0) count = std::clamp(static_cast<int>(width / (stud * 2.2f)), 1, 8);
    const ImGuiCol which = ImGui::IsItemActive() ? ImGuiCol_ButtonActive : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button;
    const ImVec4 base = ImGui::GetStyleColorVec4(which);
    const ImU32 body = ImGui::GetColorU32(base);
    const ImU32 shade = ImGui::GetColorU32(ImVec4(base.x * 0.62f, base.y * 0.62f, base.z * 0.62f, base.w));
    const ImU32 shine = ImGui::GetColorU32(ImVec4(std::min(1.f, base.x + 0.25f), std::min(1.f, base.y + 0.25f), std::min(1.f, base.z + 0.25f), base.w));
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const float gap = width / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
        const float x = a.x + gap * (static_cast<float>(i) + 0.5f) - stud * 0.5f;
        draw->AddRectFilled({x, a.y - rise}, {x + stud, a.y + 2.f}, body, stud * 0.18f, ImDrawFlags_RoundCornersTop);
        draw->AddRect({x, a.y - rise}, {x + stud, a.y + 2.f}, shade, stud * 0.18f, ImDrawFlags_RoundCornersTop, 1.f);
        draw->AddLine({x + stud * 0.22f, a.y - rise + 2.f}, {x + stud * 0.62f, a.y - rise + 2.f}, shine, 1.5f);
    }
}

// A toy brick filling [a, b): `colour` on top, a darker lower edge, studs along the top.
void brick(ImDrawList *draw, ImVec2 a, ImVec2 b, ImU32 colour, float scale) {
    const ImVec4 c = ImGui::ColorConvertU32ToFloat4(colour);
    const ImU32 dark = ImGui::GetColorU32(ImVec4(c.x * 0.6f, c.y * 0.6f, c.z * 0.6f, c.w));
    const ImU32 light = ImGui::GetColorU32(ImVec4(std::min(1.f, c.x + 0.2f), std::min(1.f, c.y + 0.2f), std::min(1.f, c.z + 0.2f), c.w));
    const float round = 6.f * scale, edge = 7.f * scale;
    const float stud = 22.f * scale, rise = 6.f * scale;
    const int count = std::clamp(static_cast<int>((b.x - a.x) / (stud * 2.4f)), 2, 10);
    const float gap = (b.x - a.x) / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
        const float x = a.x + gap * (static_cast<float>(i) + 0.5f) - stud * 0.5f;
        draw->AddRectFilled({x, a.y - rise}, {x + stud, a.y + 2.f}, colour, 4.f * scale, ImDrawFlags_RoundCornersTop);
        draw->AddRect({x, a.y - rise}, {x + stud, a.y + 2.f}, dark, 4.f * scale, ImDrawFlags_RoundCornersTop, 1.f);
        draw->AddLine({x + stud * 0.2f, a.y - rise + 2.f * scale}, {x + stud * 0.6f, a.y - rise + 2.f * scale}, light, 2.f * scale);
    }
    draw->AddRectFilled(a, b, dark, round);
    draw->AddRectFilled(a, {b.x, b.y - edge}, colour, round);
    draw->AddLine({a.x + round, a.y + 1.5f * scale}, {b.x - round, a.y + 1.5f * scale}, light, 1.5f * scale);
}


// LEGO Harry Potter's music: loose ATRAC3plus files in USRDIR/music, named by the
// developers ("privit_drive.at3"). Titles for the list, in the files' order.
std::vector<MusicTrack> loose_music(const fs::path &folder) {
    static const std::pair<const char *, const char *> kTitles[] = {
        {"hp_title", "Title theme"},
        {"harrys_wondrous_world", "Harry's Wondrous World"},
        {"privit_drive", "Privet Drive"},
        {"diagon_ally", "Diagon Alley"},
        {"gringots", "Gringotts"},
        {"knockturn", "Knockturn Alley"},
        {"station", "The station"},
        {"hogwarts", "Hogwarts"},
        {"learn_to_fly", "Learning to fly"},
        {"potionclass", "Potions class"},
        {"troll", "The troll"},
        {"hp_quidich", "Quidditch"},
        {"libray_restricted_section", "The Restricted Section"},
        {"fluffy_harp", "Fluffy's harp"},
        {"devils_snare_flying_keys", "Devil's Snare and the flying keys"},
        {"chess", "Wizard's chess"},
        {"forbiddenforest", "The Forbidden Forest"},
        {"voldermort", "Voldemort"},
        {"boss_duelingballisk", "Boss: the Basilisk"},
    };
    std::vector<MusicTrack> tracks;
    std::error_code error;
    std::vector<fs::path> files;
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, error))
        if (entry.path().extension() == ".at3" || entry.path().extension() == ".AT3") files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    for (const auto &[stem, title] : kTitles)  // the known ones in story order
        for (const fs::path &file : files)
            if (file.stem() == stem) tracks.push_back({-1, title, stem, file});
    for (const fs::path &file : files)  // anything else, by its own name
        if (std::none_of(tracks.begin(), tracks.end(), [&](const MusicTrack &track) { return track.file == file; }))
            tracks.push_back({-1, file.stem().string(), file.stem().string(), file});
    return tracks;
}

// How [Launcher] MusicTrack names a track: its file's name, or its number in the archive.
std::string track_setting(const MusicTrack &track) { return track.file.empty() ? std::to_string(track.number) : track.code; }

class Window {
public:
    explicit Window(const Locations &where) : where_(where), need_(what_is_missing(where)) {}
    int run();

private:
    bool open();
    void close();
    void frame();
    void step(const char *title);
    void terminal_help(const char *arguments);
    // Step by step: the decrypted EBOOT with PPSSPP.
    void eboot_help();
    void browse(const char *title, const char *pattern);
    void accept(const fs::path &file);
    void refresh();
    void check_for_updates();
    void updates();
    void whats_new();
    // The disc's XMB look (media.hpp).
    void load_media();
    void media_frame();
    void background();
    void header();
    void music_controls();
    // The game's movies (catalog.hpp), and its music to choose from.
    void movies_list();
    std::vector<std::uint8_t> movie_data(const MovieFile &movie) const;
    bool movies_playable() const;
    void movie_player();
    void play_movie(const MovieFile &movie);
    void stop_movie();
    void background_movie_frame();
    void stop_background_movie();
    void play_track(std::size_t index);
    // The Textures gallery (textures.hpp).
    void texture_page();
    void show_texture(std::size_t index);
    SDL_Texture *thumbnail(std::size_t index);
    void drop_thumbnails();
    void archive_note();
    std::unique_ptr<TextureLibrary> textures_;
    bool textures_open_{};
    char texture_filter_[64]{};
    int texture_kind_{};
    bool texture_gallery_{true};
    bool texture_actual_size_{};
    std::size_t texture_index_{~std::size_t{0}};  // the one picked
    std::optional<Image> texture_;
    SDL_Texture *texture_view_{};
    std::map<std::size_t, SDL_Texture *> thumbnails_;
    std::future<void> archive_job_;
    std::atomic<std::size_t> archive_done_{0}, archive_total_{0};
    std::string archive_message_;
    fs::path archive_folder_;
    [[nodiscard]] std::size_t random_track() const;
    [[nodiscard]] unsigned music_plays() const;
    // The museum: its rooms, as cards.
    void museum_page();
    bool museum_open_{};
    // The model viewer (models.hpp): every model and level in the archive.
    void model_viewer();
    void models_tab();
    void levels_tab();
    void show_model(std::size_t index);
    void show_level(std::size_t index);
    void view_canvas(const Model &model, ModelView &view, const std::vector<Model::Vertex> *posed = nullptr);
    void animation_controls();
    void export_model(const Model &model, const std::string &name, unsigned hidden);
    void export_note();
    std::unique_ptr<ModelLibrary> models_;
    bool models_open_{};
    char model_filter_[64]{};
    int model_group_{-1};  // -1: every group
    std::size_t model_index_{~std::size_t{0}};
    std::optional<Model> model_;
    std::string model_error_;
    ModelView model_view_;
    SDL_Texture *model_texture_{};
    int model_texture_size_[2]{};
    std::vector<std::uint8_t> model_pixels_;
    bool model_dirty_{true};
    int model_animation_{-1};  // into model_->animations, -1: standing still
    float model_animation_time_{};
    bool model_animation_playing_{true};
    float model_animation_speed_{1.f};
    std::vector<std::array<float, 16>> model_places_;
    std::vector<Model::Vertex> model_posed_;
    std::pair<int, float> model_posed_for_{-2, 0.f};
    struct LevelLoad {
        std::optional<Model> model;
        std::string error;
    };
    bool levels_tab_{}, open_levels_tab_{};
    std::size_t level_index_{~std::size_t{0}};
    std::string level_error_;
    std::optional<Model> level_;
    std::future<LevelLoad> level_loading_;
    ModelView level_view_{0.6f, 0.75f, 1.25f, {0.f, 0.f}, true, true, false, 0u, true, 1.f, 2.f};
    std::string export_message_;
    fs::path export_file_;
    std::string shot_model_;  // SPOOKYCERBERUS_SHOT_MODELS
    // Your collection (collection.hpp): the player's own scans of the box and the manual.
    void collection_page();
    void open_collection_item(int index);
    void drop_collection_textures();
    std::unique_ptr<Collection> collection_;
    bool scans_open_{};
    std::map<std::string, SDL_Texture *> collection_thumbs_;
    SDL_Texture *collection_view_{};
    fs::path collection_view_of_;
    int collection_at_{-1};
    float collection_zoom_{1.f};
    ImVec2 collection_pan_{};
    std::future<std::pair<fs::path, std::optional<Image>>> collection_job_;
    // The sound test (sounds.hpp): the music and the sound effects.
    void sound_page();
    void play_sound(std::size_t index);
    void stop_sound();
    std::vector<SoundEntry> sounds_;
    bool sounds_open_{}, sounds_read_{};
    char sound_filter_[64]{};
    int sound_group_{};
    std::size_t sound_index_{~std::size_t{0}};
    bool sound_playing_{}, sound_autoplay_{};
    std::uint64_t sound_frames_{};
    std::future<std::vector<float>> sound_job_;
    // The Text room (texts.hpp): every line in five languages.
    void text_page();
    void game_text(const std::string &text, float width);
    std::vector<TextBook> books_;
    bool texts_open_{}, texts_read_{};
    int text_book_{-1};      // -1: every book
    int text_language_{};
    char text_filter_[64]{};
    std::pair<int, int> text_line_{-1, -1};  // book, line
    // The Unused room: what the US disc carries but never shows.
    void unused_page();
    bool unused_open_{}, unused_read_{}, shot_leftovers_{};
    struct SharedProgram {
        int number{};
        std::string title, id, version, region;
        std::uint32_t size{};
    };
    std::vector<SharedProgram> unused_programs_;
    std::vector<std::pair<int, int>> unused_gaps_;  // empty index entries, as first-last ranges
    std::size_t unused_empty_{};
    std::optional<Image> unused_logo_;
    SDL_Texture *unused_logo_texture_{};
    std::string unused_japanese_;
    std::vector<ProgramText> program_text_;
    bool program_text_read_{};
    int leftover_kind_{};
    char leftover_filter_[128]{};
    std::string leftover_message_;
    void unused_leftovers_tab();
    // The History page (history.hpp): the game's story, in chapters.
    void history_page();
    void history_paragraph(const char *text, float width);
    bool history_open_{};
    int history_goto_{-1};
    int history_goto_frames_{};
    int history_chapter_{};
    [[nodiscard]] fs::path psp_game() const { return where_.game() / "PSP_GAME"; }
    SDL_Texture *texture_of(const Image &image);

    Locations where_;
    Need need_;
    Worker worker_;
    std::future<std::string> dialog_;
    std::string message_;
    bool was_busy_{};
    std::chrono::steady_clock::time_point next_look_{};
    bool play_{};
    bool quit_{};
    float scale_{1.f};
    SDL_Window *window_{};
    SDL_Renderer *renderer_{};
    SDL_Texture *logo_{};  // null when its file is missing
    ImVec2 logo_size_{};

    // Online updates (update.hpp), on a worker of their own.
    enum class UpdateStep { Idle, Checking, Latest, Available, Downloading, Installed, Failed };
    Worker updater_;
    UpdateStep update_step_{UpdateStep::Idle};
    Release release_;          // written by updater_'s job, read once it is done
    fs::path package_;         // likewise
    std::string update_message_;
    bool check_at_start_{};
    bool open_notes_{};

    // The XMB look: decoded once, on a thread; textures made when the window opens.
    // LEGO Harry Potter's disc has PIC1 and ICON0; ICON1.PMF and SND0.AT3 are used when a disc has them.
    std::unique_ptr<Mixer> mixer_;
    std::future<void> media_job_;
    bool media_loaded_{};
    std::optional<Image> background_image_, icon_image_;
    std::optional<Clip> clip_;
    std::vector<float> music_;
    SDL_Texture *background_{};
    SDL_Texture *icon_{};
    SDL_Texture *clip_texture_{};
    std::size_t clip_shown_{~std::size_t{0}};
    std::uint64_t opened_at_{};
    bool music_on_{true};
    int music_volume_{80};  // percent, [Launcher] MusicVolume
    bool open_eboot_help_{};
    // The game's archive (archive.hpp), read by the media job.
    std::unique_ptr<GameArchive> archive_;
    std::unique_ptr<FibArchive> fib_;  // LEGO Harry Potter's archive: the models
    // The music to choose from, and the one picked.
    std::vector<MusicTrack> tracks_;
    std::size_t track_{};
    std::future<std::vector<float>> track_job_;
    // Shuffle: a random track after each, played through (several times when short) and faded out.
    bool shuffle_{};
    // The story's movies behind the main page: silent, a little faster.
    bool movie_background_{true};
    std::unique_ptr<Movie> background_movie_;
    SDL_Texture *background_movie_texture_{};
    std::vector<std::uint8_t> background_movie_pixels_;
    int background_movie_at_{-1};
    std::uint64_t background_movie_started_{};
    // The movie player.
    std::vector<MovieFolder> movies_;
    bool open_movies_{};
    std::unique_ptr<Movie> movie_;
    std::string movie_title_;
    SDL_Texture *movie_texture_{};
    std::vector<std::uint8_t> movie_pixels_;
    std::uint64_t movie_mouse_at_{};
};

bool Window::open() {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) return false;
    SDL_Rect screen{0, 0, 1280, 800};
    SDL_GetDisplayUsableBounds(0, &screen);
    scale_ = std::max(1.f, std::min(static_cast<float>(screen.h) / 900.f, 2.5f));
    if (const char *shot_scale = std::getenv("SPOOKYCERBERUS_SHOT_SCALE")) scale_ = std::clamp(std::strtof(shot_scale, nullptr), 1.f, 3.f);  // tests
    window_ = SDL_CreateWindow("Spooky Cerberus", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               static_cast<int>(900 * scale_), static_cast<int>(560 * scale_), SDL_WINDOW_RESIZABLE);
    if (window_ != nullptr) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_PRESENTVSYNC);
    if (renderer_ == nullptr && window_ != nullptr) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    if (renderer_ == nullptr) return false;
    if (SDL_Surface *icon = SDL_LoadBMP((where_.share / "icon.bmp").string().c_str())) {
        SDL_SetWindowIcon(window_, icon);
        SDL_FreeSurface(icon);
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "best");
    if (SDL_Surface *logo = SDL_LoadBMP((where_.share / "logo.bmp").string().c_str())) {
        logo_ = SDL_CreateTextureFromSurface(renderer_, logo);
        logo_size_ = {static_cast<float>(logo->w), static_cast<float>(logo->h)};
        SDL_FreeSurface(logo);
    }
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    // The program's Japanese lines (Unused) need their characters in the font.
    program_text_read_ = true;
    program_text_ = read_program_text(where_.eboot());
    std::u32string japanese;
    for (const ProgramText &line : program_text_)
        for (const char32_t c : utf32(line.text))
            if (c >= 0x2460u) japanese += c;  // Japanese, and the circled c before 2006
    style(scale_, where_.share / "Roboto-Medium.ttf", japanese);
    ImGui_ImplSDL2_InitForSDLRenderer(window_, renderer_);
    ImGui_ImplSDLRenderer2_Init(renderer_);
    opened_at_ = SDL_GetTicks64();
    load_media();
    return true;
}

void Window::close() {
    drop_thumbnails();
    if (texture_view_ != nullptr) SDL_DestroyTexture(texture_view_);
    texture_view_ = nullptr;
    stop_movie();
    stop_background_movie();
    mixer_.reset();
    for (SDL_Texture **texture : {&background_, &icon_, &clip_texture_}) {
        if (*texture != nullptr) SDL_DestroyTexture(*texture);
        *texture = nullptr;
    }
    clip_shown_ = ~std::size_t{0};
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyTexture(logo_);
    logo_ = nullptr;
    SDL_DestroyRenderer(renderer_);
    SDL_DestroyWindow(window_);
    SDL_Quit();
}

void Window::refresh() {
    need_ = what_is_missing(where_);
    if (need_ != Need::Executable) return;
    try {
        if (find_executable(where_)) need_ = what_is_missing(where_);
    } catch (const std::exception &e) {
        message_ = e.what();
    }
}

void Window::accept(const fs::path &file) {
    if (worker_.busy()) return;
    message_.clear();
    if (need_ == Need::Disc) {
        worker_.run([this, file](Progress &progress) { import_disc(where_, file, progress); });
    } else if (need_ == Need::Executable) {
        try {
            import_executable(where_, file);
        } catch (const std::exception &e) {
            message_ = e.what();
        }
        refresh();
    }
}

// The desktop's own file dialog; without one, the file can still be dropped.
void Window::browse(const char *title, const char *pattern) {
    if (dialog_.valid()) return;
    message_.clear();
    dialog_ = std::async(std::launch::async, [title = std::string(title), pattern = std::string(pattern)] {
        return choose_file(title, pattern);
    });
}

void Window::step(const char *title) {
    ImGui::PushFont(step_font);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
}

void Window::eboot_help() {
    if (open_eboot_help_) {
        ImGui::OpenPopup("Getting the decrypted EBOOT");
        open_eboot_help_ = false;
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({view->Pos.x + view->Size.x * 0.5f, view->Pos.y + view->Size.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(720 * scale_, view->Size.x - 40 * scale_), std::min(560 * scale_, view->Size.y - 40 * scale_)});
    if (!ImGui::BeginPopupModal("Getting the decrypted EBOOT", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    const auto item = [&](const char *number, const char *text) {
        ImGui::TextUnformatted(number);
        ImGui::SameLine();
        ImGui::TextWrapped("%s", text);
    };
    ImGui::TextWrapped("The EBOOT is the game's program. On the disc it is encrypted; the PPSSPP emulator can save a "
                       "decrypted copy, which is what SpookyCerberus translates. You only do this once.");
    ImGui::Dummy({0, 4 * scale_});
    item("1.", "Install PPSSPP from ppsspp.org (any recent version) and open it.");
    item("2.", "Open Settings > Tools > Developer tools, and tick \"Dump decrypted EBOOT.BIN on game boot\".");
    item("3.", "Go back to the games list, open the same .iso you gave SpookyCerberus, and wait until the game's first "
               "screen shows (the language choice is enough). Close PPSSPP.");
    item("4.", "Back here, press Look again. SpookyCerberus copies the file and moves on.");
    ImGui::Dummy({0, 4 * scale_});
    ImGui::TextWrapped("PPSSPP saves it as ULUS10500.BIN in its memory stick folder, under PSP/SYSTEM/DUMP. "
                       "SpookyCerberus looks in:");
    for (const fs::path &folder : dump_folders()) {
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", folder.string().c_str());
    }
    ImGui::TextWrapped("If Look again does not find it, your PPSSPP keeps its memory stick somewhere else (a portable "
                       "copy keeps it in the \"memstick\" folder next to PPSSPP; PPSSPP shows the folder in Settings > "
                       "System). Press Choose file and pick ULUS10500.BIN there.");
    ImGui::Dummy({0, 4 * scale_});
    ImGui::TextWrapped("Already decrypted it another way (an EBOOT.ELF from pspdecrypt, PRXdecrypter on a PSP...)? "
                       "Press Choose file and pick it: the name does not matter, only what is inside.");
    ImGui::TextDisabled("It must be the USA version (ULUS-10500). The EBOOT.BIN inside the .iso does not work: it is "
                        "the encrypted one.");
    ImGui::Dummy({0, 6 * scale_});
    if (ImGui::Button("Get PPSSPP")) open_url("https://www.ppsspp.org/download/");
    ImGui::SameLine();
    if (ImGui::Button("Guide on GitHub")) open_url("https://github.com/nikita-crt/SpookyCerberus#getting-the-decrypted-eboot");
    ImGui::SameLine();
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// Some desktops (niri, for one) do not pass dropped files on.
void Window::terminal_help([[maybe_unused]] const char *arguments) {
#ifdef __linux__
    const fs::path program = program_path();
    ImGui::TextDisabled("If dropping or choosing the file does not work (as on niri), run this in a terminal:");
    ImGui::Text("./%s %s", program.filename().c_str(), arguments);
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy command"))
        SDL_SetClipboardText((shell_quoted(program.string()) + " " + arguments).c_str());
#endif
}

void Window::check_for_updates() {
    if (updater_.busy() || !updates_enabled()) return;
    update_message_.clear();
    update_step_ = UpdateStep::Checking;
    updater_.run([this](Progress &progress) { release_ = latest_release(where_, progress); });
}

// What's new in the release, as written on GitHub (light Markdown cleanup).
void Window::whats_new() {
    if (open_notes_) {
        ImGui::OpenPopup("What's new");
        open_notes_ = false;
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize({view->Size.x * 0.8f, view->Size.y * 0.8f});
    ImGui::SetNextWindowPos({view->Pos.x + view->Size.x * 0.5f, view->Pos.y + view->Size.y * 0.5f}, ImGuiCond_Always,
                            {0.5f, 0.5f});
    if (!ImGui::BeginPopupModal("What's new", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) return;
    ImGui::PushFont(step_font);
    ImGui::Text("Spooky Cerberus %s", release_.version.c_str());
    ImGui::PopFont();
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("notes", {0, -footer}, ImGuiChildFlags_Borders);
    std::string notes = release_.notes;
    for (const char *mark : {"**", "`"})
        for (std::size_t at; (at = notes.find(mark)) != std::string::npos;) notes.erase(at, std::strlen(mark));
    std::size_t start = 0u;
    while (start <= notes.size()) {
        std::size_t end = notes.find('\n', start);
        if (end == std::string::npos) end = notes.size();
        std::string line = notes.substr(start, end - start);
        start = end + 1u;
        std::size_t hashes = 0u;
        while (hashes < line.size() && line[hashes] == '#') ++hashes;
        if (hashes > 0u) {
            line.erase(0, line.find_first_not_of(' ', hashes) == std::string::npos ? line.size()
                                                                                   : line.find_first_not_of(' ', hashes));
            ImGui::Dummy({0, 4 * scale_});
            ImGui::PushFont(step_font);
            ImGui::TextWrapped("%s", line.c_str());
            ImGui::PopFont();
        } else {
            ImGui::TextWrapped("%s", line.c_str());
        }
    }
    ImGui::EndChild();
    if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
    if (!release_.page.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Open the release page")) open_url(release_.page);
    }
    ImGui::EndPopup();
}

// The line above the data folder: look for, download and install updates.
void Window::updates() {
    if (!updates_enabled()) return;
    const bool busy = updater_.busy();
    switch (update_step_) {
    case UpdateStep::Checking:
        ImGui::TextDisabled("Looking for updates...");
        break;
    case UpdateStep::Downloading:
        ImGui::ProgressBar(updater_.progress.fraction, {260 * scale_, 0}, "");
        ImGui::SameLine();
        ImGui::TextUnformatted(updater_.progress.text().c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel##update")) updater_.progress.cancel = true;
        break;
    case UpdateStep::Available: {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.85f, 0.4f, 1.f));
        ImGui::Text("Spooky Cerberus %s is available.", release_.version.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton("What's new")) open_notes_ = true;
        ImGui::SameLine();
        if (update_kind() == UpdateKind::Page || release_.package_url.empty()) {
            if (ImGui::SmallButton("Open the release page")) open_url(release_.page);
        } else {
            // The installer replaces the launcher's folder, and a new launcher restarts the build.
            ImGui::BeginDisabled(worker_.busy());
            if (ImGui::SmallButton(update_kind() == UpdateKind::Installer ? "Download and install" : "Update")) {
                update_message_.clear();
                update_step_ = UpdateStep::Downloading;
                updater_.run([this](Progress &progress) {
                    package_ = download_update(release_, progress);
                    install_update(package_);
                });
            }
            ImGui::EndDisabled();
            if (worker_.busy()) ImGui::SetItemTooltip("After the current step ends.");
        }
        break;
    }
    case UpdateStep::Installed:
        ImGui::Text("Updated to Spooky Cerberus %s.", release_.version.c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(worker_.busy());
        if (ImGui::SmallButton("Restart now")) {
            try {
                start_updated(package_);
                quit_ = true;
            } catch (const std::exception &e) {
                update_message_ = e.what();
            }
        }
        ImGui::EndDisabled();
        break;
    default:
        ImGui::BeginDisabled(busy);
        if (ImGui::SmallButton("Check for updates")) check_for_updates();
        ImGui::EndDisabled();
        if (update_step_ == UpdateStep::Latest) {
            ImGui::SameLine();
            ImGui::TextDisabled("You have the latest version.");
        }
        ImGui::SameLine();
        // As small as the buttons beside it.
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {3 * scale_, ImGui::GetStyle().FramePadding.y * 0.f});
        if (ImGui::Checkbox("Check when Spooky Cerberus starts", &check_at_start_))
            set_check_updates_at_start(where_, check_at_start_);
        ImGui::PopStyleVar();
        break;
    }
    if (!update_message_.empty()) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.75f, 0.4f, 1.f));
        ImGui::TextUnformatted(update_message_.c_str());
        ImGui::PopStyleColor();
        if (update_step_ == UpdateStep::Available && !release_.page.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Release page")) open_url(release_.page);
        }
    }
    whats_new();
}


// --- the XMB look (media.hpp) ---

SDL_Texture *Window::texture_of(const Image &image) {
    SDL_Texture *texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, image.width,
                                             image.height);
    if (texture == nullptr) return nullptr;
    SDL_UpdateTexture(texture, nullptr, image.rgba.data(), image.width * 4);
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    return texture;
}

// Starts decoding (once: it is kept while the game runs), and makes the mixer.
void Window::load_media() {
    if (!mixer_) mixer_ = std::make_unique<Mixer>();
    music_on_ = launcher_setting(where_, "Music", "true") != "false";
    music_volume_ = std::clamp(std::atoi(launcher_setting(where_, "MusicVolume", "80").c_str()), 0, 100);
    movie_background_ = launcher_setting(where_, "MovieBackground", "true") != "false";
    if (media_loaded_ || media_job_.valid() || !fs::exists(psp_game())) return;
    media_job_ = std::async(std::launch::async, [this, folder = psp_game(), wanted = launcher_setting(where_, "MusicTrack")] {
        background_image_ = load_png(folder / "PIC1.PNG");
        icon_image_ = load_png(folder / "ICON0.PNG");
        clip_ = decode_clip(folder / "ICON1.PMF");
        try {
            archive_ = std::make_unique<GameArchive>(folder / "USRDIR");
            movies_ = find_movies(*archive_);
            tracks_ = find_music(*archive_);
        } catch (const std::exception &) {
            // Not Rengoku II's archive: LEGO Harry Potter's below.
        }
        try {
            fib_ = std::make_unique<FibArchive>(folder / "USRDIR");
        } catch (const std::exception &e) {
            std::cerr << "[media] " << e.what() << std::endl;
        }
        if (tracks_.empty()) tracks_ = loose_music(folder / "USRDIR" / "music");
        if (movies_.empty()) movies_ = find_cutscenes(folder / "USRDIR" / "cutscenes");
        if (fs::exists(folder / "SND0.AT3")) tracks_.insert(tracks_.begin(), MusicTrack{-1, "PSP menu theme", "", {}});
        track_ = 0u;
        for (std::size_t i = 0u; i < tracks_.size(); ++i)  // the game's title theme, unless another was picked
            if (tracks_[i].code == "hp_title") track_ = i;
        shuffle_ = wanted == "shuffle" && tracks_.size() > 1u;
        if (shuffle_) track_ = random_track();
        for (std::size_t i = 0u; i < tracks_.size(); ++i)
            if (track_setting(tracks_[i]) == wanted) track_ = i;
        if (track_ < tracks_.size()) {
            const MusicTrack &track = tracks_[track_];
            if (!track.file.empty()) {
                music_ = decode_music(track.file);
            } else if (track.number < 0) {
                music_ = decode_music(folder / "SND0.AT3");
            } else if (const ArchiveEntry *entry = archive_->find(track.number)) {
                music_ = decode_music(archive_->read(*entry));
            }
        }
    });
}

// Once a frame: picks up what finished decoding.
void Window::media_frame() {
    if (!media_loaded_ && !media_job_.valid() && fs::exists(psp_game())) load_media();  // the disc just arrived
    if (media_job_.valid() && media_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        media_job_.get();
        media_loaded_ = true;
    }
    if (!media_loaded_) return;
    if (background_ == nullptr && background_image_) background_ = texture_of(*background_image_);
    if (icon_ == nullptr && icon_image_) icon_ = texture_of(*icon_image_);
    if (clip_ && clip_texture_ == nullptr) {
        clip_texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                          clip_->width, clip_->height);
        if (clip_texture_ != nullptr) SDL_SetTextureBlendMode(clip_texture_, SDL_BLENDMODE_BLEND);
    }
    if (clip_texture_ != nullptr) {
        const double seconds = static_cast<double>(SDL_GetTicks64() - opened_at_) / 1000.0;
        const std::size_t frame = static_cast<std::size_t>(seconds * clip_->fps) % clip_->frames.size();
        if (frame != clip_shown_) {
            SDL_UpdateTexture(clip_texture_, nullptr, clip_->frames[frame].data(), clip_->width * 4);
            clip_shown_ = frame;
        }
    }
    if (track_job_.valid() && track_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        music_ = track_job_.get();
        if (mixer_ && !music_.empty()) mixer_->set_music(music_, music_plays());
    }
    if (mixer_ && mixer_->open()) {
        if (!music_.empty() && !mixer_->has_music()) mixer_->set_music(music_, music_plays());
        if (shuffle_ && !track_job_.valid() && mixer_->music_ended()) play_track(random_track());
        mixer_->set_music_volume(music_on_ && movie_ == nullptr && !sounds_open_ && !sound_playing_ ? static_cast<float>(music_volume_) / 100.f : 0.f);
    }
    background_movie_frame();
}

// The story's movies, one after another in a random order, silent and 1.25x as
// fast, behind the main page (PIC1 shows until the first frame).
void Window::background_movie_frame() {
    std::vector<const MovieFile *> list;
    for (const MovieFolder &folder : movies_)
        for (const MovieFile &movie : folder.movies)
            if (movie.background) list.push_back(&movie);
    const bool wanted = movie_background_ && movies_playable() && movie_ == nullptr && !history_open_ && !textures_open_ && !list.empty();
    if (!wanted) {
        stop_background_movie();
        return;
    }
    if (background_movie_ == nullptr || background_movie_->finished()) {
        static std::mt19937 random{std::random_device{}()};
        std::size_t next = random() % list.size();
        if (list.size() > 1u && static_cast<int>(next) == background_movie_at_) next = (next + 1u) % list.size();
        background_movie_at_ = static_cast<int>(next);
        background_movie_.reset();
        std::vector<std::uint8_t> data = movie_data(*list[next]);
        if (!data.empty()) background_movie_ = std::make_unique<Movie>(std::move(data), *mixer_, false, 1.25);
        if (background_movie_ == nullptr || !background_movie_->ok()) {
            background_movie_.reset();
            movie_background_ = false;  // do not try every frame
            return;
        }
        background_movie_started_ = SDL_GetTicks64();
        if (background_movie_texture_ == nullptr)
            background_movie_texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                                          background_movie_->width(), background_movie_->height());
        background_movie_pixels_.clear();
    }
    std::vector<std::uint8_t> pixels;
    if (background_movie_->take_frame(pixels) && background_movie_texture_ != nullptr &&
        pixels.size() == static_cast<std::size_t>(background_movie_->width()) * background_movie_->height() * 4u) {
        SDL_UpdateTexture(background_movie_texture_, nullptr, pixels.data(), background_movie_->width() * 4);
        background_movie_pixels_ = std::move(pixels);
    }
}

void Window::stop_background_movie() {
    background_movie_.reset();
    if (background_movie_texture_ != nullptr) SDL_DestroyTexture(background_movie_texture_);
    background_movie_texture_ = nullptr;
    background_movie_pixels_.clear();
}

void Window::play_track(std::size_t index) {
    track_ = index;
    if (shuffle_) std::cout << "[music] Shuffle: " << tracks_[index].title << std::endl;
    GameArchive *archive = archive_.get();
    track_job_ = std::async(std::launch::async, [track = tracks_[index], folder = psp_game(), archive] {
        if (!track.file.empty()) return decode_music(track.file);
        if (track.number < 0) return decode_music(folder / "SND0.AT3");
        const ArchiveEntry *entry = archive != nullptr ? archive->find(track.number) : nullptr;
        return entry != nullptr ? decode_music(archive->read(*entry)) : std::vector<float>{};
    });
}

// Any but the one playing.
std::size_t Window::random_track() const {
    static std::mt19937 random{std::random_device{}()};
    if (tracks_.size() < 2u) return 0u;
    const std::size_t pick = std::uniform_int_distribution<std::size_t>(0u, tracks_.size() - 2u)(random);
    return pick >= track_ ? pick + 1u : pick;
}

// Shuffled, a track plays for two minutes or so (short ones loop), and ends where a loop does.
unsigned Window::music_plays() const {
    if (!shuffle_) return 0u;
    const double seconds = static_cast<double>(music_.size() / 2u) / kMixRate;
    return seconds <= 0.0 ? 1u : std::max(1u, static_cast<unsigned>(std::ceil(120.0 / seconds)));
}

void Window::background() {
    if (background_ == nullptr || !background_image_) return;
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImDrawList *draw = ImGui::GetBackgroundDrawList();
    const float image_aspect = static_cast<float>(background_image_->width) / static_cast<float>(background_image_->height);
    float width = view->Size.x, height = width / image_aspect;
    if (height < view->Size.y) {
        height = view->Size.y;
        width = height * image_aspect;
    }
    const ImVec2 corner{view->Pos.x + (view->Size.x - width) * 0.5f, view->Pos.y + (view->Size.y - height) * 0.5f};
    const float fade = std::min(1.f, static_cast<float>(SDL_GetTicks64() - opened_at_) / 1200.f);
    draw->AddRectFilled(view->Pos, {view->Pos.x + view->Size.x, view->Pos.y + view->Size.y}, IM_COL32(18, 15, 26, 255));
    draw->AddImage(reinterpret_cast<ImTextureID>(background_), corner, {corner.x + width, corner.y + height}, {0, 0},
                   {1, 1}, IM_COL32(255, 255, 255, static_cast<int>(255 * fade)));
    if (background_movie_ != nullptr && background_movie_texture_ != nullptr && !background_movie_pixels_.empty()) {
        // The movie fills the window too, fading in over PIC1.
        const float aspect = static_cast<float>(background_movie_->width()) / static_cast<float>(background_movie_->height());
        float movie_width = view->Size.x, movie_height = movie_width / aspect;
        if (movie_height < view->Size.y) {
            movie_height = view->Size.y;
            movie_width = movie_height * aspect;
        }
        const ImVec2 at{view->Pos.x + (view->Size.x - movie_width) * 0.5f, view->Pos.y + (view->Size.y - movie_height) * 0.5f};
        const float shown = std::min(1.f, static_cast<float>(SDL_GetTicks64() - background_movie_started_) / 800.f);
        draw->AddImage(reinterpret_cast<ImTextureID>(background_movie_texture_), at, {at.x + movie_width, at.y + movie_height},
                       {0, 0}, {1, 1}, IM_COL32(255, 255, 255, static_cast<int>(255 * shown * fade)));
    }
    const ImU32 dark = IM_COL32(12, 10, 18, 230), clear = IM_COL32(12, 10, 18, 70);
    draw->AddRectFilledMultiColor(view->Pos, {view->Pos.x + view->Size.x * 0.68f, view->Pos.y + view->Size.y}, dark,
                                  clear, clear, dark);
    draw->AddRectFilled({view->Pos.x + view->Size.x * 0.68f, view->Pos.y}, {view->Pos.x + view->Size.x, view->Pos.y + view->Size.y},
                        clear);
}

// Bottom right, as small as the update buttons: the movies behind, the music
// on or off, and which.
void Window::music_controls() {
    if (tracks_.empty() && music_.empty()) return;
    const ImGuiStyle &style = ImGui::GetStyle();
    const float box = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x;
    const bool movies = movies_playable() && !movies_.empty();
    const float combo = (shuffle_ ? 230 : 160) * scale_;
    const float width = (movies ? box + ImGui::CalcTextSize("Movies").x + style.ItemSpacing.x : 0.f) + box +
                        ImGui::CalcTextSize("Music").x + style.ItemSpacing.x + 90 * scale_ + (tracks_.size() > 1u ? style.ItemSpacing.x + combo : 0.f);
    ImGui::SameLine(ImGui::GetWindowWidth() - style.WindowPadding.x - width);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {3 * scale_, 0.f});
    if (movies) {
        if (ImGui::Checkbox("Movies##background", &movie_background_))
            set_launcher_setting(where_, "MovieBackground", movie_background_ ? "true" : "false");
        ImGui::SetItemTooltip("The game's movies behind this page, silent.");
        ImGui::SameLine();
    }
    if (ImGui::Checkbox("Music", &music_on_)) set_launcher_setting(where_, "Music", music_on_ ? "true" : "false");
    // How loud the music is (saved when the slider is let go).
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90 * scale_);
    ImGui::SliderInt("##music volume", &music_volume_, 0, 100, "Volume %d%%");
    if (ImGui::IsItemDeactivatedAfterEdit()) set_launcher_setting(where_, "MusicVolume", std::to_string(music_volume_));
    ImGui::SetItemTooltip("How loud the music is. Ctrl+click to type a number.");
    if (tracks_.size() > 1u) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(combo);
        const std::string shown = shuffle_ ? "Shuffle: " + tracks_[track_].title : tracks_[track_].title;
        if (ImGui::BeginCombo("##track", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::Selectable("Shuffle", shuffle_) && !shuffle_ && !track_job_.valid()) {
                shuffle_ = true;
                music_on_ = true;
                set_launcher_setting(where_, "Music", "true");
                set_launcher_setting(where_, "MusicTrack", "shuffle");
                play_track(random_track());
            }
            ImGui::Separator();
            for (std::size_t i = 0u; i < tracks_.size(); ++i)
                if (ImGui::Selectable(tracks_[i].title.c_str(), !shuffle_ && i == track_) && (shuffle_ || i != track_) &&
                    !track_job_.valid()) {
                    shuffle_ = false;
                    music_on_ = true;
                    set_launcher_setting(where_, "Music", "true");
                    set_launcher_setting(where_, "MusicTrack", track_setting(tracks_[i]));
                    play_track(i);
                }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The music of this page: any of the game's tracks, or all of them shuffled.");
    }
    ImGui::PopStyleVar();
}

// The game's icon (its XMB animation when there is one), then the title.
void Window::header() {
    SDL_Texture *icon = clip_texture_ != nullptr ? clip_texture_ : icon_;
    if (icon != nullptr) {
        const float height = 80 * scale_;
        ImGui::Image(reinterpret_cast<ImTextureID>(icon), {height * 144.f / 80.f, height});
        ImGui::SameLine();
        ImGui::BeginGroup();
    }
    ImGui::PushFont(title_font);
    ImGui::TextUnformatted("Spooky Cerberus");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled(SPOOKYCERBERUS_VERSION);
    ImGui::TextDisabled("LEGO Harry Potter: Years 1-4, native on your computer");
    if (icon != nullptr) ImGui::EndGroup();
}

void Window::play_movie(const MovieFile &movie) {
    stop_movie();
    if (!mixer_) mixer_ = std::make_unique<Mixer>();
    std::vector<std::uint8_t> data = movie_data(movie);
    if (data.empty()) {
        message_ = "This movie is not on the disc.";
        return;
    }
    movie_ = std::make_unique<Movie>(std::move(data), *mixer_);
    if (!movie_->ok()) {
        message_ = movie_->error();
        movie_.reset();
        return;
    }
    movie_title_ = movie.title;
    movie_mouse_at_ = SDL_GetTicks64();
    movie_texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, movie_->width(),
                                       movie_->height());
}

// A movie's file: loose on the disc or in Rengoku II's archive.
std::vector<std::uint8_t> Window::movie_data(const MovieFile &movie) const {
    if (!movie.file.empty()) {
        std::ifstream in(movie.file, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
    const ArchiveEntry *entry = archive_ != nullptr ? archive_->find(movie.number) : nullptr;
    return entry != nullptr ? archive_->read(*entry) : std::vector<std::uint8_t>{};
}

// LEGO Harry Potter's cutscenes are decoded here; PSMF movies need FFmpeg.
bool Window::movies_playable() const {
    return media_available() || (!movies_.empty() && !movies_.front().movies.empty() && !movies_.front().movies.front().file.empty());
}

void Window::stop_movie() {
    movie_.reset();
    if (movie_texture_ != nullptr) SDL_DestroyTexture(movie_texture_);
    movie_texture_ = nullptr;
    movie_pixels_.clear();
}

// The movies in the game's archive, by kind: a popup.
void Window::movies_list() {
    if (open_movies_) {
        ImGui::OpenPopup("Movies");
        open_movies_ = false;
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize({view->Size.x * 0.7f, view->Size.y * 0.8f});
    ImGui::SetNextWindowPos({view->Pos.x + view->Size.x * 0.5f, view->Pos.y + view->Size.y * 0.5f}, ImGuiCond_Always,
                            {0.5f, 0.5f});
    if (!ImGui::BeginPopupModal("Movies", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) return;
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("list", {0, -footer}, ImGuiChildFlags_Borders);
    const MovieFile *chosen = nullptr;
    for (const MovieFolder &folder : movies_) {
        ImGui::PushID(folder.title.c_str());
        if (ImGui::CollapsingHeader(folder.title.c_str(), &folder == &movies_.front() ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
            for (const MovieFile &movie : folder.movies) {
                ImGui::PushID(&movie);
                if (ImGui::Selectable(movie.title.c_str())) chosen = &movie;
                ImGui::PopID();
                if (!movie.file.empty()) ImGui::SetItemTooltip("%s", movie.note.c_str());
                else if (movie.note.empty()) ImGui::SetItemTooltip("Archive file %d", movie.number);
                else ImGui::SetItemTooltip("%s\nArchive file %d", movie.note.c_str(), movie.number);
            }
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight))
        ImGui::CloseCurrentPopup();
    if (!movies_playable()) {
        ImGui::SameLine();
        ImGui::TextDisabled("This build cannot play movies (no FFmpeg).");
    }
    if (chosen != nullptr) {
        ImGui::CloseCurrentPopup();
        play_movie(*chosen);
    }
    ImGui::EndPopup();
}

// A movie fills the window; its controls show while the mouse moves.
void Window::movie_player() {
    if (movie_->take_frame(movie_pixels_) && movie_texture_ != nullptr &&
        movie_pixels_.size() >= static_cast<std::size_t>(movie_->width()) * movie_->height() * 4u)
        SDL_UpdateTexture(movie_texture_, nullptr, movie_pixels_.data(), movie_->width() * 4);
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImDrawList *draw = ImGui::GetBackgroundDrawList();
    draw->AddRectFilled(view->Pos, {view->Pos.x + view->Size.x, view->Pos.y + view->Size.y}, IM_COL32(0, 0, 0, 255));
    if (movie_texture_ != nullptr && !movie_pixels_.empty() && movie_->height() > 0) {
        const float aspect = static_cast<float>(movie_->width()) / static_cast<float>(movie_->height());
        float width = view->Size.x, height = width / aspect;
        if (height > view->Size.y) {
            height = view->Size.y;
            width = height * aspect;
        }
        const ImVec2 corner{view->Pos.x + (view->Size.x - width) * 0.5f, view->Pos.y + (view->Size.y - height) * 0.5f};
        draw->AddImage(reinterpret_cast<ImTextureID>(movie_texture_), corner, {corner.x + width, corner.y + height});
    }
    ImGuiIO &io = ImGui::GetIO();
    if (io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f) movie_mouse_at_ = SDL_GetTicks64();
    if (ImGui::IsKeyPressed(ImGuiKey_Space) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown))
        movie_->set_paused(!movie_->paused());
    bool stop = ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight) || movie_->finished();
    if (movie_->paused() || SDL_GetTicks64() - movie_mouse_at_ < 2500u) {
        ImGui::SetNextWindowPos({view->Pos.x + view->Size.x * 0.5f, view->Pos.y + view->Size.y - 20 * scale_},
                                ImGuiCond_Always, {0.5f, 1.f});
        ImGui::SetNextWindowBgAlpha(0.75f);
        ImGui::Begin("movie", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
        ImGui::TextUnformatted(movie_title_.c_str());
        const double at = movie_->position(), total = movie_->duration();
        const auto clock = [](double seconds) {
            const int whole = static_cast<int>(std::max(0.0, seconds));
            char text[16];
            std::snprintf(text, sizeof text, "%d:%02d", whole / 60, whole % 60);
            return std::string(text);
        };
        const std::string label = clock(at) + " / " + clock(total);
        ImGui::ProgressBar(total > 0.0 ? static_cast<float>(std::min(1.0, at / total)) : 0.f, {360 * scale_, 0},
                           label.c_str());
        if (ImGui::Button(movie_->paused() ? "Play" : "Pause")) movie_->set_paused(!movie_->paused());
        ImGui::SameLine();
        if (ImGui::Button("Stop")) stop = true;
        ImGui::SameLine();
        ImGui::TextDisabled("Space: pause   Esc: back");
        ImGui::End();
    }
    if (stop) stop_movie();
}

// ---- The Textures gallery (textures.hpp)

namespace {

const char *kTextureKinds[] = {"Everything", "Menus and screens", "Scenes", "Models", "Other files"};

std::string lower_text(std::string text) {
    for (char &c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// A checkerboard behind transparent pixels.
void checkerboard(ImDrawList *draw, ImVec2 a, ImVec2 b, float cell) {
    draw->AddRectFilled(a, b, IM_COL32(70, 70, 78, 255));
    for (float y = a.y; y < b.y; y += cell)
        for (float x = a.x + (static_cast<int>((y - a.y) / cell) % 2 == 0 ? 0.f : cell); x < b.x; x += cell * 2.f)
            draw->AddRectFilled({x, y}, {std::min(x + cell, b.x), std::min(y + cell, b.y)}, IM_COL32(100, 100, 110, 255));
}

}  // namespace

void Window::show_texture(std::size_t index) {
    texture_index_ = index;
    texture_gallery_ = false;
    texture_ = textures_->decode(textures_->entries()[index]);
    if (texture_view_ != nullptr) SDL_DestroyTexture(texture_view_);
    texture_view_ = texture_ ? texture_of(*texture_) : nullptr;
}

SDL_Texture *Window::thumbnail(std::size_t index) {
    const std::optional<Image> picture = textures_->decode(textures_->entries()[index]);
    SDL_Texture *texture = picture ? texture_of(*picture) : nullptr;
    thumbnails_[index] = texture;
    return texture;
}

void Window::drop_thumbnails() {
    for (auto &[index, texture] : thumbnails_)
        if (texture != nullptr) SDL_DestroyTexture(texture);
    thumbnails_.clear();
}

// "Saving 12 of 400", then where they went, with a button to open the folder.
void Window::archive_note() {
    if (archive_job_.valid()) {
        if (archive_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            archive_job_.get();
            archive_message_ = "Saved " + std::to_string(archive_done_.load()) + " in " + archive_folder_.string();
        } else {
            ImGui::SameLine();
            ImGui::TextDisabled("Saving %zu of %zu...", archive_done_.load(), archive_total_.load());
            return;
        }
    }
    if (archive_message_.empty()) return;
    ImGui::SameLine();
    ImGui::TextDisabled("%s", archive_message_.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Open folder")) open_url(archive_folder_.string());
}

// Every picture in the game: a list on the left, a gallery or the picked one on the right.
void Window::texture_page() {
    if (textures_ == nullptr) {
        if (archive_ != nullptr) textures_ = std::make_unique<TextureLibrary>(*archive_);
        else if (fib_ != nullptr) textures_ = std::make_unique<TextureLibrary>(*fib_);
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::Begin("Textures", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button("Back") || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) {
        textures_open_ = false;
        drop_thumbnails();
    }
    ImGui::SameLine();
    if (step_font != nullptr) ImGui::PushFont(step_font);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Textures");
    if (step_font != nullptr) ImGui::PopFont();
    if (textures_ == nullptr || !textures_->ready()) {
        ImGui::TextDisabled("Looking through the game's files...");
        ImGui::ProgressBar(textures_ != nullptr ? textures_->progress() : 0.f);
        ImGui::End();
        return;
    }
    const std::vector<TextureEntry> &entries = textures_->entries();
    const std::string filter = lower_text(texture_filter_);
    std::vector<std::size_t> shown;
    for (std::size_t i = 0u; i < entries.size(); ++i) {
        const TextureEntry &entry = entries[i];
        if (texture_kind_ != 0 && static_cast<int>(entry.group) != texture_kind_ - 1) continue;
        if (!filter.empty() && lower_text(entry.name).find(filter) == std::string::npos) continue;
        shown.push_back(i);
    }
    const auto at = std::find(shown.begin(), shown.end(), texture_index_);
    std::optional<std::size_t> chosen;

    const float list_width = std::max(260 * scale_, view->Size.x * 0.24f);
    ImGui::BeginChild("list", {list_width, 0}, ImGuiChildFlags_Borders);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "Search (scene, model, file number)", texture_filter_, sizeof(texture_filter_));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##kind", &texture_kind_, kTextureKinds, IM_ARRAYSIZE(kTextureKinds))) texture_gallery_ = true;
    ImGui::TextDisabled("%zu of %zu", shown.size(), entries.size());
    ImGui::BeginChild("names");
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const TextureEntry &entry = entries[shown[i]];
            ImGui::PushID(static_cast<int>(shown[i]));
            if (ImGui::Selectable(entry.name.c_str(), shown[i] == texture_index_ && !texture_gallery_)) chosen = shown[i];
            ImGui::PopID();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%dx%d, %s%s", entry.width, entry.height, entry.format.c_str(),
                                  entry.copies > 1 ? (", found " + std::to_string(entry.copies) + " times").c_str() : "");
        }
    if (!shown.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && at != shown.end() && at + 1 != shown.end()) chosen = *(at + 1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && at != shown.end() && at != shown.begin()) chosen = *(at - 1);
    }
    ImGui::EndChild();
    ImGui::EndChild();
    if (chosen) show_texture(*chosen);

    ImGui::SameLine();
    ImGui::BeginChild("picture", {0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const fs::path folder = where_.data / "exports" / "textures";
    if (ImGui::RadioButton("Gallery", texture_gallery_)) texture_gallery_ = true;
    ImGui::SameLine();
    ImGui::BeginDisabled(texture_index_ >= entries.size());
    if (ImGui::RadioButton("Picture", !texture_gallery_)) texture_gallery_ = false;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(archive_job_.valid());
    if (ImGui::Button(("Save all " + std::to_string(shown.size()) + " as PNG").c_str())) {
        archive_done_ = 0u;
        archive_total_ = shown.size();
        archive_folder_ = folder;
        archive_message_.clear();
        TextureLibrary *library = textures_.get();
        archive_job_ = std::async(std::launch::async, [this, library, shown, folder] {
            for (const std::size_t index : shown) {
                const TextureEntry &entry = library->entries()[index];
                if (const std::optional<Image> picture = library->decode(entry)) {
                    const std::vector<std::uint8_t> png = encode_png(*picture);
                    write_bytes(folder / (file_stem(entry.name) + ".png"), png.data(), png.size());
                }
                ++archive_done_;
            }
        });
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Every picture the list shows, in %s.", folder.string().c_str());
    archive_note();
    if (texture_gallery_) {
        // Thumbnails, a few new ones a frame.
        ImGui::BeginChild("gallery");
        const float cell = 120.f * scale_, pad = ImGui::GetStyle().ItemSpacing.x;
        const int columns = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + pad) / (cell + pad)));
        const int rows = (static_cast<int>(shown.size()) + columns - 1) / columns;
        int made = 0;
        ImGuiListClipper grid;
        grid.Begin(rows, cell + ImGui::GetTextLineHeightWithSpacing() + pad);
        while (grid.Step())
            for (int row = grid.DisplayStart; row < grid.DisplayEnd; ++row)
                for (int column = 0; column < columns; ++column) {
                    const std::size_t place = static_cast<std::size_t>(row * columns + column);
                    if (place >= shown.size()) break;
                    const std::size_t index = shown[place];
                    const TextureEntry &entry = entries[index];
                    if (column > 0) ImGui::SameLine();
                    ImGui::BeginGroup();
                    const ImVec2 corner = ImGui::GetCursorScreenPos();
                    ImGui::PushID(static_cast<int>(index));
                    if (ImGui::InvisibleButton("thumb", {cell, cell})) chosen = index;
                    ImGui::PopID();
                    ImDrawList *draw = ImGui::GetWindowDrawList();
                    const bool known = thumbnails_.contains(index);
                    SDL_Texture *texture = known ? thumbnails_[index] : made < 12 ? (++made, thumbnail(index)) : nullptr;
                    if (texture != nullptr) {
                        const float fit = std::min(cell / entry.width, cell / entry.height);
                        const ImVec2 a{corner.x + (cell - entry.width * fit) / 2.f, corner.y + (cell - entry.height * fit) / 2.f};
                        const ImVec2 b{a.x + entry.width * fit, a.y + entry.height * fit};
                        checkerboard(draw, a, b, 8.f * scale_);
                        draw->AddImage(reinterpret_cast<ImTextureID>(texture), a, b);
                    } else {
                        draw->AddRect(corner, {corner.x + cell, corner.y + cell}, IM_COL32(90, 80, 110, 255));
                    }
                    if (ImGui::IsItemHovered()) {
                        draw->AddRect(corner, {corner.x + cell, corner.y + cell}, IM_COL32(242, 200, 90, 255), 0.f, 0, 2.f);
                        ImGui::SetTooltip("%s  %dx%d, %s", entry.name.c_str(), entry.width, entry.height, entry.format.c_str());
                    }
                    std::string label = entry.name;
                    if (label.size() > 16u) label = label.substr(0u, 15u) + "~";
                    ImGui::TextDisabled("%s", label.c_str());
                    ImGui::EndGroup();
                }
        ImGui::EndChild();
        if (chosen) show_texture(*chosen);
    } else if (texture_ && texture_view_ != nullptr && texture_index_ < entries.size()) {
        const TextureEntry &entry = entries[texture_index_];
        ImGui::TextDisabled("%s   %dx%d, %s, in archive file %d%s", entry.name.c_str(), texture_->width, texture_->height,
                            entry.format.c_str(), entry.number,
                            entry.copies > 1 ? (" (and " + std::to_string(entry.copies - 1) + " more places)").c_str() : "");
        if (ImGui::Button("Save as PNG")) {
            const std::vector<std::uint8_t> png = encode_png(*texture_);
            const fs::path out = folder / (file_stem(entry.name) + ".png");
            if (write_bytes(out, png.data(), png.size())) {
                archive_folder_ = folder;
                archive_message_ = "Saved " + out.string();
            }
        }
        ImGui::SameLine();
        ImGui::Checkbox("Actual size", &texture_actual_size_);
        // The picture, fitted (whole pixels when it is small) or at its size, on a checkerboard.
        const ImVec2 room = ImGui::GetContentRegionAvail();
        float fit = std::min(room.x / texture_->width, room.y / texture_->height);
        if (fit >= 1.f) fit = std::floor(fit);
        if (texture_actual_size_) fit = 1.f;
        const ImVec2 size{texture_->width * fit, texture_->height * fit};
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 a{origin.x + std::max(0.f, (room.x - size.x) / 2.f), origin.y + std::max(0.f, (room.y - size.y) / 2.f)};
        const ImVec2 b{a.x + size.x, a.y + size.y};
        ImDrawList *draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(origin, {origin.x + room.x, origin.y + room.y}, true);
        checkerboard(draw, a, b, 12.f * scale_);
        draw->AddImage(reinterpret_cast<ImTextureID>(texture_view_), a, b);
        draw->PopClipRect();
    } else if (texture_index_ < entries.size()) {
        ImGui::TextDisabled("%s cannot be shown.", entries[texture_index_].name.c_str());
    }
    ImGui::EndChild();
    ImGui::End();
}

// The game's story to read: chapters on the left, the text on the right in a
// column of comfortable width, over the dimmed background.
// ---- The museum and its model viewer (models.hpp)

void Window::museum_page() {
    background();
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::GetBackgroundDrawList()->AddRectFilled(view->Pos, {view->Pos.x + view->Size.x, view->Pos.y + view->Size.y},
                                                  IM_COL32(4, 8, 22, 200));
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::SetNextWindowBgAlpha(0.f);
    ImGui::Begin("Museum", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button("Back") || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) museum_open_ = false;
    ImGui::SameLine();
    if (step_font != nullptr) ImGui::PushFont(step_font);
    ImGui::TextUnformatted("Museum");
    if (step_font != nullptr) ImGui::PopFont();
    ImGui::TextDisabled("Everything in your game, to look at, turn around and keep.");
    struct Room {
        const char *name, *about;
        bool *open;
        bool shown;
    };
    const bool disc = archive_ != nullptr;
    const bool has_fib = fib_ != nullptr;
    const bool has_sounds = disc || !tracks_.empty();
    const bool has_unused = disc || has_fib;
    const Room rooms[] = {
        {"History", "The story of LEGO Harry Potter: Years 1-4: two studios, four years at Hogwarts, and the PSP version the remaster left behind.", &history_open_, true},
        {"Models", "Every 3D model in the game: characters, creatures, props and pickups, to turn around and export for Blender.", &models_open_, has_fib},
        {"Sounds", "A sound test: the game's 19 ATRAC3plus music tracks, to hear and save as .at3.", &sounds_open_, has_sounds},
        {"Text", "The game's credits & localisation text across every language on the disc, to read and save as UTF-8.", &texts_open_, disc || has_fib},
        {"Textures", "Every picture in the game archive (.btga): screens, sprites and model textures, to browse and save as PNG.", &textures_open_, disc || has_fib},
        {"Movies", "Every cutscene in the game, year by year, with its sound.", &open_movies_, !movies_.empty()},
        {"Unused", "Inside the disc's archive and program: FUSE1.00 stats, developer typos, and strings left in EBOOT.", &unused_open_, has_unused},
        {"Your collection", "Your own scans or photos of the box, the manual and the UMD, kept here.", &scans_open_, true},
    };
    const float pad = ImGui::GetStyle().ItemSpacing.x;
    const float width = ImGui::GetContentRegionAvail().x;
    const int columns = width > 900 * scale_ ? 3 : 2;
    const float card_w = (width - pad * static_cast<float>(columns - 1)) / static_cast<float>(columns), card_h = 108 * scale_;
    int column = 0, shown_rooms = 0;
    ImGui::Dummy({0, 6 * scale_});  // room for the studs
    for (const Room &room : rooms) {
        if (!room.shown) continue;
        if (column == 0 && shown_rooms > 0) ImGui::Dummy({0, 4 * scale_});
        if (column > 0) ImGui::SameLine();
        ImGui::PushID(room.name);
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("room", {card_w, card_h})) *room.open = true;
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        ImDrawList *draw = ImGui::GetWindowDrawList();
        // Each room a toy brick, in turn red, blue, yellow and green; lighter under the pointer.
        struct Paint {
            ImU32 brick, hot, title, text;
        };
        static constexpr Paint kPaints[] = {
            {IM_COL32(201, 26, 9, 235), IM_COL32(232, 52, 30, 245), IM_COL32(255, 255, 255, 255), IM_COL32(255, 222, 214, 255)},
            {IM_COL32(0, 85, 191, 235), IM_COL32(20, 110, 225, 245), IM_COL32(255, 255, 255, 255), IM_COL32(214, 230, 255, 255)},
            {IM_COL32(242, 196, 0, 240), IM_COL32(255, 214, 40, 250), IM_COL32(40, 28, 0, 255), IM_COL32(70, 52, 8, 255)},
            {IM_COL32(35, 120, 65, 235), IM_COL32(48, 150, 82, 245), IM_COL32(255, 255, 255, 255), IM_COL32(214, 245, 222, 255)},
        };
        const Paint &paint = kPaints[shown_rooms++ % 4];
        brick(draw, corner, {corner.x + card_w, corner.y + card_h}, hot ? paint.hot : paint.brick, scale_);
        if (hot) draw->AddRect({corner.x - 2.f, corner.y - 2.f}, {corner.x + card_w + 2.f, corner.y + card_h + 2.f}, IM_COL32(255, 255, 255, 200),
                               7.f * scale_, 0, 2.f);
        const float inset = 16 * scale_;
        if (step_font != nullptr) ImGui::PushFont(step_font);
        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {corner.x + inset, corner.y + inset * 0.7f}, paint.title, room.name);
        const float title_h = ImGui::GetFontSize();
        if (step_font != nullptr) ImGui::PopFont();
        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {corner.x + inset, corner.y + inset * 0.7f + title_h + 6 * scale_},
                      paint.text, room.about, nullptr, card_w - inset * 2.f);
        ImGui::PopID();
        column = (column + 1) % columns;
    }
    movies_list();
    ImGui::End();
}

void Window::show_model(std::size_t index) {
    const ModelEntry &entry = models_->entries()[index];
    model_index_ = index;
    model_error_.clear();
    model_ = models_->load(entry, model_error_);
    model_view_ = ModelView{model_view_.yaw, model_view_.pitch, 1.f, {0.f, 0.f}, model_view_.textured,
                            model_view_.lighting, model_view_.wireframe};
    model_dirty_ = true;
    model_animation_ = model_ && !model_->animations.empty() ? 0 : -1;
    model_animation_time_ = 0.f;
    model_animation_playing_ = true;
    model_posed_.clear();
    model_posed_for_ = {-2, 0.f};
}

// The model's animations: which one, play / pause, where in it.
void Window::animation_controls() {
    if (!model_ || model_->bones.empty()) return;
    const std::vector<Animation> &list = model_->animations;
    if (model_animation_ >= static_cast<int>(list.size())) model_animation_ = -1;
    const Animation *animation = model_animation_ >= 0 ? &list[model_animation_] : nullptr;
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Animation");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(170 * scale_);
    const std::string current = animation != nullptr ? (animation->name.empty() ? "motion " + std::to_string(model_animation_) : animation->name)
                                                     : std::string("Standing still");
    bool changed = false;
    if (ImGui::BeginCombo("##animation", current.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("Standing still", animation == nullptr)) model_animation_ = -1, changed = true;
        for (std::size_t i = 0u; i < list.size(); ++i) {
            char label[96];
            std::snprintf(label, sizeof label, "%s  (%.1f s)##%zu", list[i].name.empty() ? "motion" : list[i].name.c_str(), list[i].seconds(), i);
            if (ImGui::Selectable(label, static_cast<int>(i) == model_animation_)) model_animation_ = static_cast<int>(i), changed = true;
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%zu animations, %zu bones.", list.size(), model_->bones.size());
    if (changed) {
        model_animation_time_ = 0.f;
        model_animation_playing_ = true;
        animation = model_animation_ >= 0 ? &list[model_animation_] : nullptr;
    }
    if (animation != nullptr) {
        ImGui::SameLine();
        if (ImGui::Button(model_animation_playing_ ? "Pause" : "Play", {60 * scale_, 0})) model_animation_playing_ ^= true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - 100 * scale_));
        const float length = std::max(animation->seconds(), 1.f / animation->rate);
        if (ImGui::SliderFloat("##time", &model_animation_time_, 0.f, length, "%.2f s")) model_animation_playing_ = false;
        ImGui::SetItemTooltip("Frames %.0f to %.0f, at %.0f a second", animation->first, animation->last, animation->rate);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(80 * scale_);
        ImGui::SliderFloat("##speed", &model_animation_speed_, 0.1f, 2.f, "%.1fx");
        ImGui::SetItemTooltip("Speed");
        if (model_animation_playing_) {
            model_animation_time_ += ImGui::GetIO().DeltaTime * model_animation_speed_;
            if (model_animation_time_ > length) model_animation_time_ = std::fmod(model_animation_time_, length);
        }
    } else if (list.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("(no animations of its own)");
    }
    const float time = std::min(model_animation_time_, animation != nullptr ? animation->seconds() : 0.f);
    if (!model_posed_.empty() && model_posed_for_ == std::pair{model_animation_, time}) return;
    model_posed_for_ = {model_animation_, time};
    const float frame = animation != nullptr ? animation->first + time * animation->rate : 0.f;
    pose_bones(*model_, animation, frame, model_places_);
    pose_model(*model_, model_places_, model_posed_);
    model_dirty_ = true;
}

// The models and levels: a list on the left, the picked one on the right
// (drag to turn it, right-drag to move it, wheel to zoom).
void Window::model_viewer() {
    if (models_ == nullptr && fib_ != nullptr) models_ = std::make_unique<ModelLibrary>(*fib_);
    if (models_ == nullptr) {  // the archive is still being read, or is missing
        if (media_loaded_) models_open_ = false;
        else background();
        return;
    }
    if (!shot_model_.empty() && models_->ready()) {
        for (std::size_t i = 0; i < models_->entries().size(); ++i)
            if (models_->entries()[i].name == shot_model_ && !models_->entries()[i].label.empty()) {
                if (models_->entries()[i].group == ModelGroup::Levels) open_levels_tab_ = true, show_level(i);
                else show_model(i);
                break;
            }
        shot_model_.clear();
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::Begin("Models", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button("Back") || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) models_open_ = false;
    ImGui::SameLine();
    if (ImGui::BeginTabBar("viewer")) {
        if (ImGui::BeginTabItem("Models", nullptr, open_levels_tab_ ? 0 : ImGuiTabItemFlags_None)) {
            if (levels_tab_) model_dirty_ = true;
            levels_tab_ = false;
            models_tab();
            ImGui::EndTabItem();
        }
        // The levels (.blvl) are not read yet: no tab until there is one.
        const bool any_level = std::any_of(models_->entries().begin(), models_->entries().end(),
                                           [](const ModelEntry &entry) { return entry.group == ModelGroup::Levels; });
        if (any_level && ImGui::BeginTabItem("Levels", nullptr, open_levels_tab_ ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None)) {
            if (!levels_tab_) model_dirty_ = true;
            levels_tab_ = true;
            levels_tab();
            ImGui::EndTabItem();
        }
        open_levels_tab_ = false;
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void Window::models_tab() {
    const ImGuiViewport *view = ImGui::GetMainViewport();
    const float list_width = std::max(260 * scale_, view->Size.x * 0.26f);
    ImGui::BeginChild("list", {list_width, 0}, ImGuiChildFlags_Borders);
    if (!models_->ready()) {
        ImGui::TextDisabled("Reading the game's archive...");
        ImGui::ProgressBar(models_->progress());
    } else {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Search", model_filter_, sizeof(model_filter_));
        static const ModelGroup kGroups[] = {ModelGroup::Characters, ModelGroup::Props, ModelGroup::Pickups, ModelGroup::Other};
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##group", model_group_ < 0 ? "Every kind" : group_name(kGroups[model_group_]))) {
            if (ImGui::Selectable("Every kind", model_group_ < 0)) model_group_ = -1;
            for (int g = 0; g < 4; ++g)
                if (ImGui::Selectable(group_name(kGroups[g]), g == model_group_)) model_group_ = g;
            ImGui::EndCombo();
        }
        const std::string filter = lower_text(model_filter_);
        std::vector<std::size_t> shown;
        std::size_t total = 0;
        const auto &entries = models_->entries();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const ModelEntry &entry = entries[i];
            if (entry.group == ModelGroup::Levels || entry.label.empty()) continue;
            ++total;
            if (model_group_ >= 0 && entry.group != kGroups[model_group_]) continue;
            if (!filter.empty() && lower_text(entry.label).find(filter) == std::string::npos &&
                lower_text(entry.name).find(filter) == std::string::npos)
                continue;
            shown.push_back(i);
        }
        ImGui::TextDisabled("%zu of %zu", shown.size(), total);
        ImGui::BeginChild("names");
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(shown.size()));
        std::size_t chosen = ~std::size_t{0};
        ModelGroup previous_group = ModelGroup::Levels;
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const ModelEntry &entry = entries[shown[i]];
                (void)previous_group;
                char label[160];
                std::snprintf(label, sizeof label, "%s##%zu", entry.label.c_str(), shown[i]);
                if (ImGui::Selectable(label, shown[i] == model_index_)) chosen = shown[i];
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("models/%s/%s.bfnmdl\n%s", entry.name.c_str(), entry.name.c_str(), group_name(entry.group));
            }
        if (!shown.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive()) {
            const auto at = std::find(shown.begin(), shown.end(), model_index_);
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && at != shown.end() && at + 1 != shown.end()) chosen = *(at + 1);
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && at != shown.end() && at != shown.begin()) chosen = *(at - 1);
        }
        ImGui::EndChild();
        if (chosen != ~std::size_t{0}) show_model(chosen);
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("view", {0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const std::string name = model_index_ < models_->entries().size() ? models_->entries()[model_index_].name : std::string();
    if (model_) {
        bool changed = ImGui::Checkbox("Textures", &model_view_.textured);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Light", &model_view_.lighting);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Wireframe", &model_view_.wireframe);
        ImGui::SameLine();
        if (ImGui::Button("Reset view")) {
            model_view_ = ModelView{0.6f, 0.3f, 1.f, {0.f, 0.f}, model_view_.textured, model_view_.lighting, model_view_.wireframe};
            changed = true;
        }
        if (ImGui::Button("Export for Blender")) export_model(*model_, name, 0u);
        ImGui::SetItemTooltip("Saves it as a .glb (glTF) with its textures, bones and animations:\nin Blender, File > Import > glTF 2.0.");
        if (changed) model_dirty_ = true;
        ImGui::SameLine();
        export_note();
        if (export_message_.empty()) ImGui::NewLine();
        std::size_t triangles = 0u;
        for (const Model::Batch &batch : model_->batches) triangles += batch.triangles.size() / 3u;
        ImGui::TextDisabled("%s   %zu vertices, %zu triangles, %zu bones%s", name.c_str(), model_->vertices.size(), triangles,
                            model_->bones.size(), model_->skinned ? ", skinned" : "");
        std::string textures;
        for (const std::string &texture : model_->texture_names)
            if (!texture.empty() && textures.find(texture) == std::string::npos) textures += (textures.empty() ? "" : ", ") + texture;
        ImGui::SameLine();
        ImGui::TextDisabled("  Textures: %s", textures.empty() ? "its own" : textures.c_str());
        if (!model_->missing.empty()) {
            std::string missing;
            for (const std::string &texture : model_->missing)
                if (missing.find(texture) == std::string::npos) missing += (missing.empty() ? "" : ", ") + texture;
            ImGui::TextColored({1.f, 0.6f, 0.4f, 1.f}, "Not in the archive: %s%s", missing.c_str(),
                               missing == "dmy.bmp" ? " (a stand-in name)" : "");
        }
        animation_controls();
        view_canvas(*model_, model_view_, model_posed_.empty() ? nullptr : &model_posed_);
    } else if (!model_error_.empty()) {
        ImGui::TextColored({1.f, 0.6f, 0.4f, 1.f}, "%s: %s", name.c_str(), model_error_.c_str());
    } else {
        ImGui::TextDisabled("Choose a model: drag to turn it, right-drag to move it, wheel to zoom.");
    }
    ImGui::EndChild();
}

void Window::show_level(std::size_t index) {
    level_index_ = index;
    level_error_.clear();
    level_.reset();
    const ModelLibrary *library = models_.get();
    const ModelEntry entry = models_->entries()[index];
    level_loading_ = std::async(std::launch::async, [library, entry] {
        LevelLoad result;
        result.model = library->load_level(entry, result.error);
        return result;
    });
}

void Window::levels_tab() {
    if (level_loading_.valid() && level_loading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        LevelLoad result = level_loading_.get();
        level_ = std::move(result.model);
        level_error_ = result.error;
        const ModelView kept = level_view_;
        level_view_ = ModelView{};
        level_view_.pitch = 0.75f, level_view_.zoom = 1.25f, level_view_.stand = true;
        level_view_.textured = kept.textured, level_view_.lighting = kept.lighting, level_view_.hidden = kept.hidden;
        level_view_.bright = kept.bright;
        model_dirty_ = true;
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    const float list_width = std::max(260 * scale_, view->Size.x * 0.26f);
    ImGui::BeginChild("levels", {list_width, 0}, ImGuiChildFlags_Borders);
    if (!models_->ready()) {
        ImGui::TextDisabled("Reading the game's archive...");
        ImGui::ProgressBar(models_->progress());
    } else {
        const auto &entries = models_->entries();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const ModelEntry &level = entries[i];
            if (level.group != ModelGroup::Levels || level.label.empty()) continue;
            char label[160];
            std::snprintf(label, sizeof label, "%s##%zu", level.label.c_str(), i);
            if (ImGui::Selectable(label, i == level_index_)) show_level(i);
            ImGui::SetItemTooltip("%s", level.name.c_str());
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("level view", {0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const std::string name = level_index_ < models_->entries().size() ? models_->entries()[level_index_].name : std::string();
    if (level_loading_.valid()) {
        ImGui::TextDisabled("Building %s...", name.c_str());
    } else if (level_) {
        bool changed = false;
        bool shadow = (level_view_.hidden & 2u) == 0u;
        if (ImGui::Checkbox("Shadow", &shadow)) level_view_.hidden ^= 2u, changed = true;
        ImGui::SetItemTooltip("The level's shadow: a second model the game lays over it, darkening.");
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Textures", &level_view_.textured);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Light", &level_view_.lighting);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Wireframe", &level_view_.wireframe);
        ImGui::SameLine();
        bool bright = level_view_.bright > 1.f;
        if (ImGui::Checkbox("Bright", &bright)) level_view_.bright = bright ? 2.f : 1.f, changed = true;
        ImGui::SetItemTooltip("The levels' light is baked into their vertices, dim; the PSP usually draws it twice as bright.\nUntick to see it as stored.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150 * scale_);
        changed |= ImGui::SliderFloat("##cut", &level_view_.cut, 0.05f, 1.f, level_view_.cut >= 1.f ? "Cut: off" : "Cut: %.2f");
        ImGui::SetItemTooltip("Cut away the top: leaves out what is above that height, like a roof\nlifted off a model.");
        ImGui::SameLine();
        if (ImGui::Button("Reset view")) {
            const ModelView kept = level_view_;
            level_view_ = ModelView{};
            level_view_.pitch = 0.75f, level_view_.zoom = 1.25f, level_view_.stand = true;
            level_view_.hidden = kept.hidden, level_view_.textured = kept.textured, level_view_.lighting = kept.lighting;
            level_view_.bright = kept.bright;
            changed = true;
        }
        if (ImGui::Button("Export for Blender")) export_model(*level_, name, level_view_.hidden);
        ImGui::SetItemTooltip("Saves the level as shown as a .glb with its textures:\nin Blender, File > Import > glTF 2.0.");
        if (changed) model_dirty_ = true;
        ImGui::SameLine();
        export_note();
        if (export_message_.empty()) ImGui::NewLine();
        std::size_t triangles = 0u;
        for (const Model::Batch &batch : level_->batches) triangles += batch.triangles.size() / 3u;
        ImGui::TextDisabled("%s   %zu vertices, %zu triangles, %zu textures", name.c_str(), level_->vertices.size(), triangles,
                            level_->textures.size());
        view_canvas(*level_, level_view_);
    } else if (!level_error_.empty()) {
        ImGui::TextColored({1.f, 0.6f, 0.4f, 1.f}, "%s: %s", name.c_str(), level_error_.c_str());
    } else {
        ImGui::TextWrapped("Choose a level: the tower's floors, their boss rooms, the arenas and H.E.A.V.E.N. "
                           "Drag to turn it, right-drag to move it, wheel to zoom.");
    }
    ImGui::EndChild();
}

// The picture of `model`, filling what is left of the window.
void Window::view_canvas(const Model &model, ModelView &view, const std::vector<Model::Vertex> *posed) {
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const int width = std::max(16, static_cast<int>(area.x)), height = std::max(16, static_cast<int>(area.y));
    // The overlay's buttons sit on top of the picture: let them take the clicks.
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("canvas", {static_cast<float>(width), static_cast<float>(height)},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImVec2 corner = ImGui::GetItemRectMin();
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImGuiIO &io = ImGui::GetIO();
    // The three moves, in screen pixels (zoom: in steps, + is closer).
    const auto turn = [&](float dx, float dy) {
        view.yaw += dx * 0.01f;
        view.pitch = std::clamp(view.pitch + dy * 0.01f, -1.55f, 1.55f);
        model_dirty_ = true;
    };
    const auto move = [&](float dx, float dy) {
        view.pan[0] -= dx / static_cast<float>(height) * 2.f / view.zoom;
        view.pan[1] += dy / static_cast<float>(height) * 2.f / view.zoom;
        model_dirty_ = true;
    };
    const auto zoom = [&](float steps) {
        view.zoom = std::clamp(view.zoom * std::pow(1.15f, steps), 0.1f, 40.f);
        model_dirty_ = true;
    };
    // Dragging. With a mouse: left turns, right moves. On a laptop's trackpad a right
    // drag is awkward, so Shift+drag also moves and Ctrl+drag zooms.
    if (active && (io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f)) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || io.KeyShift) move(io.MouseDelta.x, io.MouseDelta.y);
        else if (io.KeyCtrl) zoom(-io.MouseDelta.y * 0.05f);
        else turn(io.MouseDelta.x, io.MouseDelta.y);
    }
    // Scrolling. A mouse wheel moves in whole clicks, straight up and down: it zooms.
    // A trackpad's two fingers scroll in small steps and sideways too: they turn
    // (Shift: move, Ctrl: zoom), like in Blender or a map.
    if (hovered && (io.MouseWheel != 0.f || io.MouseWheelH != 0.f)) {
        const bool trackpad = io.MouseWheelH != 0.f || std::fabs(io.MouseWheel - std::round(io.MouseWheel)) > 0.01f;
        if (io.KeyCtrl || (!trackpad && !io.KeyShift)) zoom(io.MouseWheel);
        else if (io.KeyShift) move(io.MouseWheelH * 25.f, io.MouseWheel * 25.f);
        else turn(io.MouseWheelH * 25.f, io.MouseWheel * 25.f);
    }
    // The keyboard, while the pointer is over the picture: arrows turn, + and - zoom.
    if (hovered) {
        if (ImGui::IsKeyDown(ImGuiKey_LeftArrow)) turn(-4.f, 0.f);
        if (ImGui::IsKeyDown(ImGuiKey_RightArrow)) turn(4.f, 0.f);
        if (ImGui::IsKeyDown(ImGuiKey_UpArrow)) turn(0.f, -4.f);
        if (ImGui::IsKeyDown(ImGuiKey_DownArrow)) turn(0.f, 4.f);
        if (ImGui::IsKeyDown(ImGuiKey_Equal) || ImGui::IsKeyDown(ImGuiKey_KeypadAdd)) zoom(0.15f);
        if (ImGui::IsKeyDown(ImGuiKey_Minus) || ImGui::IsKeyDown(ImGuiKey_KeypadSubtract)) zoom(-0.15f);
    }
    if (model_texture_ == nullptr || model_texture_size_[0] != width || model_texture_size_[1] != height) {
        if (model_texture_ != nullptr) SDL_DestroyTexture(model_texture_);
        model_texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, width, height);
        model_texture_size_[0] = width, model_texture_size_[1] = height;
        model_dirty_ = true;
    }
    if (model_dirty_ && model_texture_ != nullptr) {
        render_model(model, view, width, height, model_pixels_, posed);
        SDL_UpdateTexture(model_texture_, nullptr, model_pixels_.data(), width * 4);
        model_dirty_ = false;
    }
    if (model_texture_ != nullptr)
        ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(model_texture_), corner,
                                             {corner.x + width, corner.y + height});
    // A row of buttons along the bottom, for a trackpad (or no mouse at all): hold one to keep going.
    const ImVec2 after = ImGui::GetCursorScreenPos();
    const float pad = 6.f * scale_, button = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos({corner.x + pad, corner.y + height - pad - button});
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.1f, 0.1f, 0.12f, 0.55f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {3.f * scale_, 0.f});
    const auto pressed = [&](const char *label, const char *tip) {
        const bool click = ImGui::Button(label, {button, button});
        ImGui::SetItemTooltip("%s", tip);
        ImGui::SameLine();
        return click;
    };
    if (pressed("<##turn left", "Turn left")) turn(-12.f, 0.f);
    if (pressed(">##turn right", "Turn right")) turn(12.f, 0.f);
    if (pressed("^##turn up", "Turn up")) turn(0.f, -12.f);
    if (pressed("v##turn down", "Turn down")) turn(0.f, 12.f);
    if (pressed("+##zoom in", "Closer")) zoom(0.6f);
    if (pressed("-##zoom out", "Further")) zoom(-0.6f);
    ImGui::PopItemFlag();
    ImGui::Button("?##view help", {button, button});
    ImGui::SetItemTooltip("Mouse: drag to turn, right-drag to move, wheel to zoom.\n"
                          "Trackpad: drag or scroll with two fingers to turn,\n"
                          "Shift + drag or scroll to move, Ctrl + drag or scroll to zoom.\n"
                          "Keyboard, with the pointer here: arrows turn, + and - zoom.");
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos(after);
}

void Window::export_model(const Model &model, const std::string &name, unsigned hidden) {
    std::string stem = name.empty() ? std::string("model") : name;
    for (char &c : stem)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') c = '_';
    const fs::path file = where_.data / "exports" / "models" / (stem + ".glb");
    const std::string error = export_glb(model, hidden, file);
    export_file_ = error.empty() ? file : fs::path();
    export_message_ = error.empty() ? "Saved " + file.string() : error;
}

// Where the last export went, with a button to open its folder.
void Window::export_note() {
    if (export_message_.empty()) return;
    ImGui::TextColored(export_file_.empty() ? ImVec4(1.f, 0.6f, 0.4f, 1.f) : ImVec4(0.6f, 0.9f, 0.6f, 1.f), "%s",
                       export_message_.c_str());
    if (!export_file_.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Open folder")) open_url(export_file_.parent_path().string());
    }
}

// ---- The sound test (sounds.hpp)

void Window::play_sound(std::size_t index) {
    stop_sound();
    sound_index_ = index;
    if (!mixer_ || !mixer_->open() || archive_ == nullptr) return;
    const SoundEntry entry = sounds_[index];
    GameArchive *archive = archive_.get();
    sound_job_ = std::async(std::launch::async, [entry, archive]() -> std::vector<float> {
        if (!entry.file.empty()) return decode_music(entry.file);
        if (archive == nullptr) return {};
        const ArchiveEntry *file = archive->find(entry.number);
        if (file == nullptr) return {};
        if (entry.music) return decode_music(archive->read(*file));
        const std::vector<std::uint8_t> bytes = archive->read(*file, entry.offset, entry.size);
        const std::optional<Sound> sound = decode_vag(bytes.data(), bytes.size());
        return sound ? sound_for_mixer(*sound) : std::vector<float>{};
    });
    sound_playing_ = true;
    sound_frames_ = 0u;
}

void Window::stop_sound() {
    if (!sound_playing_) return;
    sound_playing_ = false;
    if (sound_job_.valid()) sound_job_.wait();
    sound_job_ = {};
    if (mixer_) mixer_->movie_clear();
}

// Every sound in the game: a list on the left (search, kind), the picked one on the right.
void Window::sound_page() {
    if (!sounds_read_) {
        if (archive_ != nullptr) {
            sounds_ = find_sounds(*archive_, tracks_);
        } else {
            for (const MusicTrack &track : tracks_) {
                if (track.file.empty()) continue;
                SoundEntry entry;
                entry.name = track.title;
                entry.music = true;
                entry.number = -1;
                entry.rate = 44100u;
                entry.code = track.code;
                entry.file = track.file;
                sounds_.push_back(std::move(entry));
            }
        }
        sounds_read_ = true;
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::Begin("Sounds", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button("Back") || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) {
        sounds_open_ = false;
        stop_sound();
    }
    ImGui::SameLine();
    if (step_font != nullptr) ImGui::PushFont(step_font);
    ImGui::TextUnformatted("Sound test");
    if (step_font != nullptr) ImGui::PopFont();
    if (!sounds_read_) {
        ImGui::TextDisabled("Reading the game's archive...");
        ImGui::End();
        return;
    }
    // Decoded: hand it to the mixer.
    if (sound_job_.valid() && sound_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::vector<float> samples = sound_job_.get();
        if (mixer_ && !samples.empty()) {
            mixer_->movie_clear();
            mixer_->set_movie_paused(false);
            mixer_->movie_push(samples.data(), samples.size() / 2u);
            sound_frames_ = samples.size() / 2u;
        } else {
            sound_playing_ = false;
        }
    }
    static const char *const kGroups[] = {"Everything", "Music", "Sound effects"};
    const std::string filter = lower_text(sound_filter_);
    std::vector<std::size_t> shown;
    for (std::size_t i = 0; i < sounds_.size(); ++i) {
        const SoundEntry &entry = sounds_[i];
        if ((sound_group_ == 1 && !entry.music) || (sound_group_ == 2 && entry.music)) continue;
        if (!filter.empty() && lower_text(entry.name).find(filter) == std::string::npos &&
            lower_text(entry.code).find(filter) == std::string::npos)
            continue;
        shown.push_back(i);
    }
    const auto at = std::find(shown.begin(), shown.end(), sound_index_);
    // When one ends: the next, if asked.
    if (sound_playing_ && !sound_job_.valid() && mixer_ && mixer_->movie_queued() == 0u) {
        sound_playing_ = false;
        if (sound_autoplay_ && at != shown.end() && at + 1 != shown.end()) play_sound(*(at + 1));
    }

    const float list_width = std::max(320 * scale_, view->Size.x * 0.34f);
    ImGui::BeginChild("list", {list_width, 0}, ImGuiChildFlags_Borders);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "Search", sound_filter_, sizeof(sound_filter_));
    ImGui::SetNextItemWidth(-1);
    ImGui::Combo("##group", &sound_group_, kGroups, IM_ARRAYSIZE(kGroups));
    ImGui::TextDisabled("%zu of %zu", shown.size(), sounds_.size());
    ImGui::BeginChild("names");
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    std::size_t chosen = ~std::size_t{0};
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const SoundEntry &entry = sounds_[shown[i]];
            ImGui::PushID(i);
            if (ImGui::Selectable(entry.name.c_str(), shown[i] == sound_index_)) chosen = shown[i];
            if (!entry.music) {
                ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 56 * scale_);
                ImGui::TextDisabled("%5.1f s", entry.seconds);
            }
            ImGui::PopID();
        }
    if (!shown.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && at != shown.end() && at + 1 != shown.end()) chosen = *(at + 1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && at != shown.end() && at != shown.begin()) chosen = *(at - 1);
    }
    ImGui::EndChild();
    ImGui::EndChild();
    if (chosen != ~std::size_t{0}) play_sound(chosen);

    ImGui::SameLine();
    ImGui::BeginChild("sound", {0, 0}, ImGuiChildFlags_Borders);
    if (sound_index_ >= sounds_.size()) {
        ImGui::TextWrapped("Pick a sound to hear it: the game's %zu pieces of music and its %zu sound effects. "
                           "Up and down walk the list.",
                           static_cast<std::size_t>(std::count_if(sounds_.begin(), sounds_.end(), [](const SoundEntry &e) { return e.music; })),
                           static_cast<std::size_t>(std::count_if(sounds_.begin(), sounds_.end(), [](const SoundEntry &e) { return !e.music; })));
    } else {
        const SoundEntry &entry = sounds_[sound_index_];
        if (step_font != nullptr) ImGui::PushFont(step_font);
        ImGui::TextUnformatted(entry.name.c_str());
        if (step_font != nullptr) ImGui::PopFont();
        if (entry.music) {
            if (!entry.file.empty()) {
                ImGui::TextDisabled("Music  ·  ATRAC3plus, stereo  ·  USRDIR/music/%s",
                                    entry.file.filename().string().c_str());
            } else {
                ImGui::TextDisabled("Music  ·  ATRAC3plus, stereo  ·  archive file %d%s%s", entry.number,
                                    entry.code.empty() ? "" : "  ·  the program calls it ", entry.code.c_str());
            }
        } else {
            ImGui::TextDisabled("Sound effect  ·  %.1f seconds, %u Hz, mono (PSP ADPCM)", entry.seconds, entry.rate);
        }
        const float progress = sound_playing_ && sound_frames_ != 0u && mixer_
            ? std::min(1.f, static_cast<float>(mixer_->movie_played()) / static_cast<float>(sound_frames_)) : 0.f;
        ImGui::ProgressBar(progress, {-1, 0}, sound_job_.valid() ? "Decoding..." : "");
        if (ImGui::Button(sound_playing_ ? "Stop" : "Play")) {
            if (sound_playing_) stop_sound();
            else play_sound(sound_index_);
        }
        ImGui::SameLine();
        ImGui::Checkbox("Play the list through", &sound_autoplay_);
        ImGui::SetItemTooltip("When one ends, the next in the list plays.");
        const fs::path folder = where_.data / "exports" / "sounds";
        GameArchive *archive = archive_.get();
        const auto save = [archive, folder](const SoundEntry &e) {
            if (!e.file.empty()) {
                std::error_code ignored;
                fs::create_directories(folder / "music", ignored);
                fs::copy_file(e.file, folder / "music" / (file_stem(e.name) + ".at3"),
                              fs::copy_options::overwrite_existing, ignored);
                return;
            }
            const ArchiveEntry *file = archive != nullptr ? archive->find(e.number) : nullptr;
            if (file == nullptr) return;
            if (e.music) {
                const std::vector<std::uint8_t> bytes = archive->read(*file);
                write_bytes(folder / "music" / (file_stem(e.name) + ".at3"), bytes.data(), bytes.size());
                return;
            }
            const std::vector<std::uint8_t> bytes = archive->read(*file, e.offset, e.size);
            if (const std::optional<Sound> sound = decode_vag(bytes.data(), bytes.size())) {
                const std::vector<std::uint8_t> wave = wave_file(*sound);
                write_bytes(folder / "effects" / (file_stem(e.name) + ".wav"), wave.data(), wave.size());
            }
        };
        if (ImGui::Button(entry.music ? "Save (.at3)" : "Save as WAV")) {
            save(entry);
            archive_folder_ = folder / (entry.music ? "music" : "effects");
            archive_message_ = "Saved in " + archive_folder_.string();
        }
        ImGui::SameLine();
        if (ImGui::Button(("Save all " + std::to_string(shown.size())).c_str()) &&
            !(archive_job_.valid() && archive_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)) {
            std::vector<SoundEntry> list;
            for (const std::size_t i : shown) list.push_back(sounds_[i]);
            archive_done_ = 0u;
            archive_total_ = list.size();
            archive_folder_ = folder;
            archive_message_.clear();
            archive_job_ = std::async(std::launch::async, [this, list, save] {
                for (const SoundEntry &e : list) {
                    save(e);
                    ++archive_done_;
                }
            });
        }
        ImGui::SetItemTooltip("Every sound the list shows, in %s: the music as .at3, the effects as WAV.", folder.string().c_str());
    }
    archive_note();
    ImGui::EndChild();
    ImGui::End();
}

// ---- The Text room (texts.hpp)

// The game's text, wrapped at `width`, with the PSP's buttons drawn as the game shows them.
void Window::game_text(const std::string &text, float width) {
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float line_h = ImGui::GetTextLineHeightWithSpacing(), size = ImGui::GetFontSize();
    const float space = ImGui::CalcTextSize(" ").x;
    const auto button = [](const std::string &t, std::size_t at) {
        return at + 2u < t.size() && static_cast<unsigned char>(t[at]) == 0xEEu && static_cast<unsigned char>(t[at + 1u]) == 0x80u &&
                       static_cast<unsigned char>(t[at + 2u]) >= 0x81u && static_cast<unsigned char>(t[at + 2u]) <= 0x84u
                   ? static_cast<unsigned char>(t[at + 2u]) - 0x80
                   : 0;
    };
    // A word's pieces: runs of text and buttons.
    const auto pieces = [&](const std::string &word, auto &&each) {
        std::size_t from = 0;
        for (std::size_t at = 0; at < word.size();) {
            if (const int which = button(word, at)) {
                if (at > from) each(word.substr(from, at - from), 0);
                each(std::string(), which);
                at += 3u;
                from = at;
            } else {
                ++at;
            }
        }
        if (from < word.size()) each(word.substr(from), 0);
    };
    const ImU32 text_colour = ImGui::GetColorU32(ImGuiCol_Text);
    float x = 0.f, y = 0.f;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '\n') {
            x = 0.f, y += line_h, ++i;
            continue;
        }
        if (text[i] == ' ') {
            x += space, ++i;
            continue;
        }
        std::size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n') ++j;
        const std::string word = text.substr(i, j - i);
        float w = 0.f;
        pieces(word, [&](const std::string &run, int which) { w += which != 0 ? size * 1.1f : ImGui::CalcTextSize(run.c_str()).x; });
        if (x > 0.f && x + w > width) x = 0.f, y += line_h;
        pieces(word, [&](const std::string &run, int which) {
            const ImVec2 at{origin.x + x, origin.y + y};
            if (which == 0) {
                draw->AddText(at, text_colour, run.c_str());
                x += ImGui::CalcTextSize(run.c_str()).x;
                return;
            }
            const float r = size * 0.5f;
            const ImVec2 c{at.x + size * 0.55f, at.y + size * 0.5f};
            draw->AddCircleFilled(c, r, IM_COL32(30, 30, 36, 255));
            const float k = r * 0.5f, thick = std::max(1.5f, size * 0.09f);
            if (which == 1) draw->AddCircle(c, k, IM_COL32(240, 80, 80, 255), 0, thick);
            else if (which == 2) {
                draw->AddLine({c.x - k, c.y - k}, {c.x + k, c.y + k}, IM_COL32(110, 160, 255, 255), thick);
                draw->AddLine({c.x - k, c.y + k}, {c.x + k, c.y - k}, IM_COL32(110, 160, 255, 255), thick);
            } else if (which == 3) {
                draw->AddTriangle({c.x, c.y - k}, {c.x + k, c.y + k * 0.75f}, {c.x - k, c.y + k * 0.75f}, IM_COL32(90, 210, 150, 255), thick);
            } else {
                draw->AddRect({c.x - k * 0.8f, c.y - k * 0.8f}, {c.x + k * 0.8f, c.y + k * 0.8f}, IM_COL32(240, 130, 200, 255), 0.f, 0, thick);
            }
            x += size * 1.1f;
        });
        i = j;
    }
    ImGui::Dummy({width, y + line_h});
}

// Every line of text: a list on the left (book, language, search), the picked one in every language on the right.
void Window::text_page() {
    if (!texts_read_) {
        if (archive_ != nullptr) {
            books_ = read_texts(*archive_);
            texts_read_ = true;
        } else if (fib_ != nullptr) {
            books_ = read_fib_texts(*fib_);
            texts_read_ = true;
        }
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::Begin("Text", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button("Back") || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) texts_open_ = false;
    ImGui::SameLine();
    if (step_font != nullptr) ImGui::PushFont(step_font);
    ImGui::TextUnformatted("Text");
    if (step_font != nullptr) ImGui::PopFont();
    if (!texts_read_) {
        ImGui::TextDisabled("Reading the game's archive...");
        ImGui::End();
        return;
    }
    std::size_t total = 0;
    for (const TextBook &book : books_) total += book.lines.size();
    const float list_width = std::max(320 * scale_, view->Size.x * 0.38f);
    ImGui::BeginChild("list", {list_width, 0}, ImGuiChildFlags_Borders);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##book", text_book_ < 0 ? "Every book" : books_[text_book_].title.c_str())) {
        if (ImGui::Selectable("Every book", text_book_ < 0)) text_book_ = -1;
        for (int b = 0; b < static_cast<int>(books_.size()); ++b) {
            if (ImGui::Selectable(books_[b].title.c_str(), b == text_book_)) text_book_ = b;
            ImGui::SetItemTooltip("%s\n%zu lines, archive file %d", books_[b].about.c_str(), books_[b].lines.size(), books_[b].number);
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(130 * scale_);
    ImGui::Combo("##language", &text_language_, kLanguageNames, kLanguages);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", "Search (any language)", text_filter_, sizeof(text_filter_));
    const std::string filter = lower_text(text_filter_);
    std::vector<std::pair<int, int>> shown;
    for (int b = 0; b < static_cast<int>(books_.size()); ++b) {
        if (text_book_ >= 0 && b != text_book_) continue;
        for (int l = 0; l < static_cast<int>(books_[b].lines.size()); ++l) {
            if (!filter.empty()) {
                bool found = false;
                for (const std::string &t : books_[b].lines[l].text) found |= lower_text(plain_text(t)).find(filter) != std::string::npos;
                if (!found) continue;
            }
            shown.emplace_back(b, l);
        }
    }
    if (text_line_.first == -2 && !shown.empty()) text_line_ = shown.front();  // SPOOKYCERBERUS_SHOT_TEXT
    ImGui::TextDisabled("%zu of %zu lines", shown.size(), total);
    ImGui::BeginChild("lines");
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const TextLine &line = books_[shown[i].first].lines[shown[i].second];
            std::string label = plain_text(line.text[text_language_].empty() ? line.text[0] : line.text[text_language_]);
            std::replace(label.begin(), label.end(), '\n', ' ');
            if (label.size() > 90u) label = label.substr(0, 88u) + "...";
            ImGui::PushID(i);
            if (ImGui::Selectable(label.empty() ? "(empty)" : label.c_str(), shown[i] == text_line_)) text_line_ = shown[i];
            ImGui::PopID();
        }
    if (!shown.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive()) {
        const auto at = std::find(shown.begin(), shown.end(), text_line_);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && at != shown.end() && at + 1 != shown.end()) text_line_ = *(at + 1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && at != shown.end() && at != shown.begin()) text_line_ = *(at - 1);
    }
    ImGui::EndChild();
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("line", {0, 0}, ImGuiChildFlags_Borders);
    const fs::path folder = where_.data / "exports" / "text";
    const auto save_book = [&folder](const TextBook &book) {
        std::string out = book.title + "\n" + book.about + "\n\n";
        for (const TextLine &line : book.lines) {
            out += "[" + std::to_string(line.record) + "]\n";
            for (int l = 0; l < kLanguages; ++l)
                if (!line.text[l].empty()) out += std::string(kLanguageNames[l]) + ": " + plain_text(line.text[l]) + "\n";
            out += "\n";
        }
        write_bytes(folder / (file_stem(book.title) + ".txt"), reinterpret_cast<const std::uint8_t *>(out.data()), out.size());
    };
    if (ImGui::Button(text_book_ < 0 ? "Save every book as text" : "Save this book as text")) {
        for (int b = 0; b < static_cast<int>(books_.size()); ++b)
            if (text_book_ < 0 || b == text_book_) save_book(books_[b]);
        archive_folder_ = folder;
        archive_message_ = "Saved in " + folder.string();
    }
    ImGui::SetItemTooltip("Every line in every language, as UTF-8 text files in %s.", folder.string().c_str());
    archive_note();
    ImGui::Separator();
    if (text_line_.first >= 0 && text_line_.first < static_cast<int>(books_.size()) &&
        text_line_.second < static_cast<int>(books_[text_line_.first].lines.size())) {
        const TextBook &book = books_[text_line_.first];
        const TextLine &line = book.lines[text_line_.second];
        ImGui::TextDisabled("%s  ·  line %d  ·  archive file %d", book.title.c_str(), line.record, book.number);
        const float width = ImGui::GetContentRegionAvail().x;
        for (int l = 0; l < kLanguages; ++l) {
            if (line.text[l].empty()) continue;
            ImGui::Spacing();
            ImGui::TextColored({1.f, 0.55f, 0.45f, 1.f}, "%s", kLanguageNames[l]);
            if (reading_font != nullptr) ImGui::PushFont(reading_font);
            game_text(line.text[l], width);
            if (reading_font != nullptr) ImGui::PopFont();
        }
    } else {
        ImGui::TextWrapped("The game's %zu lines of text, each in English, French, German, Italian and Spanish. "
                           "Pick one to read it in every language; the PSP's buttons are drawn as the game shows them.",
                           total);
    }
    ImGui::EndChild();
    ImGui::End();
}

// ---- The Unused room: what the US disc carries but never shows

namespace {

// A PARAM.SFO's text values (TITLE, DISC_ID...).
std::map<std::string, std::string> sfo_values(const std::uint8_t *d, std::size_t size) {
    std::map<std::string, std::string> out;
    if (size < 20u || std::memcmp(d, "\0PSF", 4) != 0) return out;
    const auto u16 = [&](std::size_t at) { return static_cast<std::uint32_t>(d[at] | (d[at + 1] << 8u)); };
    const auto u32 = [&](std::size_t at) { return u16(at) | (u16(at + 2) << 16u); };
    const std::uint32_t keys = u32(8), values = u32(12), count = u32(16);
    for (std::uint32_t i = 0; i < count && 20u + 16u * i + 16u <= size; ++i) {
        const std::size_t row = 20u + 16u * i;
        const std::size_t key = keys + u16(row), value = values + u32(row + 12);
        if (key >= size || value >= size || u16(row + 2) != 0x0204u) continue;  // text values only
        const std::size_t length = std::min<std::size_t>(u32(row + 4), size - value);
        out[reinterpret_cast<const char *>(d + key)] = std::string(reinterpret_cast<const char *>(d + value), strnlen(reinterpret_cast<const char *>(d + value), length));
    }
    return out;
}

}  // namespace

void Window::unused_page() {
    if (!unused_read_ && archive_ != nullptr) {
        unused_read_ = true;
        int gap_start = -1;
        for (const ArchiveEntry &entry : archive_->entries()) {
            if (entry.size == 0u) {
                ++unused_empty_;
                if (gap_start < 0) gap_start = entry.number;
                continue;
            }
            if (gap_start >= 0) unused_gaps_.emplace_back(gap_start, entry.number - 1), gap_start = -1;
            if (entry.magic == std::array<char, 4>{'\0', 'P', 'B', 'P'}) {
                const std::vector<std::uint8_t> head = archive_->read(entry, 0u, std::min<std::uint32_t>(entry.size, 0x400u));
                if (head.size() < 0x28u) continue;
                const std::uint32_t from = head[8] | (head[9] << 8u) | (head[10] << 16u), to = head[12] | (head[13] << 8u) | (head[14] << 16u);
                if (from >= to || to > head.size()) continue;
                const auto values = sfo_values(head.data() + from, to - from);
                const auto value = [&](const char *key) { const auto it = values.find(key); return it != values.end() ? it->second : std::string(); };
                const std::string id = value("DISC_ID");
                unused_programs_.push_back({entry.number, value("TITLE"), id, value("DISC_VERSION"),
                                            id.rfind("ULUS", 0) == 0 ? "North America" : id.rfind("ULES", 0) == 0 ? "Europe" : "?", entry.size});
            }
        }
        if (gap_start >= 0) unused_gaps_.emplace_back(gap_start, archive_->entries().back().number);
        // The European title logo (tlogo_eu), in a file of its own.
        if (const ArchiveEntry *logo = archive_->find(12)) {
            const std::vector<std::uint8_t> bytes = archive_->read(*logo);
            const std::string_view all(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            if (const std::size_t at = all.find("MIG.00.1PSP"); at != std::string_view::npos)
                unused_logo_ = decode_gim(bytes.data() + at, bytes.size() - at);
        }
        // A line of Japanese left in the English manual's text, in the font's codes.
        if (const ArchiveEntry *manual = archive_->find(28)) {
            const std::vector<std::uint8_t> bytes = archive_->read(*manual);
            if (bytes.size() > 16u) {
                const std::uint32_t at = bytes[8] | (bytes[9] << 8u) | (bytes[10] << 16u);
                if (at + 0x1Au < bytes.size()) {
                    const std::size_t length = bytes[at + 0x18] | (bytes[at + 0x19] << 8u);
                    char code[8];
                    for (std::size_t i = 0; i < length && at + 0x1Au + 2 * i + 1 < bytes.size(); ++i) {
                        const unsigned c = bytes[at + 0x1A + 2 * i] | (bytes[at + 0x1B + 2 * i] << 8u);
                        if (c == 0u) break;
                        std::snprintf(code, sizeof code, "%04X ", c);
                        unused_japanese_ += code;
                    }
                }
            }
        }
    }
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::Begin("Unused", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button("Back") || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) {
        unused_open_ = false;
        if (unused_logo_texture_ != nullptr) SDL_DestroyTexture(unused_logo_texture_);
        unused_logo_texture_ = nullptr;
        ImGui::End();
        return;
    }
    ImGui::SameLine();
    if (step_font != nullptr) ImGui::PushFont(step_font);
    ImGui::TextUnformatted("Unused");
    if (step_font != nullptr) ImGui::PopFont();
    ImGui::TextDisabled("What the North American disc carries but never shows.");
    if (!ImGui::BeginTabBar("unused")) {
        ImGui::End();
        return;
    }
    if (!ImGui::BeginTabItem("Discoveries")) {
        if (ImGui::BeginTabItem("Program's text", nullptr, shot_leftovers_ ? ImGuiTabItemFlags_SetSelected : 0)) {
            unused_leftovers_tab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        ImGui::End();
        return;
    }
    ImGui::BeginChild("rooms");
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushTextWrapPos(width - 8 * scale_);
    const auto heading = [&](const char *title) {
        ImGui::Spacing();
        if (step_font != nullptr) ImGui::PushFont(step_font);
        ImGui::TextColored({1.f, 0.55f, 0.45f, 1.f}, "%s", title);
        if (step_font != nullptr) ImGui::PopFont();
    };

    if (fib_ != nullptr && archive_ == nullptr) {
        heading("Inside legoharrypotterpsp.fib (FUSE1.00)");
        std::size_t compressed = 0u, uncompressed = 0u;
        std::uint64_t total_unpacked = 0u;
        std::uint32_t largest = 0u;
        for (const FibEntry &entry : fib_->entries()) {
            if (entry.compressed) ++compressed;
            else ++uncompressed;
            total_unpacked += entry.size;
            if (entry.size > largest) largest = entry.size;
        }
        ImGui::TextWrapped("LEGO Harry Potter packs its models, levels, textures and localisation into one "
                           "hash-indexed archive (FUSE1.00). File names are not stored inside; the game looks "
                           "them up by inverted CRC-32 of their lowercase path.");
        ImGui::BulletText("%zu indexed entries (%zu LZ-compressed, %zu stored raw)",
                          fib_->entries().size(), compressed, uncompressed);
        ImGui::BulletText("%.1f MB total unpacked data across all entries",
                          static_cast<double>(total_unpacked) / 1048576.0);
        ImGui::BulletText("Largest single file: %.2f MB", static_cast<double>(largest) / 1048576.0);

        if (!tracks_.empty()) {
            heading("Developers' filenames & typos (music)");
            ImGui::TextWrapped("The %zu music files keep the exact names TT Fusion gave them on the disc, "
                               "including spelling quirks like \"privit_drive\", \"diagon_ally\", "
                               "\"gringots\", \"libray_restricted_section\" and \"voldermort\":",
                               tracks_.size());
            std::string list;
            for (std::size_t i = 0; i < tracks_.size(); ++i) {
                if (i != 0u) list += ", ";
                list += tracks_[i].file.empty() ? tracks_[i].title : tracks_[i].file.filename().string();
            }
            ImGui::TextDisabled("%s", list.c_str());
        }

        heading("Cutscenes on the disc");
        std::size_t cutscene_count = 0u;
        for (const MovieFolder &folder : movies_) cutscene_count += folder.movies.size();
        ImGui::TextWrapped("%zu FMV cutscenes organised into %zu folders (by year at Hogwarts). "
                           "Open Movies from the Museum to watch them with sound.",
                           cutscene_count, movies_.size());
        if (ImGui::Button("Open Movies")) unused_open_ = false, open_movies_ = true;
        ImGui::SameLine();
        if (ImGui::Button("Open Sounds")) unused_open_ = false, sounds_open_ = true;

        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        ImGui::EndTabItem();
        if (ImGui::BeginTabItem("Program's text", nullptr, shot_leftovers_ ? ImGuiTabItemFlags_SetSelected : 0))
            ImGui::EndTabItem();
        ImGui::EndTabBar();
        ImGui::End();
        return;
    }

    heading("Europe's pieces, on an American disc");
    ImGui::TextWrapped("Rengoku II lets a friend without the game play along: the PSP sends a small program to theirs "
                       "(Game Sharing). The disc holds two of those programs: the American one and the European "
                       "release's, which an American disc has no reason to send. Both releases were evidently built "
                       "together.");
    for (const SharedProgram &program : unused_programs_)
        ImGui::BulletText("%s %s, version %s (%s): %.1f MB, archive file %d%s", program.title.c_str(), program.id.c_str(),
                          program.version.c_str(), program.region.c_str(), program.size / 1048576.0, program.number,
                          program.region == "Europe" ? "  - Europe's" : "");
    if (unused_logo_) {
        ImGui::TextWrapped("The European release's title logo (tlogo_eu) is here too, next to the American one (tlogo_us):");
        if (unused_logo_texture_ == nullptr) unused_logo_texture_ = texture_of(*unused_logo_);
        if (unused_logo_texture_ != nullptr) {
            const float w = std::min(width * 0.6f, static_cast<float>(unused_logo_->width) * scale_);
            const float h = w * static_cast<float>(unused_logo_->height) / static_cast<float>(unused_logo_->width);
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            checkerboard(ImGui::GetWindowDrawList(), corner, {corner.x + w, corner.y + h}, 8 * scale_);
            ImGui::Image(reinterpret_cast<ImTextureID>(unused_logo_texture_), {w, h});
        }
    }

    heading("Stand-ins");
    ImGui::TextWrapped("Placeholders the developers left: two empty models in the items' package, and the texture "
                       "every robot part names, dmy.bmp, which is not on the disc: the parts' real skins come in a "
                       "picture list after each model, and the game swaps them in.");
    if (ImGui::Button("See dummy_00 in Models")) models_open_ = true, shot_model_ = "dummy_00";
    ImGui::SameLine();
    if (ImGui::Button("See a robot part")) models_open_ = true, shot_model_ = "ch00_00B";

    if (!unused_japanese_.empty()) {
        heading("A line of Japanese");
        ImGui::TextWrapped("The first line of the English manual's text table is still Japanese, written in the codes of "
                           "the Japanese font, which the American game does not load. As stored:");
        ImGui::TextDisabled("%s", unused_japanese_.c_str());
    }

    heading("Empty numbers");
    ImGui::TextWrapped("The archive's index has %zu numbers but only %zu files: %zu numbers are reserved and empty, in "
                       "%zu runs. They show how the developers laid out the files (movies, music, scenes, models) "
                       "and left room for more.",
                       archive_ != nullptr ? archive_->entries().size() : 0u,
                       archive_ != nullptr ? archive_->entries().size() - unused_empty_ : 0u, unused_empty_, unused_gaps_.size());
    std::string runs;
    for (std::size_t i = 0; i < unused_gaps_.size() && i < 40u; ++i)
        runs += (i != 0u ? ", " : "") + std::to_string(unused_gaps_[i].first) +
                (unused_gaps_[i].second != unused_gaps_[i].first ? "-" + std::to_string(unused_gaps_[i].second) : "");
    if (unused_gaps_.size() > 40u) runs += ", ...";
    ImGui::TextDisabled("%s", runs.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    ImGui::EndTabItem();
    // Selected for a screenshot: drawn, and so chosen, from the next frame on.
    if (ImGui::BeginTabItem("Program's text", nullptr, shot_leftovers_ ? ImGuiTabItemFlags_SetSelected : 0)) ImGui::EndTabItem();
    ImGui::EndTabBar();
    ImGui::End();
}

void Window::unused_leftovers_tab() {
    if (!program_text_read_) {
        program_text_read_ = true;
        program_text_ = read_program_text(where_.eboot());
    }
    if (program_text_.empty()) {
        ImGui::TextWrapped("This needs the game's decrypted program (EBOOT), which you give the launcher before building "
                           "the game.");
        return;
    }
    ImGui::SetNextItemWidth(260 * scale_);
    std::string kinds = "Everything";
    kinds += '\0';
    for (const char *kind : kProgramTextKinds) kinds += std::string(kind) + '\0';
    ImGui::Combo("##kind", &leftover_kind_, kinds.c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(240 * scale_);
    ImGui::InputTextWithHint("##find", "Search", leftover_filter_, sizeof(leftover_filter_));
    const std::string filter = lower_text(leftover_filter_);
    std::vector<const ProgramText *> shown;
    for (const ProgramText &line : program_text_) {
        if (leftover_kind_ != 0 && static_cast<int>(line.kind) != leftover_kind_ - 1) continue;
        if (!filter.empty() && lower_text(line.text).find(filter) == std::string::npos) continue;
        shown.push_back(&line);
    }
    ImGui::SameLine();
    if (ImGui::Button("Save as text")) {
        std::string text;
        for (const ProgramText *line : shown) text += line->text + "\n";
        const fs::path file = where_.data / "exports" / "unused" / "program text.txt";
        leftover_message_ = write_bytes(file, reinterpret_cast<const std::uint8_t *>(text.data()), text.size())
            ? "Saved " + file.string() : "Could not write " + file.string();
    }
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextDisabled("%zu line%s of text from the game's program: error messages for its developers, the paths of "
                        "their source files (the American game was built from a folder called \"eu\"), the names of its "
                        "parts and its music, and the messages for the player, the original Japanese ones among them.",
                        shown.size(), shown.size() == 1u ? "" : "s");
    if (!leftover_message_.empty()) ImGui::TextDisabled("%s", leftover_message_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::BeginChild("lines", {0, 0}, ImGuiChildFlags_Borders);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const ProgramText &line = *shown[static_cast<std::size_t>(i)];
            std::string one = line.text;  // a line each, the breaks shown as such
            for (std::size_t at; (at = one.find("\r\n")) != std::string::npos;) one.replace(at, 2, " / ");
            for (std::size_t at; (at = one.find('\n')) != std::string::npos;) one.replace(at, 1, " / ");
            ImGui::TextUnformatted(one.c_str());
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.f);
                ImGui::TextDisabled("%s", kProgramTextKinds[static_cast<int>(line.kind)]);
                ImGui::TextUnformatted(line.text.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
    ImGui::EndChild();
}

// ---- Your collection (collection.hpp)

void Window::drop_collection_textures() {
    for (auto &[file, texture] : collection_thumbs_)
        if (texture != nullptr) SDL_DestroyTexture(texture);
    collection_thumbs_.clear();
    if (collection_view_ != nullptr) SDL_DestroyTexture(collection_view_);
    collection_view_ = nullptr;
    collection_view_of_.clear();
}

void Window::open_collection_item(int index) {
    collection_at_ = index;
    collection_zoom_ = 1.f;
    collection_pan_ = {0.f, 0.f};
    if (collection_view_ != nullptr) SDL_DestroyTexture(collection_view_);
    collection_view_ = nullptr;
    collection_view_of_.clear();
    if (index < 0) return;
    const fs::path file = collection_->items()[static_cast<std::size_t>(index)].file;
    collection_job_ = std::async(std::launch::async, [file] { return std::make_pair(file, load_png(file)); });
}

void Window::collection_page() {
    if (collection_ == nullptr) collection_ = std::make_unique<Collection>(where_.data / "collection");
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::Begin("Collection", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive();
    if (ImGui::Button("Back") || escape) {
        if (collection_at_ >= 0) {
            open_collection_item(-1);
        } else {
            scans_open_ = false;
            drop_collection_textures();
            collection_.reset();  // read again next time: the folder may have changed
            ImGui::End();
            return;
        }
    }
    ImGui::SameLine();
    if (step_font != nullptr) ImGui::PushFont(step_font);
    ImGui::TextUnformatted("Your collection");
    if (step_font != nullptr) ImGui::PopFont();
    ImGui::SameLine();
    if (ImGui::Button("Open folder")) {
        std::error_code error;
        fs::create_directories(collection_->folder(), error);
        open_url(collection_->folder().string());
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        open_collection_item(-1);
        drop_collection_textures();
        collection_ = std::make_unique<Collection>(where_.data / "collection");
    }
    if (!collection_->ready()) {
        ImGui::TextDisabled("Reading your pictures...");
        ImGui::ProgressBar(collection_->progress());
        ImGui::End();
        return;
    }
    std::vector<CollectionItem> &items = collection_->items();
    if (items.empty()) {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(std::min(view->Size.x - 80 * scale_, 720 * scale_));
        ImGui::TextUnformatted("Keep your own copy of the game here: scans or photos of the box, the manual, the UMD and "
                               "anything else that came with it. Put the pictures (PNG, JPEG or BMP) in this folder, in "
                               "subfolders if you like, and press Refresh:");
        ImGui::TextColored({1.f, 0.85f, 0.5f, 1.f}, "%s", collection_->folder().string().c_str());
        ImGui::TextDisabled("They are named by their file names (manual_page_2.jpg shows as \"Manual page 2\") and sorted by "
                            "them, so number the pages. Nothing leaves your computer.");
        ImGui::PopTextWrapPos();
        ImGui::End();
        return;
    }
    if (collection_job_.valid() && collection_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto [file, picture] = collection_job_.get();
        if (picture && collection_at_ >= 0 && items[static_cast<std::size_t>(collection_at_)].file == file) {
            const Image fitted = shrink(*picture, 8192);  // what a renderer takes
            collection_view_ = texture_of(fitted);
            collection_view_of_ = file;
        }
    }
    if (collection_at_ < 0) {
        ImGui::TextDisabled("%zu pictures. Click one to look at it closely.", items.size());
        ImGui::BeginChild("grid");
        const float cell = 180.f * scale_, pad = ImGui::GetStyle().ItemSpacing.x;
        const int columns = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + pad) / (cell + pad)));
        for (std::size_t i = 0u; i < items.size(); ++i) {
            CollectionItem &item = items[i];
            if (i % static_cast<std::size_t>(columns) != 0u) ImGui::SameLine();
            ImGui::BeginGroup();
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::InvisibleButton("item", {cell, cell})) open_collection_item(static_cast<int>(i));
            ImGui::PopID();
            const bool hot = ImGui::IsItemHovered();
            ImDrawList *draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(corner, {corner.x + cell, corner.y + cell}, IM_COL32(40, 22, 36, 255), 6.f * scale_);
            SDL_Texture *&thumb = collection_thumbs_[item.file.string()];
            if (thumb == nullptr && item.thumbnail) thumb = texture_of(*item.thumbnail);
            if (thumb != nullptr && item.thumbnail) {
                const float fit = std::min(cell / item.thumbnail->width, cell / item.thumbnail->height);
                const ImVec2 a{corner.x + (cell - item.thumbnail->width * fit) / 2.f, corner.y + (cell - item.thumbnail->height * fit) / 2.f};
                draw->AddImage(reinterpret_cast<ImTextureID>(thumb), a, {a.x + item.thumbnail->width * fit, a.y + item.thumbnail->height * fit});
            } else {
                draw->AddText({corner.x + 10 * scale_, corner.y + cell / 2.f}, IM_COL32(200, 120, 100, 255), "Cannot be read");
            }
            if (hot) {
                draw->AddRect(corner, {corner.x + cell, corner.y + cell}, IM_COL32(255, 120, 90, 255), 6.f * scale_, 0, 2.f);
                ImGui::SetTooltip("%s\n%d x %d", item.file.filename().string().c_str(), item.width, item.height);
            }
            std::string label = item.title;
            if (label.size() > 24u) label = label.substr(0u, 23u) + "~";
            ImGui::TextDisabled("%s", label.c_str());
            ImGui::EndGroup();
        }
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    // One picture: fitted, the wheel zooms where the mouse is, dragging moves it, arrows go to the next one.
    CollectionItem &item = items[static_cast<std::size_t>(collection_at_)];
    ImGui::Text("%s", item.title.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%d of %zu  ·  %d x %d  ·  wheel: zoom, drag: move, double click: fit, arrows: next",
                        collection_at_ + 1, items.size(), item.width, item.height);
    if (!ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && collection_at_ + 1 < static_cast<int>(items.size())) open_collection_item(collection_at_ + 1);
        else if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && collection_at_ > 0) open_collection_item(collection_at_ - 1);
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos(), room = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("picture", room);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, {origin.x + room.x, origin.y + room.y}, IM_COL32(16, 10, 20, 255));
    SDL_Texture *texture = collection_view_of_ == item.file ? collection_view_ : nullptr;
    if (texture == nullptr) {
        // The thumbnail until the full picture is read.
        texture = collection_thumbs_[item.file.string()];
        if (collection_job_.valid()) draw->AddText({origin.x + 12 * scale_, origin.y + 12 * scale_}, IM_COL32(200, 200, 200, 255), "Loading...");
    }
    if (texture != nullptr && item.width > 0) {
        const float fit = std::min(room.x / item.width, room.y / item.height);
        const float scale = fit * collection_zoom_;
        const ImVec2 centre{origin.x + room.x / 2.f + collection_pan_.x, origin.y + room.y / 2.f + collection_pan_.y};
        if (hovered && ImGui::GetIO().MouseWheel != 0.f) {
            const float zoom = std::clamp(collection_zoom_ * std::pow(1.2f, ImGui::GetIO().MouseWheel), 1.f, 40.f);
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            // Keep the point under the mouse where it is.
            const float k = zoom / collection_zoom_;
            collection_pan_.x = (centre.x - mouse.x) * k + mouse.x - (origin.x + room.x / 2.f);
            collection_pan_.y = (centre.y - mouse.y) * k + mouse.y - (origin.y + room.y / 2.f);
            collection_zoom_ = zoom;
            if (zoom <= 1.f) collection_pan_ = {0.f, 0.f};
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            collection_pan_.x += ImGui::GetIO().MouseDelta.x;
            collection_pan_.y += ImGui::GetIO().MouseDelta.y;
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            collection_zoom_ = 1.f;
            collection_pan_ = {0.f, 0.f};
        }
        const float w = item.width * scale, h = item.height * scale;
        const ImVec2 c{origin.x + room.x / 2.f + collection_pan_.x, origin.y + room.y / 2.f + collection_pan_.y};
        draw->PushClipRect(origin, {origin.x + room.x, origin.y + room.y}, true);
        draw->AddImage(reinterpret_cast<ImTextureID>(texture), {c.x - w / 2.f, c.y - h / 2.f}, {c.x + w / 2.f, c.y + h / 2.f});
        draw->PopClipRect();
    } else if (!collection_job_.valid()) {
        draw->AddText({origin.x + 12 * scale_, origin.y + 12 * scale_}, IM_COL32(220, 140, 120, 255), "This picture cannot be read.");
    }
    ImGui::End();
}

void Window::history_page() {
    background();
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::GetBackgroundDrawList()->AddRectFilled(view->Pos, {view->Pos.x + view->Size.x, view->Pos.y + view->Size.y},
                                                  IM_COL32(12, 10, 18, 205));
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::SetNextWindowBgAlpha(0.f);
    ImGui::Begin("History", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::Button("Back") || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive())) history_open_ = false;
    ImGui::SameLine();
    if (step_font != nullptr) ImGui::PushFont(step_font);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("LEGO Harry Potter: Years 1-4");
    if (step_font != nullptr) ImGui::PopFont();
    const auto &chapters = history_chapters();

    const float list_width = std::clamp(view->Size.x * 0.24f, 200 * scale_, 300 * scale_);
    ImGui::BeginChild("chapters", {list_width, 0}, ImGuiChildFlags_None);
    ImGui::TextDisabled("Chapters");
    for (int i = 0; i < static_cast<int>(chapters.size()); ++i) {
        const bool here = i == history_chapter_;
        if (here) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.85f, 0.35f, 1.f));
        const std::string label = (i + 1 < static_cast<int>(chapters.size()) ? std::to_string(i + 1) + ".  " : std::string("    ")) +
                                  chapters[i].title;
        if (ImGui::Selectable(label.c_str(), here)) history_goto_ = i, history_goto_frames_ = 0;
        if (here) ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.05f, 0.04f, 0.08f, 0.76f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10 * scale_);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 24 * scale_});
    ImGui::BeginChild("text", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    const float avail = ImGui::GetContentRegionAvail().x;
    const float width = std::min(avail - 48 * scale_, 720 * scale_);
    const float left = (avail - width) * 0.5f;
    if (reading_font != nullptr) ImGui::PushFont(reading_font);
    const float top = ImGui::GetScrollY();
    int current = 0;
    for (int i = 0; i < static_cast<int>(chapters.size()); ++i) {
        const HistoryChapter &chapter = chapters[i];
        if (i > 0) ImGui::Dummy({0, 28 * scale_});
        ImGui::SetCursorPosX(left);
        if (ImGui::GetCursorPosY() <= top + ImGui::GetWindowHeight() * 0.3f) current = i;
        if (history_goto_ == i) {
            // Again for a few frames: the scrollbar appearing rewraps the text above.
            ImGui::SetScrollY(std::max(0.f, ImGui::GetCursorPosY() - 24 * scale_));
            if (++history_goto_frames_ >= 4) history_goto_ = -1, history_goto_frames_ = 0;
        }
        // The chapter's number and title, and a line under them.
        if (step_font != nullptr) ImGui::PushFont(step_font);
        if (i + 1 < static_cast<int>(chapters.size())) {
            ImGui::TextColored({0.80f, 0.35f, 0.27f, 1.f}, "%d", i + 1);
            ImGui::SameLine();
        }
        ImGui::TextColored({1.f, 0.88f, 0.45f, 1.f}, "%s", chapter.title);
        if (step_font != nullptr) ImGui::PopFont();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine({at.x + left, at.y}, {at.x + left + width, at.y}, IM_COL32(255, 225, 115, 70),
                                            1.5f * scale_);
        ImGui::Dummy({0, 6 * scale_});
        const bool sources = std::strcmp(chapter.title, "Sources") == 0;
        for (const char *paragraph : chapter.paragraphs) {
            ImGui::SetCursorPosX(left);
            if (sources) {
                // Hanging indent, quieter.
                ImGui::PushTextWrapPos(left + width);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.70f, 0.76f, 0.82f, 1.f));
                ImGui::TextWrapped("%s", paragraph);
                ImGui::PopStyleColor();
                ImGui::PopTextWrapPos();
                continue;
            }
            history_paragraph(paragraph, width);
        }
    }
    ImGui::Dummy({0, ImGui::GetWindowHeight() * 0.5f});
    if (reading_font != nullptr) ImGui::PopFont();
    history_chapter_ = current;
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    ImGui::End();
}

void Window::history_paragraph(const char *text, float width) {
    const float left = ImGui::GetCursorPosX();
    if (text[0] == '@') {
        const HistoryTable *table = history_table(text);
        if (table == nullptr) return;
        const int columns = static_cast<int>(table->header.size());
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {8 * scale_, 6 * scale_});
        if (ImGui::BeginTable(text, columns, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp,
                              {width, 0})) {
            for (int c = 0; c < columns; ++c)
                ImGui::TableSetupColumn(table->header[c], ImGuiTableColumnFlags_WidthStretch, c == 0 ? 0.8f : 1.f);
            ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
            for (int c = 0; c < columns; ++c) {
                ImGui::TableSetColumnIndex(c);
                ImGui::TextColored({1.f, 0.88f, 0.45f, 1.f}, "%s", table->header[c]);
            }
            for (const auto &row : table->rows) {
                ImGui::TableNextRow();
                for (int c = 0; c < columns && c < static_cast<int>(row.size()); ++c) {
                    ImGui::TableSetColumnIndex(c);
                    if (c == 0) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.82f, 0.90f, 1.f));
                    ImGui::TextWrapped("%s", row[c]);
                    if (c == 0) ImGui::PopStyleColor();
                }
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
        return;
    }
    if (text[0] == '#') {
        ImGui::Dummy({0, 4 * scale_});
        ImGui::SetCursorPosX(left);
        ImGui::TextColored({0.55f, 0.82f, 1.f, 1.f}, "%s", text + 2);
        return;
    }
    if (text[0] == '>') {
        // A quotation: indented, in its own colour, with a bar on the left.
        const float indent = 22 * scale_;
        ImGui::SetCursorPosX(left + indent);
        const ImVec2 start = ImGui::GetCursorScreenPos();
        ImGui::PushTextWrapPos(left + width - indent);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.80f, 0.90f, 1.f, 1.f));
        ImGui::TextWrapped("%s", text + 2);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        const float end = ImGui::GetItemRectMax().y;
        ImGui::GetWindowDrawList()->AddRectFilled({start.x - indent * 0.6f, start.y}, {start.x - indent * 0.6f + 3 * scale_, end},
                                                  IM_COL32(255, 225, 115, 160));
        return;
    }
    if (text[0] == '-') {
        ImGui::SetCursorPosX(left + 24 * scale_);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled({at.x - 12 * scale_, at.y + ImGui::GetTextLineHeight() * 0.5f},
                                                    3 * scale_, IM_COL32(255, 225, 115, 255));
        ImGui::PushTextWrapPos(left + width);
        ImGui::TextWrapped("%s", text + 2);
        ImGui::PopTextWrapPos();
        return;
    }
    ImGui::PushTextWrapPos(left + width);
    ImGui::TextWrapped("%s", text);
    ImGui::PopTextWrapPos();
}

void Window::frame() {
    if (!updater_.busy() && (update_step_ == UpdateStep::Checking || update_step_ == UpdateStep::Downloading)) {
        const bool downloading = update_step_ == UpdateStep::Downloading;
        update_message_ = updater_.error;
        if (!update_message_.empty()) {
            update_step_ = downloading ? UpdateStep::Available : UpdateStep::Failed;
            if (update_message_ == "Cancelled.") update_message_.clear();
        } else if (!downloading) {
            update_step_ = is_newer(release_.version) ? UpdateStep::Available : UpdateStep::Latest;
        } else if (update_kind() == UpdateKind::Installer) {
            // The installer replaces this folder: get out of its way.
            try {
                start_updated(package_);
                quit_ = true;
            } catch (const std::exception &e) {
                update_message_ = e.what();
                update_step_ = UpdateStep::Available;
            }
        } else {
            update_step_ = UpdateStep::Installed;
        }
        // SPOOKYCERBERUS_SHOT_NOTES: open "What's new" at once (tests, with SPOOKYCERBERUS_SHOT).
        if (update_step_ == UpdateStep::Available && std::getenv("SPOOKYCERBERUS_SHOT_NOTES") != nullptr) open_notes_ = true;
        // The game's F1 menu tells the player too.
        if (update_step_ == UpdateStep::Available) set_default_environment("OCEANCRAB_UPDATE_AVAILABLE", release_.version.c_str());
    }
    if (was_busy_ && !worker_.busy()) {
        message_ = worker_.error;
        refresh();
        // The disc was the last thing to ask for: carry on.
        if (message_.empty() && need_ == Need::Build) worker_.run([this](Progress &p) { build_game(where_, p); });
    }
    was_busy_ = worker_.busy();
    // Imported from a terminal meanwhile?
    if (const auto now = std::chrono::steady_clock::now();
        !worker_.busy() && (need_ == Need::Disc || need_ == Need::Executable) && now >= next_look_) {
        next_look_ = now + std::chrono::seconds(1);
        if (const Need need = what_is_missing(where_); need != need_) {
            need_ = need;
            message_.clear();
        }
    }
    if (dialog_.valid() && dialog_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::string file = dialog_.get();
        if (file == "?") message_ = "To choose a file here, install zenity or kdialog.";
        else if (!file.empty()) accept(file);
    }

    media_frame();
    if (movie_ != nullptr) {
        movie_player();
        return;
    }
    if (history_open_) {
        history_page();
        return;
    }
    if (textures_open_) {
        texture_page();
        return;
    }
    if (models_open_) {
        model_viewer();
        return;
    }
    if (unused_open_ && !models_open_) {
        unused_page();
        return;
    }
    if (texts_open_) {
        text_page();
        return;
    }
    if (sounds_open_) {
        sound_page();
        return;
    }
    if (scans_open_) {
        collection_page();
        return;
    }
    if (museum_open_) {
        museum_page();
        return;
    }
    background();
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    if (background_ != nullptr) ImGui::SetNextWindowBgAlpha(0.f);
    ImGui::Begin("SpookyCerberus", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    header();
    ImGui::Dummy({0, 14 * scale_});

    // The logo on the right; the text wraps beside it.
    const float margin = 40 * scale_;
    float column = view->Size.x - 2 * margin;
    if (logo_ != nullptr) {
        const float width = std::min(290 * scale_, view->Size.x * 0.36f);
        const float height = width * logo_size_.y / logo_size_.x;
        const ImVec2 corner{view->Pos.x + view->Size.x - margin - width, view->Pos.y + (view->Size.y - height) * 0.5f};
        ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(logo_), corner,
                                             {corner.x + width, corner.y + height});
        column -= width + margin;
    }
    ImGui::PushTextWrapPos(margin + column);

    const ImVec2 button{std::min(220 * scale_, (column - 12 * scale_) * 0.5f), 52 * scale_};
    const bool picking = dialog_.valid();
    if (worker_.busy()) {
        const bool compiling = need_ == Need::Build;
        step(compiling ? "Building your copy of the game" : "Importing your game");
        ImGui::ProgressBar(worker_.progress.fraction, {column, 30 * scale_}, "");
        ImGui::TextUnformatted(worker_.progress.text().c_str());
        if (compiling)
            ImGui::TextDisabled("This happens once, and can take from 5 to 40 minutes. "
                                "You can close this window and continue later.");
        if (ImGui::Button("Cancel")) worker_.progress.cancel = true;
    } else if (need_ == Need::Disc) {
        step("1. Choose your game");
        ImGui::TextWrapped("The disc image (.iso) of your own copy of LEGO Harry Potter: Years 1-4 for PSP, USA "
                           "version (ULUS-10500). You can also drop it on this window.");
        ImGui::BeginDisabled(picking);
        if (ImGui::Button("Choose .iso", button)) browse("Choose your game", "*.iso *.ISO");
        studs();
        ImGui::EndDisabled();
        terminal_help("--disc /path/to/game.iso");
    } else if (need_ == Need::Executable) {
        step("2. Choose the decrypted EBOOT");
        ImGui::TextWrapped("The program on your disc is encrypted; the free PPSSPP emulator saves a decrypted copy "
                           "that SpookyCerberus finds by itself.");
        if (ImGui::SmallButton("How do I get it?")) open_eboot_help_ = true;
        eboot_help();
        ImGui::BeginDisabled(picking);
        if (ImGui::Button("Look again", button)) {
            message_.clear();
            refresh();
            if (need_ == Need::Executable)
                message_ = "Not found yet. Did the game start in PPSSPP with the option ticked? If PPSSPP keeps its "
                           "memory stick elsewhere, use Choose file.";
        }
        ImGui::SameLine();
        if (ImGui::Button("Choose file", button)) browse("Choose the decrypted EBOOT", "*.BIN *.ELF *.bin *.elf");
        studs();
        ImGui::EndDisabled();
        terminal_help("--eboot /path/to/EBOOT.BIN");
    } else if (need_ == Need::Build) {
        step("Ready to build");
        ImGui::TextWrapped("Your game will be translated and compiled for this computer. This happens once, "
                           "and can take from 5 to 40 minutes.");
        ImGui::SetItemDefaultFocus();
        if (ImGui::Button("Build", button)) {
            message_.clear();
            worker_.run([this](Progress &progress) { build_game(where_, progress); });
        }
        studs();
    } else {
        if (ImGui::Button("Play", button)) play_ = true;
        studs();
        ImGui::SetItemDefaultFocus();
        if (!movies_.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Movies", button)) open_movies_ = true;
            ImGui::SetItemTooltip("Every cutscene in the game, year by year.");
        }
        if (ImGui::Button("Museum", {button.x, 0})) museum_open_ = true;
        studs();
        ImGui::SetItemTooltip("The game's story, every model and level, every picture and movie.");
        ImGui::TextDisabled("In the game, F1 opens the settings.");
    }
    movies_list();
    if (need_ != Need::Nothing && ImGui::SmallButton("Visit the museum meanwhile")) museum_open_ = true;
    if (!message_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 0.75f, 0.4f, 1.f));
        ImGui::TextWrapped("%s", message_.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopTextWrapPos();
    const float bottom = ImGui::GetWindowHeight() - 32 * scale_ - ImGui::GetTextLineHeight();
    ImGui::SetCursorPosY(bottom - ImGui::GetFrameHeightWithSpacing());
    updates();
    ImGui::SetCursorPosY(bottom);
    ImGui::TextDisabled("%s", where_.data.string().c_str());
    music_controls();
    ImGui::End();
}

int Window::run() {
    if (!open()) {
        std::cerr << "Cannot open a window: " << SDL_GetError() << "\n";
        return 1;
    }
    refresh();
    check_at_start_ = check_updates_at_start(where_);
    if (check_at_start_) check_for_updates();
    // Tests: SPOOKYCERBERUS_SHOT_EBOOT_HELP opens the EBOOT steps.
    if (std::getenv("SPOOKYCERBERUS_SHOT_EBOOT_HELP") != nullptr) open_eboot_help_ = true;
    // SPOOKYCERBERUS_MOVIE=<archive file>: plays that movie once the archive is read; SPOOKYCERBERUS_SHOT_MOVIES opens the list.
    const char *shot_movie = std::getenv("SPOOKYCERBERUS_MOVIE");
    if (std::getenv("SPOOKYCERBERUS_SHOT_MOVIES") != nullptr) open_movies_ = true;
    // SPOOKYCERBERUS_SHOT_TEXTURES=gallery[:<search>] | <name>: the Textures gallery, or one picture.
    const char *shot_texture = std::getenv("SPOOKYCERBERUS_SHOT_TEXTURES");
    if (shot_texture != nullptr) {
        textures_open_ = true;
        if (const char *colon = std::strchr(shot_texture, ':')) std::snprintf(texture_filter_, sizeof texture_filter_, "%s", colon + 1);
    }
    // SPOOKYCERBERUS_SHOT_MUSEUM: the museum; SPOOKYCERBERUS_SHOT_MODELS=<model name>: that model or level in the viewer.
    if (std::getenv("SPOOKYCERBERUS_SHOT_MUSEUM") != nullptr) museum_open_ = true;
    if (std::getenv("SPOOKYCERBERUS_SHOT_SOUNDS") != nullptr) sounds_open_ = true;
    if (std::getenv("SPOOKYCERBERUS_SHOT_UNUSED") != nullptr) unused_open_ = true;
    if (const char *text = std::getenv("SPOOKYCERBERUS_SHOT_LEFTOVERS")) {
        unused_open_ = shot_leftovers_ = true;
        std::snprintf(leftover_filter_, sizeof leftover_filter_, "%s", text);
        if (std::strlen(text) == 1u && std::isdigit(static_cast<unsigned char>(text[0]))) {
            leftover_kind_ = text[0] - '0';
            leftover_filter_[0] = '\0';
        }
    }
    // SPOOKYCERBERUS_SHOT_TEXT=<search>: the Text room, searching, on the first line found.
    if (const char *search = std::getenv("SPOOKYCERBERUS_SHOT_TEXT")) {
        texts_open_ = true;
        std::snprintf(text_filter_, sizeof text_filter_, "%s", search);
        text_line_ = {-2, 0};
    }
    if (std::getenv("SPOOKYCERBERUS_SHOT_COLLECTION") != nullptr) scans_open_ = true;
    if (const char *model = std::getenv("SPOOKYCERBERUS_SHOT_MODELS")) models_open_ = true, shot_model_ = model;
    // SPOOKYCERBERUS_SHOT_HISTORY=<chapter>: the History page at that chapter (from 1).
    if (const char *chapter = std::getenv("SPOOKYCERBERUS_SHOT_HISTORY")) {
        history_open_ = true;
        history_goto_ = std::max(0, std::atoi(chapter) - 1);
    }
    // SPOOKYCERBERUS_SHOT=<bmp>: draw a few frames (SPOOKYCERBERUS_SHOT_AT, default 30), save the window and leave (tests).
    const char *shot = std::getenv("SPOOKYCERBERUS_SHOT");
    const int shot_at = std::getenv("SPOOKYCERBERUS_SHOT_AT") != nullptr ? std::atoi(std::getenv("SPOOKYCERBERUS_SHOT_AT")) : 30;
    for (int frames = 0; !quit_; ++frames) {
        for (SDL_Event event; SDL_PollEvent(&event) != 0;) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) quit_ = true;
            if (event.type == SDL_DROPFILE) {
                accept(event.drop.file);
                SDL_free(event.drop.file);
            }
        }
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        if (shot_movie != nullptr && media_loaded_) {
            for (const MovieFolder &folder : movies_)
                for (const MovieFile &movie : folder.movies)
                    if ((movie.file.empty() && movie.number == std::atoi(shot_movie)) || movie.note == std::string("cutscenes/") + shot_movie)
                        play_movie(movie);
            shot_movie = nullptr;
        }
        if (shot_texture != nullptr && textures_ != nullptr && textures_->ready()) {
            const std::string wanted(shot_texture, std::strcspn(shot_texture, ":"));
            texture_gallery_ = wanted == "gallery";
            for (std::size_t i = 0u; i < textures_->entries().size(); ++i)
                if (textures_->entries()[i].name == wanted) show_texture(i);
            shot_texture = nullptr;
        }
        frame();
        ImGui::Render();
        SDL_RenderClear(renderer_);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer_);
        if (shot != nullptr && frames == shot_at) {
            int w = 0, h = 0;
            SDL_GetRendererOutputSize(renderer_, &w, &h);
            SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
            SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, surface->pixels, surface->pitch);
            SDL_SaveBMP(surface, shot);
            SDL_FreeSurface(surface);
            quit_ = true;
        }
        SDL_RenderPresent(renderer_);
        SDL_Delay(8);
        if (play_) {
            play_ = false;
            close();
            const bool ok = play(where_);
            if (ok) return 0;
            message_ = "The game stopped unexpectedly. Details: " + (where_.data / "game.log").string();
            if (!open()) return 1;
        }
    }
    close();
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    try {
        const Locations where = find_locations();
        if (argc > 1) return terminal(where, argc, argv);
        return Window(where).run();
    } catch (const std::exception &e) {
        std::cerr << "SpookyCerberus: " << e.what() << "\n";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Spooky Cerberus", e.what(), nullptr);
        return 1;
    }
}
