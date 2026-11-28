#pragma once
#include "core/common.h"
#include "project/selection.h"

struct Camera;
struct Model;

// kListPath, kListName and the .vprefab list words follow this order.
enum ListKind {
    L_VISUAL,
    L_COLLISION,
    L_CLIENT,
    L_RESPAWN,
    L_ZONE,
    L_COUNT
};

struct Inst {
    int list, index;
    Model* model = nullptr;
    XMFLOAT4X4 world;
    XMFLOAT3 wmin, wmax, pos;
    int probe = -1;
    float probeScore = 1e30f;  // probe: the probe that lights it; score: distance / probe box (<= 1 inside)
    std::string type, label;
    bool mirrored = false;
    // For the projected decals: game/decals.h SurfaceBits; 0: none.
    uint8_t surface = 0;
    bool hidden = false, frozen = false;
    std::string group, layer;
};

// toBoxSpace: world -> box space; inner (xyz, power), outer (xyz, directional_factor). cube: empty when none;
// reflectScale: the cube's stored light back to radiance, times specular_multiplier.
struct Probe {
    XMFLOAT3 pos, ext;
    XMFLOAT4 sh[9];
    XMFLOAT4 toBoxSpace[3];
    XMFLOAT4 inner, outer;
    XMFLOAT3 bmin, bmax;
    std::string cube;
    bool parallax;
    float reflectScale;
};

// The game lighting's probe grid: square cells over the probes' boxes (x, z), each listing the probes whose box reaches
// into it, so the shader finds every probe that can light a pixel (the game blends all of them per pixel).
// cells: two numbers per cell, row by row: its first entry in list and its count; list: probe indices.
struct ProbeGrid {
    float cornerX = 0, cornerZ = 0, cellsPerMetre = 0;
    int columns = 0, rows = 0;
    std::vector<uint32_t> cells, list;
};
ProbeGrid probe_grid(const std::vector<Probe>& probes);

// tree and files hold the state on the other side of the command: before it while applied, after it once undone.
struct Command {
    std::string name;
    bc::Node tree;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
};

// commands[0, done) are applied; group > 0 while a compound command runs; revision counts begun, undone and redone
// commands (derived data is stale when it changed); savedAt: applied count at the last save or open, -1 when gone;
// savedTree: the map as saved or opened, so an undo back to it also catches a change made outside the history.
struct History {
    std::vector<Command> commands;
    bc::Node savedTree;
    int done = 0;
    int group = 0;
    unsigned revision = 0;
    int savedAt = 0;
};

struct Project {
    std::string name;
    bc::Node root;
    bool loaded = false, dirty = false;
    // grass: the vegetation object's layers (drawn only, never saved).
    std::vector<Inst> inst, grass;
    std::vector<Probe> probes;
    History history;
    // A cached index env_node checks before use: the renderer asks for the environment many times a frame.
    int envIndex = -1;
    // rebuild adds instances list by list, in index order.
    int instStart[L_COUNT] = {};
    // Counts rebuilds of inst and editor-field changes: anything keeping inst indices is stale when it changed.
    unsigned instRevision = 0;
    size_t baseSignature = 0;
    bool hasBase = false;
    XMFLOAT3 bmin{0, 0, 0}, bmax{0, 0, 0};
};

bc::Node* env_node(Project& project);
const bc::Node* env_node(const Project& project);
Inst* inst_of(Project& project, int list, int index);
bc::Node* list_node(Project& project, int list);
const bc::Node* list_node(const Project& project, int list);
bc::Node* obj(Project& project, int list, int index);
const bc::Node* obj(const Project& project, int list, int index);
std::vector<Sel> objects_naming(const Project& project, const std::string& name);
bool open_project(Editor& editor, Renderer& renderer, const std::string& name);
void rebuild(Editor& editor, Renderer& renderer);
void refresh(Project& project, Vfs& vfs, Renderer& renderer, int list, int index);
bool save_project(Editor& editor);
void set_field(bc::Node& owner, const std::string& key, const std::string& value);
bool collision_changed(Project& project);
void build_instance(Project& project, Vfs& vfs, Renderer& renderer, Inst& inst);
void load_grass(Project& project, Vfs& vfs, Renderer& renderer);
XMFLOAT3 color_of_type(const std::string& type);

extern const char* const kListName[L_COUNT];
