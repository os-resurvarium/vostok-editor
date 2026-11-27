// Thumbnails made when a tile shows them, kept in memory (least recently used out first) and, for models and
// effects, on disk as DXT1 files keyed by the asset's name and file stamp (a prefab's: <name>.dds next to its file).
// A tile shows an icon until its thumbnail is made.
#pragma once
#include "browser/asset_index.h"
#include "browser/lru.h"
#include "core/file_reader.h"
#include "core/file_writer.h"
#include "game/particles.h"
#include "render/particles.h"
#include "render/models.h"

// kThumbTextureSize: the size of the textures a model's thumbnail loads.
static const int kThumbSize = 128;
static const size_t kThumbCapacity = 512;
static const int kThumbTextureSize = 128;

struct ThumbStats {
    int rendered = 0, fromDisk = 0, textures = 0, none = 0, effects = 0;
    double renderMs = 0, worstRenderMs = 0, diskMs = 0, worstDiskMs = 0, textureMs = 0;
    double effectMs = 0, worstEffectMs = 0, worstEffectSliceMs = 0;
};

struct JobModel {
    std::string name;
    ModelParts parts;
    Model model;
};

// Made over several frames. models: a prefab's each once; placed: index into models and world matrix.
struct ModelJob {
    std::string name, key;
    fs::path file;
    std::vector<JobModel> models;
    std::vector<std::pair<size_t, XMFLOAT4X4>> placed;
    size_t nextModel = 0, nextPart = 0;
    AssetCaches caches;
    double milliseconds = 0;
    bool active = false;
};

// Made over several frames, into caches of its own with textures at thumbnail size, freed when done.
struct ParticleJob {
    std::string key;
    fs::path file;
    std::unique_ptr<FxEffect> effect;
    AssetCaches caches;
    FxPeakSearch search;
    double milliseconds = 0;
    bool active = false;
};

// none: keys of assets without a picture (a skinned or empty model, an unreadable texture); notSaved: keys the disk
// cache (folder, empty: none) was found not to hold; reading: reads asked, file -> key; readBack: reads back but
// not made into textures yet; prefabModels: by asset name, placed relative to the pivot (the browser fills them).
struct ThumbCache {
    LruCache<ID3D11ShaderResourceView*> memory{kThumbCapacity};
    std::vector<const Asset*> wanted;
    int waiting = 0;
    std::unordered_set<std::string> none;
    ModelJob job;
    ParticleJob particleJob;
    fs::path folder;
    std::unordered_set<std::string> notSaved;
    FileWriter writer;
    FileReader reader;
    std::unordered_map<std::string, std::string> reading;
    std::vector<FileRead> readBack;
    uint64_t frame = 1;
    ID3D11Texture2D *target = nullptr, *depth = nullptr, *staging = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ThumbStats stats;
    std::unordered_map<std::string, std::vector<ModelPlacement>> prefabModels;
};

std::string thumb_key(const Asset& asset);
std::string thumb_file_name(const Asset& asset);
ID3D11ShaderResourceView* thumb_find(ThumbCache& thumbs, const Asset& asset);
void thumb_work(Vfs& vfs, Log& log, Renderer& renderer, Deadline deadline);
void thumb_clear(Renderer& renderer);
