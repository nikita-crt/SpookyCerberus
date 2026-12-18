// CyborgKitty: the launcher's window, and the same steps from a terminal:
//   CyborgKitty [--disc <iso>] [--eboot <decrypted EBOOT>] [--build] [--play]
// Adapted from Ocean Crab's launcher: the same steps, without its SpongeBob viewers.

#include "archive.hpp"
#include "catalog.hpp"
#include "media.hpp"
#include "history.hpp"
#include "platform.hpp"
#include "setup.hpp"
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
using namespace cyborgkitty;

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
void extract_everything(const Locations &where, const fs::path &out, Progress &progress) {
    GameArchive archive(where.game() / "PSP_GAME" / "USRDIR");
    for (const MovieFolder &folder : find_movies(archive))
        for (const MovieFile &movie : folder.movies)
            if (const ArchiveEntry *entry = archive.find(movie.number)) {
                const std::vector<std::uint8_t> bytes = archive.read(*entry);
                write_bytes(out / "movies" / file_stem(folder.title) / (file_stem(movie.title) + ".pmf"), bytes.data(), bytes.size());
            }
    for (const MusicTrack &track : find_music(archive))
        if (const ArchiveEntry *entry = archive.find(track.number)) {
            const std::vector<std::uint8_t> bytes = archive.read(*entry);
            write_bytes(out / "music" / (file_stem(track.title) + ".at3"), bytes.data(), bytes.size());
        }
    progress.say("Looking for pictures...");
    TextureLibrary textures(archive);
    while (!textures.ready()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::size_t saved = 0u;
    static const char *kFolders[] = {"screens", "scenes", "models", "other"};
    for (const TextureEntry &entry : textures.entries()) {
        const std::optional<Image> picture = textures.decode(entry);
        if (!picture) continue;
        const std::vector<std::uint8_t> png = encode_png(*picture);
        if (write_bytes(out / "textures" / kFolders[static_cast<int>(entry.group)] / (file_stem(entry.name) + ".png"), png.data(), png.size()))
            ++saved;
    }
    progress.say("Saved " + std::to_string(saved) + " of " + std::to_string(textures.entries().size()) +
                 " pictures, the music and the movies in " + out.string());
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
                    std::cout << "Cyborg Kitty " << CYBORGKITTY_VERSION << " is the latest version." << std::endl;
                } else if (option == "--check-update" || update_kind() == UpdateKind::Page) {
                    std::cout << "Cyborg Kitty " << release.version << " is available: " << release.page << std::endl;
                } else {
                    std::filesystem::path package;
                    watch([&] { package = download_update(release, progress); });
                    install_update(package);
                    if (update_kind() == UpdateKind::Installer) start_updated(package);
                    std::cout << "Updated to Cyborg Kitty " << release.version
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
                std::cerr << "CyborgKitty [--disc <iso>] [--eboot <decrypted EBOOT>] [--build] [--play]\n"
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

void style(float scale, const fs::path &font) {
    ImGuiIO &io = ImGui::GetIO();
    if (fs::exists(font)) {
        // Latin-1 and the punctuation the game's text and these pages use (… ™ “ ” – ’ ›).
        static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2010, 0x203A, 0x2122, 0x2122, 0};
        io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(18.f * scale), nullptr, ranges);
        title_font = io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(44.f * scale));
        step_font = io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(24.f * scale));
        reading_font = io.Fonts->AddFontFromFileTTF(font.string().c_str(), std::floor(20.f * scale), nullptr, ranges);
    }
    ImGui::StyleColorsDark();
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowPadding = {40, 32};
    s.FramePadding = {18, 10};
    s.ItemSpacing = {12, 12};
    s.FrameRounding = 8;
    s.ScaleAllSizes(scale);
    // The tower's dusk purple, the A.D.A.M.'s gold, and the kitty's red robot eye.
    const ImVec4 red{0.72f, 0.06f, 0.14f, 1.f};
    s.Colors[ImGuiCol_WindowBg] = {0.07f, 0.06f, 0.10f, 1.f};
    s.Colors[ImGuiCol_PopupBg] = {0.07f, 0.06f, 0.10f, 0.96f};
    s.Colors[ImGuiCol_FrameBg] = {0.17f, 0.14f, 0.22f, 1.f};
    s.Colors[ImGuiCol_PlotHistogram] = red;
    s.Colors[ImGuiCol_Button] = red;
    s.Colors[ImGuiCol_ButtonHovered] = {0.86f, 0.14f, 0.22f, 1.f};
    s.Colors[ImGuiCol_ButtonActive] = {0.55f, 0.04f, 0.10f, 1.f};
    s.Colors[ImGuiCol_Header] = {0.32f, 0.24f, 0.40f, 0.6f};
    s.Colors[ImGuiCol_HeaderHovered] = {0.40f, 0.30f, 0.50f, 0.8f};
    s.Colors[ImGuiCol_HeaderActive] = {0.46f, 0.34f, 0.56f, 1.f};
    s.Colors[ImGuiCol_CheckMark] = {0.95f, 0.78f, 0.35f, 1.f};
    s.Colors[ImGuiCol_TitleBg] = {0.20f, 0.15f, 0.26f, 1.f};
    s.Colors[ImGuiCol_TitleBgActive] = {0.30f, 0.20f, 0.38f, 1.f};
    s.Colors[ImGuiCol_ScrollbarGrab] = {0.36f, 0.30f, 0.44f, 1.f};
    s.Colors[ImGuiCol_NavCursor] = {0.95f, 0.78f, 0.35f, 1.f};
    s.Colors[ImGuiCol_TextDisabled] = {0.66f, 0.62f, 0.72f, 1.f};
}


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
    // Rengoku II's disc has PIC1 and ICON0 only; ICON1.PMF and SND0.AT3 are used when a disc has them.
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
    bool open_eboot_help_{};
    // The game's archive (archive.hpp), read by the media job.
    std::unique_ptr<GameArchive> archive_;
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
    window_ = SDL_CreateWindow("Cyborg Kitty", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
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
    style(scale_, where_.share / "Roboto-Medium.ttf");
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
                       "decrypted copy, which is what CyborgKitty translates. You only do this once.");
    ImGui::Dummy({0, 4 * scale_});
    item("1.", "Install PPSSPP from ppsspp.org (any recent version) and open it.");
    item("2.", "Open Settings > Tools > Developer tools, and tick \"Dump decrypted EBOOT.BIN on game boot\".");
    item("3.", "Go back to the games list, open the same .iso you gave CyborgKitty, and wait until the game's first "
               "screen shows (the Konami logo is enough). Close PPSSPP.");
    item("4.", "Back here, press Look again. CyborgKitty copies the file and moves on.");
    ImGui::Dummy({0, 4 * scale_});
    ImGui::TextWrapped("PPSSPP saves it as ULUS10127.BIN in its memory stick folder, under PSP/SYSTEM/DUMP. "
                       "CyborgKitty looks in:");
    for (const fs::path &folder : dump_folders()) {
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", folder.string().c_str());
    }
    ImGui::TextWrapped("If Look again does not find it, your PPSSPP keeps its memory stick somewhere else (a portable "
                       "copy keeps it in the \"memstick\" folder next to PPSSPP; PPSSPP shows the folder in Settings > "
                       "System). Press Choose file and pick ULUS10127.BIN there.");
    ImGui::Dummy({0, 4 * scale_});
    ImGui::TextWrapped("Already decrypted it another way (an EBOOT.ELF from pspdecrypt, PRXdecrypter on a PSP...)? "
                       "Press Choose file and pick it: the name does not matter, only what is inside.");
    ImGui::TextDisabled("It must be the USA version (ULUS-10127). The EBOOT.BIN inside the .iso does not work: it is "
                        "the encrypted one.");
    ImGui::Dummy({0, 6 * scale_});
    if (ImGui::Button("Get PPSSPP")) open_url("https://www.ppsspp.org/download/");
    ImGui::SameLine();
    if (ImGui::Button("Guide on GitHub")) open_url("https://github.com/santiagoarce-rgb/CyborgKitty#getting-the-decrypted-eboot");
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
    ImGui::Text("Cyborg Kitty %s", release_.version.c_str());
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
        ImGui::Text("Cyborg Kitty %s is available.", release_.version.c_str());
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
        ImGui::Text("Updated to Cyborg Kitty %s.", release_.version.c_str());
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
        if (ImGui::Checkbox("Check when Cyborg Kitty starts", &check_at_start_))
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
        } catch (const std::exception &e) {
            std::cerr << "[media] " << e.what() << std::endl;
        }
        if (fs::exists(folder / "SND0.AT3")) tracks_.insert(tracks_.begin(), MusicTrack{-1, "PSP menu theme"});
        track_ = 0u;
        shuffle_ = wanted == "shuffle" && tracks_.size() > 1u;
        if (shuffle_) track_ = random_track();
        for (std::size_t i = 0u; i < tracks_.size(); ++i)
            if (std::to_string(tracks_[i].number) == wanted) track_ = i;
        if (track_ < tracks_.size()) {
            const MusicTrack &track = tracks_[track_];
            if (track.number < 0) {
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
        mixer_->set_music_volume(music_on_ && movie_ == nullptr ? 0.8f : 0.f);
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
    const bool wanted = movie_background_ && media_available() && movie_ == nullptr && !history_open_ && !textures_open_ && !list.empty() &&
                        archive_ != nullptr;
    if (!wanted) {
        stop_background_movie();
        return;
    }
    if (background_movie_ == nullptr || background_movie_->finished()) {
        static std::mt19937 random{std::random_device{}()};
        std::size_t next = random() % list.size();
        if (list.size() > 1u && list[next]->number == background_movie_at_) next = (next + 1u) % list.size();
        background_movie_at_ = list[next]->number;
        background_movie_.reset();
        const ArchiveEntry *entry = archive_->find(background_movie_at_);
        if (entry != nullptr) background_movie_ = std::make_unique<Movie>(archive_->read(*entry), *mixer_, false, 1.25);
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
    const bool movies = media_available() && !movies_.empty();
    const float combo = (shuffle_ ? 230 : 160) * scale_;
    const float width = (movies ? box + ImGui::CalcTextSize("Movies").x + style.ItemSpacing.x : 0.f) + box +
                        ImGui::CalcTextSize("Music").x + (tracks_.size() > 1u ? style.ItemSpacing.x + combo : 0.f);
    ImGui::SameLine(ImGui::GetWindowWidth() - style.WindowPadding.x - width);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {3 * scale_, 0.f});
    if (movies) {
        if (ImGui::Checkbox("Movies##background", &movie_background_))
            set_launcher_setting(where_, "MovieBackground", movie_background_ ? "true" : "false");
        ImGui::SetItemTooltip("The game's movies behind this page, silent.");
        ImGui::SameLine();
    }
    if (ImGui::Checkbox("Music", &music_on_)) set_launcher_setting(where_, "Music", music_on_ ? "true" : "false");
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
                    set_launcher_setting(where_, "MusicTrack", std::to_string(tracks_[i].number));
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
    ImGui::TextUnformatted("Cyborg Kitty");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled(CYBORGKITTY_VERSION);
    ImGui::TextDisabled("Rengoku II: The Stairway to H.E.A.V.E.N., native on your computer");
    if (icon != nullptr) ImGui::EndGroup();
}

void Window::play_movie(const MovieFile &movie) {
    stop_movie();
    if (!mixer_) mixer_ = std::make_unique<Mixer>();
    const ArchiveEntry *entry = archive_ != nullptr ? archive_->find(movie.number) : nullptr;
    if (entry == nullptr) {
        message_ = "This movie is not in the game's archive.";
        return;
    }
    movie_ = std::make_unique<Movie>(archive_->read(*entry), *mixer_);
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
                ImGui::PushID(movie.number);
                if (ImGui::Selectable(movie.title.c_str())) chosen = &movie;
                ImGui::PopID();
                if (movie.note.empty()) ImGui::SetItemTooltip("Archive file %d", movie.number);
                else ImGui::SetItemTooltip("%s\nArchive file %d", movie.note.c_str(), movie.number);
            }
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight))
        ImGui::CloseCurrentPopup();
    if (!media_available()) {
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
    if (textures_ == nullptr && archive_ != nullptr) textures_ = std::make_unique<TextureLibrary>(*archive_);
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
    ImGui::TextUnformatted("Rengoku II: The Stairway to H.E.A.V.E.N.");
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
        // CYBORGKITTY_SHOT_NOTES: open "What's new" at once (tests, with CYBORGKITTY_SHOT).
        if (update_step_ == UpdateStep::Available && std::getenv("CYBORGKITTY_SHOT_NOTES") != nullptr) open_notes_ = true;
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
    background();
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    if (background_ != nullptr) ImGui::SetNextWindowBgAlpha(0.f);
    ImGui::Begin("CyborgKitty", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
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
        ImGui::TextWrapped("The disc image (.iso) of your own copy of Rengoku II: The Stairway to H.E.A.V.E.N. for "
                           "PSP, USA version (ULUS-10127). You can also drop it on this window. If the DLC folder "
                           "(ULUS10127_DATA0000) is next to the .iso, it comes along.");
        ImGui::BeginDisabled(picking);
        if (ImGui::Button("Choose .iso", button)) browse("Choose your game", "*.iso *.ISO");
        ImGui::EndDisabled();
        terminal_help("--disc /path/to/game.iso");
    } else if (need_ == Need::Executable) {
        step("2. Choose the decrypted EBOOT");
        ImGui::TextWrapped("The program on your disc is encrypted; the free PPSSPP emulator saves a decrypted copy "
                           "that CyborgKitty finds by itself.");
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
    } else {
        if (ImGui::Button("Play", button)) play_ = true;
        ImGui::SetItemDefaultFocus();
        if (!movies_.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Movies", button)) open_movies_ = true;
            ImGui::SetItemTooltip("Every movie in the game: the story, the other languages and the trailers.");
        }
        if (ImGui::Button("History", {button.x, 0})) history_open_ = true;
        ImGui::SetItemTooltip("The story of Rengoku II: how it was made, its debt to Dante's Purgatory, and how it was received.");
        ImGui::SameLine();
        ImGui::BeginDisabled(archive_ == nullptr);
        if (ImGui::Button("Textures", {button.x, 0})) textures_open_ = true;
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Every picture in the game: menus, scenes, models. Save them as PNG.");
        ImGui::TextDisabled("In the game, F1 opens the settings.");
    }
    movies_list();
    if (need_ != Need::Nothing && ImGui::SmallButton("Read the game's story meanwhile")) history_open_ = true;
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
    // Tests: CYBORGKITTY_SHOT_EBOOT_HELP opens the EBOOT steps.
    if (std::getenv("CYBORGKITTY_SHOT_EBOOT_HELP") != nullptr) open_eboot_help_ = true;
    // CYBORGKITTY_MOVIE=<archive file>: plays that movie once the archive is read; CYBORGKITTY_SHOT_MOVIES opens the list.
    const char *shot_movie = std::getenv("CYBORGKITTY_MOVIE");
    if (std::getenv("CYBORGKITTY_SHOT_MOVIES") != nullptr) open_movies_ = true;
    // CYBORGKITTY_SHOT_TEXTURES=gallery[:<search>] | <name>: the Textures gallery, or one picture.
    const char *shot_texture = std::getenv("CYBORGKITTY_SHOT_TEXTURES");
    if (shot_texture != nullptr) {
        textures_open_ = true;
        if (const char *colon = std::strchr(shot_texture, ':')) std::snprintf(texture_filter_, sizeof texture_filter_, "%s", colon + 1);
    }
    // CYBORGKITTY_SHOT_HISTORY=<chapter>: the History page at that chapter (from 1).
    if (const char *chapter = std::getenv("CYBORGKITTY_SHOT_HISTORY")) {
        history_open_ = true;
        history_goto_ = std::max(0, std::atoi(chapter) - 1);
    }
    // CYBORGKITTY_SHOT=<bmp>: draw a few frames (CYBORGKITTY_SHOT_AT, default 30), save the window and leave (tests).
    const char *shot = std::getenv("CYBORGKITTY_SHOT");
    const int shot_at = std::getenv("CYBORGKITTY_SHOT_AT") != nullptr ? std::atoi(std::getenv("CYBORGKITTY_SHOT_AT")) : 30;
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
                    if (movie.number == std::atoi(shot_movie)) play_movie(movie);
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
        std::cerr << "CyborgKitty: " << e.what() << "\n";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Cyborg Kitty", e.what(), nullptr);
        return 1;
    }
}
