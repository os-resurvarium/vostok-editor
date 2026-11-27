// Models and prefabs are rendered once and saved as DXT1 (a later run reads 11 KB instead of loading the model); an
// effect is drawn at its peak (the step with the most particles in its first 3 s); a texture shows its smallest mip
// levels directly. All are made only for tiles on screen, within the frame's time budget.
#include "browser/thumbnails.h"
#include "browser/particle_preview.h"
#include "browser/prefab_library.h"
#include "game/imported_model.h"
#include "game/model_write.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "render/textures.h"

// render_model_into turns the model by time * 0.6 rad: about 34 degrees, a three-quarter view of its front. Raise a
// version to make every saved thumbnail of it stale (the particle one when the player draws effects differently).
static const float kThumbTurn = 1.f;
static const char* kThumbVersion = "1";
static const char* kParticleThumbVersion = "2";

// A model's key also holds its textures' stamp: a texture replaced in the overlay gets a new thumbnail.
std::string thumb_key(const Asset& asset) {
    char stamp[48];
    if (asset.kind == A_MODEL)
        snprintf(stamp, sizeof stamp, "%llx.%llx", (unsigned long long)asset.stamp,
                 (unsigned long long)asset.textureStamp);
    else
        snprintf(stamp, sizeof stamp, "%llx", (unsigned long long)asset.stamp);
    return std::string(asset_kind_word(asset.kind)) + ":" + asset.name + "@" + stamp;
}
// A hash: names may hold any character; the hash keeps them short and flat.
std::string thumb_file_name(const Asset& asset) {
    uint64_t hash = 14695981039346656037ull;
    for (char letter : thumb_key(asset) + "#" + (asset.kind == A_PARTICLE ? kParticleThumbVersion : kThumbVersion))
        hash = (hash ^ (uint8_t)letter) * 1099511628211ull;
    char name[32];
    snprintf(name, sizeof name, "%016llx.dds", (unsigned long long)hash);
    return name;
}

// Null when not in memory, and the asset is queued for thumb_work unless it has no picture. Sounds have none; a
// material shows its first texture (its albedo) once its metadata is read; a model waits for its metadata (its key
// needs the textures' stamp).
ID3D11ShaderResourceView* thumb_find(ThumbCache& thumbs, const Asset& asset) {
    bool material = asset.kind == A_MATERIAL;
    if (asset.kind == A_SOUND || (material && (!asset.metaKnown || asset.textures.empty())) ||
        (asset.kind == A_MODEL && !asset.metaKnown))
        return nullptr;
    std::string key = thumb_key(asset);
    if (ID3D11ShaderResourceView** found = thumbs.memory.find(key, thumbs.frame))
        return *found;
    if (!thumbs.none.count(key))
        thumbs.wanted.push_back(&asset);
    return nullptr;
}

