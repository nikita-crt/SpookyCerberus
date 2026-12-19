#pragma once
// The museum's model viewer: every GMO model in the archive (gmo.hpp), loose or
// packed (lz.hpp) inside the scenes ("MSCR"), the robots' parts file and the
// others; a software renderer for them and the export to Blender (.glb).

#include "archive.hpp"
#include "gmo.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace spookycerberus {

enum class ModelGroup { Robots, Bosses, Items, LevelPieces, Other, Levels };

struct ModelEntry {
    std::string name;       // as the model calls itself ("ch00_00B")
    std::string label;      // what the list shows ("ch00_00 body")
    ModelGroup group{};
    int number{};           // archive file
    std::uint32_t offset{}; // where it starts (the 0x34 of a packed one)
    std::uint32_t size{};   // its bytes there
    bool packed{};
    int copies{1};
    int shadow = -1;        // levels: the entry of its shadow model
    // The robots' parts: the packed picture list that goes with the model (its textures, in order); size 0: none.
    std::uint32_t list_offset{}, list_size{};
};

class ModelLibrary {
public:
    explicit ModelLibrary(GameArchive &archive);
    ~ModelLibrary();
    [[nodiscard]] bool ready() const { return ready_; }
    [[nodiscard]] float progress() const { return progress_; }
    // Once ready: models by group, then the levels.
    [[nodiscard]] const std::vector<ModelEntry> &entries() const { return entries_; }
    std::optional<Model> load(const ModelEntry &entry, std::string &error) const;
    // A level with its shadow (group 1).
    std::optional<Model> load_level(const ModelEntry &entry, std::string &error) const;
    // The unpacked GMO file.
    [[nodiscard]] std::vector<std::uint8_t> bytes(const ModelEntry &entry) const;

private:
    void scan();
    GameArchive &archive_;
    std::vector<ModelEntry> entries_;
    struct Picture {
        int number;
        std::uint32_t offset, size;
    };
    std::vector<std::pair<std::string, Picture>> pictures_;  // every TDL picture, sorted by name
    std::atomic<bool> ready_{false}, stop_{false};
    std::atomic<float> progress_{0.f};
    std::thread thread_;
};

const char *group_name(ModelGroup group);

struct ModelView {
    float yaw = 0.6f, pitch = 0.3f;
    float zoom = 1.f;     // 1 = the whole model
    float pan[2]{};       // in model radii
    bool textured = true;
    bool lighting = true;
    bool wireframe = false;
    unsigned hidden = 0u;  // groups (Model::Batch::group) not drawn, one bit each
    bool stand = false;    // a level: on a light backdrop
    float cut = 1.f;       // levels: leave out what is above this share of the height
    float bright = 1.f;    // the vertices' colours (the levels' baked light) times this
};
// Draws `model` into `rgba` (width x height, RGBA bytes); `posed`: its vertices
// somewhere else than where the model has them (an animation).
void render_model(const Model &model, const ModelView &view, int width, int height, std::vector<std::uint8_t> &rgba,
                  const std::vector<Model::Vertex> *posed = nullptr);
// `model` as a glTF binary file Blender opens, with its textures, skeleton and
// animations; groups set in `hidden` are left out. An error, or "".
std::string export_glb(const Model &model, unsigned hidden, const std::filesystem::path &file);

}  // namespace spookycerberus
