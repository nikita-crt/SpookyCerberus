#pragma once
// The museum's model viewer: every model in the game's archive (fib.hpp) whose
// name can be found (fnmdl.hpp); a software renderer for them and the export to
// Blender (.glb).

#include "fib.hpp"
#include "gmo.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace spookycerberus {

enum class ModelGroup { Characters, Props, Pickups, Other, Levels };

struct ModelEntry {
    std::string name;     // as the archive calls it ("char_leech": models/char_leech/char_leech.bfnmdl)
    std::string label;    // what the list shows ("leech")
    ModelGroup group{};
    std::uint32_t hash{};  // its file in the archive
};

class ModelLibrary {
public:
    explicit ModelLibrary(FibArchive &archive);
    ~ModelLibrary();
    [[nodiscard]] bool ready() const { return ready_; }
    [[nodiscard]] float progress() const { return progress_; }
    // Once ready: models by group, then the levels.
    [[nodiscard]] const std::vector<ModelEntry> &entries() const { return entries_; }
    std::optional<Model> load(const ModelEntry &entry, std::string &error) const;
    // A level (not read yet: the same as load).
    std::optional<Model> load_level(const ModelEntry &entry, std::string &error) const;
    // The model's file, unpacked.
    [[nodiscard]] std::vector<std::uint8_t> bytes(const ModelEntry &entry) const;

private:
    void scan();
    FibArchive &archive_;
    std::vector<ModelEntry> entries_;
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