// Once.
static void make_targets(Renderer& renderer) {
    ThumbCache& thumbs = renderer.thumbs;
    if (thumbs.target)
        return;
    D3D11_TEXTURE2D_DESC desc{kThumbSize,
                              kThumbSize,
                              1,
                              1,
                              DXGI_FORMAT_R8G8B8A8_TYPELESS,
                              {1, 0},
                              D3D11_USAGE_DEFAULT,
                              D3D11_BIND_RENDER_TARGET,
                              0,
                              0};
    renderer.dev->CreateTexture2D(&desc, nullptr, &thumbs.target);
    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    renderer.dev->CreateRenderTargetView(thumbs.target, &rtvDesc, &thumbs.rtv);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    renderer.dev->CreateTexture2D(&desc, nullptr, &thumbs.staging);
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    desc.CPUAccessFlags = 0;
    renderer.dev->CreateTexture2D(&desc, nullptr, &thumbs.depth);
    renderer.dev->CreateDepthStencilView(thumbs.depth, nullptr, &thumbs.dsv);
}
// BGRA, the sRGB-encoded bytes as they are shown.
static Img read_target(Renderer& renderer) {
    ThumbCache& thumbs = renderer.thumbs;
    Img image;
    renderer.ctx->CopyResource(thumbs.staging, thumbs.target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(renderer.ctx->Map(thumbs.staging, 0, D3D11_MAP_READ, 0, &mapped)))
        return image;
    image.width = image.height = kThumbSize;
    image.pixels.resize((size_t)kThumbSize * kThumbSize * 4);
    for (int row = 0; row < kThumbSize; row++)
        for (int column = 0; column < kThumbSize; column++) {
            const uint8_t* texel = (const uint8_t*)mapped.pData + (size_t)row * mapped.RowPitch + column * 4;
            uint8_t* pixel = &image.pixels[((size_t)row * kThumbSize + column) * 4];
            pixel[0] = texel[2];
            pixel[1] = texel[1];
            pixel[2] = texel[0];
            pixel[3] = 255;
        }
    renderer.ctx->Unmap(thumbs.staging, 0);
    return image;
}
static double since(std::chrono::steady_clock::time_point started) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
}
// Models and effects: in the disk cache; prefabs: next to their file. Empty: none.
static fs::path saved_file(const ThumbCache& thumbs, const Asset& asset) {
    if (asset.kind == A_PREFAB)
        return prefab_picture(fs::u8path(asset.file));
    const char* kindFolder = asset.kind == A_PARTICLE ? "particles" : "models";
    return thumbs.folder.empty() ? fs::path() : thumbs.folder / kindFolder / thumb_file_name(asset);
}
// True while the read is on its way. A key looked for in vain is not looked for again until its thumbnail is saved:
// tiles ask every frame.
static bool read_saved(ThumbCache& thumbs, const Asset& asset, const std::string& key) {
    fs::path file = saved_file(thumbs, asset);
    if (file.empty() || thumbs.notSaved.count(key))
        return false;
    bool asked = thumbs.reading.emplace(file.u8string(), key).second;
    if (asked)
        thumbs.reader.read(file);
    return true;
}
// Their parts load in continue_job.
static void start_job(Vfs& vfs, Renderer& renderer, const Asset& asset) {
    ModelJob& job = renderer.thumbs.job;
    job.active = true;
    job.name = asset.name;
    job.key = thumb_key(asset);
    job.file = saved_file(renderer.thumbs, asset);
    auto started = std::chrono::steady_clock::now();
    std::vector<ModelPlacement> placements{{asset.name, {}}};
    XMStoreFloat4x4(&placements[0].world, XMMatrixIdentity());
    if (asset.kind == A_PREFAB)
        placements = renderer.thumbs.prefabModels[asset.name];
    std::map<std::string, size_t> modelIndex;
    for (const ModelPlacement& placement : placements) {
        auto [found, added] = modelIndex.emplace(placement.model, job.models.size());
        if (added)
            job.models.push_back({placement.model, model_parts(vfs, placement.model), Model{}});
        job.placed.push_back({found->second, placement.world});
    }
    job.milliseconds = since(started);
}
// Returns the thumbnail as a DXT1 file (empty when nothing can be drawn).
static std::vector<uint8_t> render_job(Renderer& renderer) {
    ModelJob& job = renderer.thumbs.job;
    std::vector<PlacedModel> shown;
    for (const auto& [modelIndex, world] : job.placed)
        if (!job.models[modelIndex].model.surfaces.empty())
            shown.push_back({&job.models[modelIndex].model, world});
    if (shown.empty())
        return {};
    make_targets(renderer);
    ThumbCache& thumbs = renderer.thumbs;
    render_models_into(renderer, shown, kThumbTurn, thumbs.rtv, thumbs.dsv, 0, 0, (float)kThumbSize, true);
    Img image = read_target(renderer);
    return image.pixels.empty() ? std::vector<uint8_t>{} : dds_encode(image, false);
}
static void end_job(Renderer& renderer) {
    ModelJob& job = renderer.thumbs.job;
    for (JobModel& loaded : job.models)
        release_model(loaded.model);
    release_caches(renderer, job.caches);
    job = ModelJob{};
}
static bool job_loaded(const ModelJob& job) {
    return job.nextModel >= job.models.size();
}
// The next model once a model is complete.
static void load_next_part(Vfs& vfs, Renderer& renderer, ModelJob& job) {
    JobModel& current = job.models[job.nextModel];
    if (job.nextPart < current.parts.surfaces.size()) {
        load_model_part(vfs, renderer, current.model, current.parts, job.nextPart++);
        return;
    }
    job.nextModel++;
    job.nextPart = 0;
}
// Into caches of its own with small textures: a big building or a prefab spreads over several frames. When all are
// loaded and time is left: renders, saves, frees the models and returns true with the thumbnail in `view` (null:
// nothing to draw).
static bool continue_job(Vfs& vfs, Renderer& renderer, Deadline deadline, ID3D11ShaderResourceView*& view) {
    ModelJob& job = renderer.thumbs.job;
    ThumbStats& stats = renderer.thumbs.stats;
    auto started = std::chrono::steady_clock::now();
    {
        UseCaches use(renderer, job.caches, kThumbTextureSize);
        while (!job_loaded(job) && !past(deadline))
            load_next_part(vfs, renderer, job);
    }
    if (!job_loaded(job) || past(deadline)) {  // rendering, too, waits for a new budget
        job.milliseconds += since(started);
        return false;
    }
    std::vector<uint8_t> bytes = render_job(renderer);
    if (!bytes.empty() && !job.file.empty()) {
        renderer.thumbs.writer.write(job.file, bytes);
        renderer.thumbs.notSaved.erase(job.key);
    }
    view = bytes.empty() ? nullptr : texture_from_dds(renderer, bytes, false);
    job.milliseconds += since(started);
    stats.rendered++;
    stats.renderMs += job.milliseconds;
    stats.worstRenderMs = std::max(stats.worstRenderMs, job.milliseconds);
    end_job(renderer);
    return true;
}
// Its mip levels up to the thumbnail size (the sRGB-encoded bytes as they are shown).
static ID3D11ShaderResourceView* texture_thumb(Vfs& vfs, Renderer& renderer, const Asset& asset) {
    auto started = std::chrono::steady_clock::now();
    std::vector<uint8_t> bytes;
    std::string file = asset.kind == A_MATERIAL ? "textures/" + asset.textures[0] + ".dds" : asset.file;
    ID3D11ShaderResourceView* view =
        read_small_dds(vfs, file, kThumbSize, bytes) ? texture_from_dds(renderer, bytes, false) : nullptr;
    renderer.thumbs.stats.textures++;
    renderer.thumbs.stats.textureMs +=
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return view;
}

