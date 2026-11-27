// The asset browser's index. Pure data (no ImGui, no Direct3D), built a slice at a time by index_step.
#pragma once
#include "core/common.h"
#include "browser/map_uses.h"
#include "core/file_writer.h"

enum AssetKind {
    A_MODEL,
    A_PARTICLE,
    A_TEXTURE,
    A_MATERIAL,
    A_SOUND,
    A_PREFAB,
    A_KIND_COUNT
};

    // name: the game name maps use ("props/garbage/prop_tin_can"); file: the file that defines the asset.
struct Asset {
    AssetKind kind = A_MODEL;
    std::string name, lowerName, file;
    // models: the shelf from project/lists; sounds: single / composite / collection; others: the top folder.
    std::string group, shelf, lowerShelf;
    // stamp changes when any of the asset's files changes; overlay: a file of it comes from the overlay folder.
    uint64_t bytes = 0, stamp = 0;
    bool overlay = false;
    // Valid once metaKnown. triangles: of the most detailed LOD, -1 unknown; extent: bounding box size in metres;
    // textureStamp: the stamps of the textures the model names (a texture replaced in the overlay changes it).
    bool metaKnown = false;
    int triangles = -1;
    float extent[3] = {0, 0, 0};
    bool collision = false;
    std::vector<std::string> materials, textures;
    uint64_t textureStamp = 0;
    int width = 0, height = 0;
    std::string format;
    std::string stage, surface;
    std::string audio;
    float seconds = 0;
    int channels = 0;
    // Prefabs only.
    int objects = 0;
    std::vector<std::string> tags;
};

struct AssetFolder {
    std::string name, path;
    int count = 0;
    std::vector<AssetFolder> folders;
};

enum IndexStage {
    IX_START,
    IX_CACHE,
    IX_ARCHIVES,
    IX_OVERLAY,
    IX_SORT,
    IX_METADATA,
    IX_SAVE,
    IX_DONE
};

// A model whose metadata is read a surface at a time across slices.
struct ModelMetaStep {
    bool started = false;
    bc::Node settings;
    std::vector<std::string> surfaces;
    size_t next = 0;
    std::set<std::string> materials, textures;
};

struct AssetIndex {
    std::vector<Asset> assets[A_KIND_COUNT];
    std::unordered_map<std::string, int> byName[A_KIND_COUNT];
    AssetFolder folders[A_KIND_COUNT];
    // Every name of every kind in one lookup, so a map's text is hashed once. The keys point into the lists, which
    // never grow past their reserved room once made.
    std::unordered_multimap<std::string_view, std::pair<int, int>> names;
    std::vector<MapSource> maps;
    // The build in progress, kept across slices. found is keyed by name (a sound's with its sub-kind).
    IndexStage stage = IX_START;
    uint64_t vfsGeneration = 0;
    std::unordered_map<std::string, Vfs::Entry>::const_iterator walk;
    std::map<std::string, Asset> found[A_KIND_COUNT];
    int sortKind = 0;
    std::map<std::string, Asset>::iterator sortAt;
    bool sorting = false;
    int metaKind = 0, metaNext = 0;
    ModelMetaStep modelStep;
    // cached: metadata of earlier runs, used while the stamp matches.
    fs::path cacheFile;
    std::string cacheText;
    size_t cacheAt = 0;
    int saveKind = 0, saveNext = 0;
    std::unordered_map<std::string, Asset> cached[A_KIND_COUNT];
    bool metaRead = false;  // read from the game files in this build: the cache file is written again
    // Read once per build (models share materials).
    std::unordered_map<std::string, std::vector<std::string>> materialTextures;
    std::unique_ptr<FileWriter> cacheWriter;
    size_t cacheBytes = 0;
    double buildMs = 0, worstSliceMs = 0;
    int slices = 0;
};

using Deadline = std::chrono::steady_clock::time_point;

Deadline deadline_in(double milliseconds);
bool past(Deadline deadline);
std::string lower_text(const std::string& text);
bool index_step(AssetIndex& index, const Vfs& vfs, Deadline deadline);
void index_restart(AssetIndex& index);
const char* asset_kind_word(AssetKind kind);
const Asset* find_asset(const AssetIndex& index, AssetKind kind, const std::string& name);
void set_assets(AssetIndex& index, AssetKind kind, std::vector<Asset> assets);
void count_uses(const bc::Node& root, const AssetIndex& index, std::vector<int> uses[A_KIND_COUNT]);