static void end_particle_job(Renderer& renderer) {
    ParticleJob& job = renderer.thumbs.particleJob;
    release_caches(renderer, job.caches);
    job = ParticleJob{};
}
static void start_particle_job(Vfs& vfs, Renderer& renderer, const Asset& asset) {
    ParticleJob& job = renderer.thumbs.particleJob;
    auto started = std::chrono::steady_clock::now();
    job.active = true;
    job.key = thumb_key(asset);
    job.file = saved_file(renderer.thumbs, asset);
    job.effect = std::make_unique<FxEffect>();
    {
        UseCaches use(renderer, job.caches, kThumbTextureSize);
        fx_load_effect(vfs, renderer, asset.name, *job.effect);
    }
    fx_peak_start(job.search, &job.effect->fx, kPreviewSeed);
    job.milliseconds = since(started);
}
// On black, framed on its particles; empty: no particle at any step, or nothing drawn.
static std::vector<uint8_t> render_particle_job(Log& log, Renderer& renderer) {
    ParticleJob& job = renderer.thumbs.particleJob;
    if (job.search.bestCount <= 0)
        return {};
    make_targets(renderer);
    ParticleView view;
    particle_frame(view.orbit, job.search.best);
    ThumbCache& thumbs = renderer.thumbs;
    if (particle_render(log, renderer, *job.effect, job.search.best, view, thumbs.rtv, thumbs.dsv, kThumbSize) <= 0)
        return {};
    Img image = read_target(renderer);
    return image.pixels.empty() ? std::vector<uint8_t>{} : dds_encode(image, false);
}
// A few steps at a time until the deadline; when it is over and time is left, renders and saves the thumbnail and
// returns true with it in `view` (null: nothing to draw).
static bool continue_particle_job(Log& log, Renderer& renderer, Deadline deadline, ID3D11ShaderResourceView*& view) {
    static const int kStepsPerCheck = 6;
    ParticleJob& job = renderer.thumbs.particleJob;
    ThumbStats& stats = renderer.thumbs.stats;
    auto started = std::chrono::steady_clock::now();
    while (!job.search.done && !past(deadline))
        fx_peak_step(job.search, kStepsPerCheck);
    if (!job.search.done || past(deadline)) {
        job.milliseconds += since(started);
        stats.worstEffectSliceMs = std::max(stats.worstEffectSliceMs, since(started));
        return false;
    }
    std::vector<uint8_t> bytes = render_particle_job(log, renderer);
    if (!bytes.empty() && !job.file.empty()) {
        renderer.thumbs.writer.write(job.file, bytes);
        renderer.thumbs.notSaved.erase(job.key);
    }
    view = bytes.empty() ? nullptr : texture_from_dds(renderer, bytes, false);
    stats.worstEffectSliceMs = std::max(stats.worstEffectSliceMs, since(started));
    job.milliseconds += since(started);
    stats.effects++;
    stats.effectMs += job.milliseconds;
    stats.worstEffectMs = std::max(stats.worstEffectMs, job.milliseconds);
    end_particle_job(renderer);
    return true;
}

// No view: notes that the asset has none. False when the cache is full of thumbnails shown this frame (more tiles
// than it holds: the rest stay icons).
static bool keep(ThumbCache& thumbs, const std::string& key, ID3D11ShaderResourceView* view,
                 std::vector<ID3D11ShaderResourceView*>& evicted) {
    if (!view) {
        thumbs.none.insert(key);
        thumbs.stats.none++;
        return true;
    }
    if (thumbs.memory.put(key, view, thumbs.frame, evicted))
        return true;
    release(view);
    return false;
}

// Until the deadline; a missing or unreadable file means the model is rendered instead. False when the memory cache
// is full.
static bool take_saved(Renderer& renderer, Deadline deadline, std::vector<ID3D11ShaderResourceView*>& evicted) {
    ThumbCache& thumbs = renderer.thumbs;
    for (FileRead& read : thumbs.reader.take())
        thumbs.readBack.push_back(std::move(read));
    size_t used = 0;
    bool full = false;
    for (; used < thumbs.readBack.size() && !full && !past(deadline); used++) {
        FileRead& read = thumbs.readBack[used];
        auto asked = thumbs.reading.find(read.path.u8string());
        if (asked == thumbs.reading.end())
            continue;  // asked for before thumb_clear
        std::string key = std::move(asked->second);
        thumbs.reading.erase(asked);
        ID3D11ShaderResourceView* view = read.found ? texture_from_dds(renderer, read.bytes, false) : nullptr;
        if (!view) {
            thumbs.notSaved.insert(key);
            continue;
        }
        thumbs.stats.fromDisk++;
        thumbs.stats.diskMs += read.milliseconds;
        thumbs.stats.worstDiskMs = std::max(thumbs.stats.worstDiskMs, read.milliseconds);
        full = !keep(thumbs, key, view, evicted);
    }
    thumbs.readBack.erase(thumbs.readBack.begin(), thumbs.readBack.begin() + used);
    return full;
}

// First the saved ones read meanwhile and the jobs in progress, then the others in the order the tiles asked (one new
// model thumbnail at a time). What is left waits: its tiles ask again while they are shown.
void thumb_work(Vfs& vfs, Log& log, Renderer& renderer, Deadline deadline) {
    ThumbCache& thumbs = renderer.thumbs;
    std::vector<ID3D11ShaderResourceView*> evicted;
    bool full = take_saved(renderer, deadline, evicted);
    thumbs.waiting = 0;
    ID3D11ShaderResourceView* view = nullptr;
    std::string jobKey = thumbs.job.key;
    if (!full && thumbs.job.active && !past(deadline) && continue_job(vfs, renderer, deadline, view))
        full = !keep(thumbs, jobKey, view, evicted);
    std::string particleKey = thumbs.particleJob.key;
    if (!full && thumbs.particleJob.active && !past(deadline) && continue_particle_job(log, renderer, deadline, view))
        full = !keep(thumbs, particleKey, view, evicted);
    for (const Asset* asset : thumbs.wanted) {
        std::string key = thumb_key(*asset);
        if (thumbs.memory.find(key, thumbs.frame) || thumbs.none.count(key) || key == thumbs.job.key ||
            key == thumbs.particleJob.key)
            continue;  // made meanwhile, has none, or in progress
        if (past(deadline) || full) {
            thumbs.waiting++;
            continue;
        }
        bool effect = asset->kind == A_PARTICLE;
        bool busy = effect ? thumbs.particleJob.active : thumbs.job.active;
        if (asset->kind == A_TEXTURE || asset->kind == A_MATERIAL)
            full = !keep(thumbs, key, texture_thumb(vfs, renderer, *asset), evicted);
        else if (read_saved(thumbs, *asset, key) || busy)
            thumbs.waiting++;
        else if (effect) {
            start_particle_job(vfs, renderer, *asset);
            if (continue_particle_job(log, renderer, deadline, view))
                full = !keep(thumbs, key, view, evicted);
        } else {
            start_job(vfs, renderer, *asset);
            if (continue_job(vfs, renderer, deadline, view))
                full = !keep(thumbs, key, view, evicted);
        }
    }
    thumbs.waiting += thumbs.job.active + thumbs.particleJob.active;
    for (ID3D11ShaderResourceView* old : evicted)
        release(old);
    thumbs.wanted.clear();
    thumbs.frame++;
}

// The disk cache stays.
void thumb_clear(Renderer& renderer) {
    ThumbCache& thumbs = renderer.thumbs;
    for (ID3D11ShaderResourceView* view : thumbs.memory.clear())
        release(view);
    end_job(renderer);
    end_particle_job(renderer);
    thumbs.reader.cancel();
    thumbs.reading.clear();
    thumbs.readBack.clear();
    thumbs.none.clear();
    thumbs.notSaved.clear();
    thumbs.wanted.clear();
    thumbs.waiting = 0;
    thumbs.stats = ThumbStats{};
}
