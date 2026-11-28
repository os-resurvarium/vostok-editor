#include "browser/asset_index.h"
#include "game/ogg_stream.h"
#include "core/nodes.h"
#include "game/sounds.h"
#include "project/lists.h"
#include "render/materials.h"
#include "render/models.h"
#include <charconv>

// Change the number when the line format or what it caches changes: a file with another first line is rebuilt.
static const char* kCacheHeader = "# Vostok Editor asset index 5";
// Deadline checks: every kWalkSlice archive files, every kSortSlice cache lines or assets.
static const int kWalkSlice = 512;
static const int kSortSlice = 64;

Deadline deadline_in(double milliseconds) {
    return std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                  std::chrono::duration<double, std::milli>(milliseconds));
}
bool past(Deadline deadline) {
    return std::chrono::steady_clock::now() >= deadline;
}
std::string lower_text(const std::string& text) {
    std::string lower = text;
    for (char& letter : lower)
        letter = (char)tolower((unsigned char)letter);
    return lower;
}
const char* asset_kind_word(AssetKind kind) {
    static const char* const kWords[A_KIND_COUNT] = {"model", "particle", "texture", "material", "sound", "prefab"};
    return kWords[kind];
}

// FNV-1a.
static uint64_t fnv(const void* bytes, size_t size, uint64_t hash = 14695981039346656037ull) {
    for (size_t at = 0; at < size; at++)
        hash = (hash ^ ((const uint8_t*)bytes)[at]) * 1099511628211ull;
    return hash;
}
// place: archive and offset, or the overlay file's time.
static uint64_t file_stamp(const std::string& path, uint64_t place, uint64_t size) {
    uint64_t hash = fnv(path.data(), path.size());
    hash = fnv(&place, sizeof place, hash);
    return fnv(&size, sizeof size, hash);
}
static bool has_suffix(const std::string& text, const char* suffix) {
    size_t length = strlen(suffix);
    return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
}

// defines: the file that defines the asset (other files only add to its size and stamp).
struct FileRole {
    AssetKind kind = A_MODEL;
    std::string key, name, shelf;
    bool defines = false;
};

struct SoundFolder {
    const char *folder, *suffix, *shelf;
};
static const SoundFolder kSoundFolders[] = {{"sounds/single/", ".raw_options", "single"},
                                            {"sounds/composite/", ".composite_sound", "composite"},
                                            {"sounds/collections/", ".sound_collection", "collection"}};

static bool classify_sound(const std::string& path, FileRole& role) {
    role.kind = A_SOUND;
    for (const SoundFolder& folder : kSoundFolders) {
        size_t folderLength = strlen(folder.folder);
        if (path.compare(0, folderLength, folder.folder) != 0)
            continue;
        role.shelf = folder.shelf;
        role.defines = has_suffix(path, folder.suffix);
        if (role.defines)
            role.name = path.substr(folderLength, path.size() - folderLength - strlen(folder.suffix));
        else if (role.shelf == "single" && has_suffix(path, ".ogg")) {
            role.name = path.substr(folderLength, path.size() - folderLength - 4);
            for (const char* quality : {".high", ".medium", ".low"})
                if (has_suffix(role.name, quality))
                    role.name.resize(role.name.size() - strlen(quality));
        } else
            return false;
        role.key = role.name + '\x01' + role.shelf;  // sorts as the name, then the sub-kind
        return true;
    }
    return false;
}
static bool classify(const std::string& path, FileRole& role) {
    role = FileRole{};
    if (path.compare(0, 7, "models/") == 0) {
        size_t modelEnd = path.find(".model/");
        if (modelEnd == std::string::npos)
            return false;
        role.kind = A_MODEL;
        role.name = path.substr(7, modelEnd - 7);
        role.defines = path.compare(modelEnd + 7, std::string::npos, "settings") == 0;
    } else if (path.compare(0, 10, "particles/") == 0 && has_suffix(path, ".particle")) {
        role.kind = A_PARTICLE;
        role.name = path.substr(10, path.size() - 19);
        role.defines = true;
    } else if (path.compare(0, 9, "textures/") == 0 && has_suffix(path, ".dds")) {
        role.kind = A_TEXTURE;
        role.name = path.substr(9, path.size() - 13);
        role.defines = true;
    } else if (path.compare(0, 19, "material_instances/") == 0 && has_suffix(path, ".material")) {
        role.kind = A_MATERIAL;
        role.name = path.substr(19, path.size() - 28);
        role.defines = true;
    } else if (path.compare(0, 7, "sounds/") == 0)
        return classify_sound(path, role);
    else
        return false;
    role.key = role.name;
    return true;
}
static const char* const kProjectFile = "/client_project";
static bool is_map_project(const std::string& path) {
    return path.compare(0, 9, "projects/") == 0 && path.size() > 9 + strlen(kProjectFile) &&
           has_suffix(path, kProjectFile);
}
static void add_file(AssetIndex& index, const std::string& path, uint64_t place, uint64_t size, bool overlay) {
    FileRole role;
    if (!classify(path, role))
        return;
    Asset& asset = index.found[role.kind][role.key];
    asset.bytes += size;
    asset.stamp += file_stamp(path, place, size);  // a sum: the order of the files does not matter
    asset.overlay |= overlay;
    if (role.defines) {
        asset.kind = role.kind;
        asset.name = role.name;
        asset.file = path;
        asset.shelf = role.shelf;
    }
}

static std::string_view next_field(std::string_view line, size_t& at) {
    size_t end = std::min(line.find('\t', at), line.size());
    std::string_view field = line.substr(std::min(at, line.size()), end - std::min(at, line.size()));
    at = end + 1;
    return field;
}
template <class Number> static Number field_number(std::string_view field, int base = 10) {
    Number number = 0;
    if constexpr (std::is_floating_point_v<Number>)
        std::from_chars(field.data(), field.data() + field.size(), number);
    else
        std::from_chars(field.data(), field.data() + field.size(), number, base);
    return number;
}
static void read_cache(AssetIndex& index) {
    std::ifstream in(index.cacheFile, std::ios::binary | std::ios::ate);
    std::string text(in ? (size_t)in.tellg() : 0, '\0');
    in.seekg(0);
    in.read(text.data(), (std::streamsize)text.size());  // in one read: a character at a time took 20 ms
    size_t headerEnd = text.find('\n');
    if (index.cacheFile.empty() || headerEnd == std::string::npos || text.compare(0, headerEnd, kCacheHeader) != 0)
        return;
    index.cacheText = std::move(text);
    index.cacheAt = headerEnd + 1;
}
static std::vector<std::string> split_names(std::string_view field) {
    std::vector<std::string> names;
    for (size_t start = 0; start < field.size();) {
        size_t end = std::min(field.find('|', start), field.size());
        names.emplace_back(field.substr(start, end - start));
        start = end + 1;
    }
    return names;
}
// Until the deadline; true when all lines are read.
static bool parse_cache(AssetIndex& index, Deadline deadline) {
    std::string_view text = index.cacheText;
    for (int count = 1; index.cacheAt < text.size(); count++) {
        if (count % kSortSlice == 0 && past(deadline))
            return false;
        size_t lineEnd = std::min(text.find('\n', index.cacheAt), text.size());
        std::string_view line = text.substr(index.cacheAt, lineEnd - index.cacheAt);
        index.cacheAt = lineEnd + 1;
        size_t at = 0;
        int kind = field_number<int>(next_field(line, at));
        if (kind < 0 || kind >= A_KIND_COUNT)
            continue;
        Asset& asset = index.cached[kind][std::string(next_field(line, at))];
        asset.stamp = field_number<uint64_t>(next_field(line, at), 16);
        asset.triangles = field_number<int>(next_field(line, at));
        for (float& side : asset.extent)
            side = field_number<float>(next_field(line, at));
        asset.collision = next_field(line, at) == "1";
        asset.width = field_number<int>(next_field(line, at));
        asset.height = field_number<int>(next_field(line, at));
        asset.format = next_field(line, at);
        asset.textures = split_names(next_field(line, at));
        asset.materials = split_names(next_field(line, at));
        asset.stage = next_field(line, at);
        asset.surface = next_field(line, at);
        asset.audio = next_field(line, at);
        asset.seconds = field_number<float>(next_field(line, at));
        asset.channels = field_number<int>(next_field(line, at));
    }
    index.cacheText.clear();
    return true;
}
template <class Number> static void append_field(std::string& line, Number number, int base = 10) {
    char text[32];
    std::to_chars_result result;
    if constexpr (std::is_floating_point_v<Number>)
        result = std::to_chars(text, text + sizeof text, number);
    else
        result = std::to_chars(text, text + sizeof text, number, base);
    line.append(text, result.ptr);
    line += '\t';
}
static void append_names(std::string& line, const std::vector<std::string>& names) {
    for (size_t name = 0; name < names.size(); name++)
        line.append(name ? "|" : "").append(names[name]);
    line.push_back('\t');
}
static void append_text(std::string& line, const std::string& text) {
    for (char letter : text)
        line.push_back(letter == '\t' || letter == '\n' || letter == '\r' ? ' ' : letter);
    line.push_back('\t');
}
static void append_line(std::string& text, const Asset& asset) {
    append_field(text, (int)asset.kind);
    text.append(asset.name).push_back('\t');
    append_field(text, asset.stamp, 16);
    append_field(text, asset.triangles);
    for (float side : asset.extent)
        append_field(text, side);
    append_field(text, asset.collision ? 1 : 0);
    append_field(text, asset.width);
    append_field(text, asset.height);
    append_text(text, asset.format);
    append_names(text, asset.textures);
    append_names(text, asset.materials);
    append_text(text, asset.stage);
    append_text(text, asset.surface);
    append_text(text, asset.audio);
    append_field(text, asset.seconds);
    append_field(text, asset.channels);
    text.back() = '\n';
}
static const AssetKind kSavedKinds[] = {A_MODEL, A_TEXTURE, A_MATERIAL, A_SOUND};
static const int kSavedKindCount = (int)(sizeof kSavedKinds / sizeof kSavedKinds[0]);
// A part at a time until the deadline, then handed to the writer thread: the frame never waits for the disk.
static bool save_cache(AssetIndex& index, Deadline deadline) {
    if (index.saveKind == 0 && index.saveNext == 0 && index.cacheText.empty()) {
        index.cacheText.reserve(index.cacheBytes);
        index.cacheText.append(kCacheHeader).push_back('\n');
    }
    for (; index.saveKind < kSavedKindCount; index.saveKind++, index.saveNext = 0) {
        const std::vector<Asset>& assets = index.assets[kSavedKinds[index.saveKind]];
        for (; index.saveNext < (int)assets.size(); index.saveNext++) {
            if (index.saveNext % kSortSlice == 0 && past(deadline))
                return false;
            append_line(index.cacheText, assets[index.saveNext]);
        }
    }
    index.cacheBytes = index.cacheText.size();
    if (!index.cacheWriter)
        index.cacheWriter = std::make_unique<FileWriter>();
    index.cacheWriter->write(index.cacheFile, std::vector<uint8_t>(index.cacheText.begin(), index.cacheText.end()));
    index.cacheText.clear();
    return true;
}

// Names must come sorted, so a folder's names come together.
static void add_to_folders(AssetFolder& root, const std::string& name) {
    AssetFolder* folder = &root;
    folder->count++;
    for (size_t slash = name.find('/'), start = 0; slash != std::string::npos;
         start = slash + 1, slash = name.find('/', start)) {
        std::string part = name.substr(start, slash - start);
        if (folder->folders.empty() || folder->folders.back().name != part)
            folder->folders.push_back(AssetFolder{part, name.substr(0, slash + 1)});
        folder = &folder->folders.back();
        folder->count++;
    }
}
// The textures' list is made before the models' (kSortOrder), so their stamps are known here.
static uint64_t texture_stamp(const AssetIndex& index, const Asset& model) {
    uint64_t stamp = 0;
    for (const std::string& name : model.textures)
        if (const Asset* texture = find_asset(index, A_TEXTURE, name))
            stamp += texture->stamp;
    return stamp;
}
// A model's textures are stamped again: a texture may have changed while the model did not.
static void describe(AssetIndex& index, Asset& asset) {
    std::string top = asset.name.substr(0, asset.name.find('/'));
    if (asset.kind == A_MODEL) {
        ModelShelf shelf = model_shelf(asset.name);
        asset.group = shelf.group;
        asset.shelf = shelf.kind;
    } else if (asset.kind == A_SOUND)
        asset.group = "sounds";
    else
        asset.group = asset.shelf = top;
    asset.lowerName = lower_text(asset.name);
    asset.lowerShelf = lower_text(asset.group + "/" + asset.shelf);
    // Particles have no metadata to read.
    asset.metaKnown = asset.kind == A_PARTICLE;
    auto cached = index.cached[asset.kind].find(asset.name);
    if (!asset.metaKnown && cached != index.cached[asset.kind].end() && cached->second.stamp == asset.stamp) {
        asset.triangles = cached->second.triangles;
        memcpy(asset.extent, cached->second.extent, sizeof asset.extent);
        asset.collision = cached->second.collision;
        asset.width = cached->second.width;
        asset.height = cached->second.height;
        asset.format = cached->second.format;
        asset.textures = cached->second.textures;
        asset.materials = cached->second.materials;
        asset.stage = cached->second.stage;
        asset.surface = cached->second.surface;
        asset.audio = cached->second.audio;
        asset.seconds = cached->second.seconds;
        asset.channels = cached->second.channels;
        asset.textureStamp = texture_stamp(index, asset);
        asset.metaKnown = true;
    }
}
// Textures before models: a model's thumbnail key needs the stamps of its textures. Prefabs are no game files:
// the prefab library fills their list.
static const AssetKind kSortOrder[] = {A_TEXTURE, A_MODEL, A_PARTICLE, A_MATERIAL, A_SOUND};
static const int kSortedKinds = (int)(sizeof kSortOrder / sizeof kSortOrder[0]);

static size_t found_total(const AssetIndex& index) {
    size_t total = 0;
    for (const std::map<std::string, Asset>& found : index.found)
        total += found.size();
    return total;
}
// The found map is ordered by name already; true when the kind is done.
static bool finish_kind(AssetIndex& index, Deadline deadline) {
    int kind = kSortOrder[index.sortKind];
    std::vector<Asset>& assets = index.assets[kind];
    std::map<std::string, Asset>& found = index.found[kind];
    if (!index.sorting) {
        // Room for every asset at once: the names lookup points into the list.
        if (index.names.empty())
            index.names.reserve(found_total(index));
        assets.clear();
        assets.reserve(found.size());
        index.byName[kind].clear();
        index.byName[kind].reserve(found.size());
        index.folders[kind] = AssetFolder{};
        index.sortAt = found.begin();
        index.sorting = true;
    }
    // Each found entry is erased once moved, so freeing the map is spread over the slices.
    for (int count = 1; index.sortAt != found.end(); index.sortAt = found.erase(index.sortAt), count++) {
        if (count % kSortSlice == 0 && past(deadline))
            return false;
        if (index.sortAt->second.file.empty())
            continue;  // a model folder without settings, a lone .ogg: no asset
        int assetIndex = (int)assets.size();
        assets.push_back(std::move(index.sortAt->second));
        describe(index, assets.back());
        if (index.byName[kind].emplace(assets.back().name, assetIndex).second)  // the first of equal names
            index.names.emplace(std::string_view(assets.back().name), std::make_pair(kind, assetIndex));
        add_to_folders(index.folders[kind], assets.back().name);
    }
    index.sorting = false;
    return true;
}

static const std::vector<std::string>& textures_of_material(AssetIndex& index, const Vfs& vfs,
                                                            const std::string& material) {
    auto [known, added] = index.materialTextures.try_emplace(material);
    std::vector<uint8_t> bytes;
    if (added && vfs.read("material_instances/" + material + ".material", bytes)) {
        try {
            known->second = material_textures(bc::load(bytes));
        } catch (...) {
        }
    }
    return known->second;
}
static void start_model_meta(const Vfs& vfs, Asset& asset, ModelMetaStep& step) {
    std::string base = "models/" + asset.name + ".model/";
    std::vector<uint8_t> bytes;
    step.started = true;
    asset.collision = vfs.exists(base + "collision/vertices");
    if (vfs.read(base + "render/export_properties", bytes)) {
        bc::Node properties = bc::load(bytes);
        const bc::Node* low = properties.get("bounding_box.min");
        const bc::Node* high = properties.get("bounding_box.max");
        if (low && high && low->float_count() >= 3 && high->float_count() >= 3)
            for (int axis = 0; axis < 3; axis++)
                asset.extent[axis] = high->floats()[axis] - low->floats()[axis];
    }
    if (vfs.read(base + "settings", bytes)) {
        asset.triangles = 0;
        step.settings = bc::load(bytes);
        step.surfaces = lod_surfaces(step.settings);
    }
}
// A surface at a time: false when the deadline passed first, and the next call goes on.
static bool read_model_meta(AssetIndex& index, const Vfs& vfs, Asset& asset, Deadline deadline) {
    ModelMetaStep& step = index.modelStep;
    std::string base = "models/" + asset.name + ".model/";
    std::vector<uint8_t> bytes;
    try {
        if (!step.started)
            start_model_meta(vfs, asset, step);
        for (; step.next < step.surfaces.size(); step.next++) {
            if (past(deadline))
                return false;
            const std::string& surface = step.surfaces[step.next];
            if (vfs.read(base + "render/" + surface + "/export_properties", bytes))
                if (const bc::Node* primitives = bc::load(bytes).get("source.primitives"))
                    asset.triangles += primitives->as_int();
            if (const bc::Node* material = step.settings.get("material_settings." + surface + ".material_name")) {
                step.materials.insert(material->text());
                for (const std::string& texture : textures_of_material(index, vfs, material->text()))
                    step.textures.insert(texture);
            }
        }
        asset.materials.assign(step.materials.begin(), step.materials.end());
        asset.textures.assign(step.textures.begin(), step.textures.end());
    } catch (...) {
        asset.triangles = -1;  // an unreadable file: unknown
    }
    step = ModelMetaStep{};
    return true;
}
static void read_texture_meta(const Vfs& vfs, Asset& asset) {
    std::vector<uint8_t> header;
    if (!vfs.read_range(asset.file, 0, 128, header) || header.size() < 128 || memcmp(header.data(), "DDS ", 4))
        return;
    uint32_t height, width;
    memcpy(&height, header.data() + 12, 4);
    memcpy(&width, header.data() + 16, 4);
    asset.width = (int)width;
    asset.height = (int)height;
    const char* fourCc = (const char*)header.data() + 84;
    asset.format = fourCc[0] ? std::string(fourCc, strnlen(fourCc, 4)) : "RGBA";
}
// The albedo goes first among the textures: the tile shows it.
static void read_material_meta(const Vfs& vfs, Asset& asset) {
    std::vector<uint8_t> bytes;
    if (!vfs.read(asset.file, bytes))
        return;
    try {
        bc::Node root = bc::load(bytes);
        asset.textures = material_textures(root);
        auto albedo = std::find(asset.textures.begin(), asset.textures.end(), material_albedo(root));
        if (albedo != asset.textures.end())
            std::rotate(asset.textures.begin(), albedo, albedo + 1);
        asset.stage = material_stage_word(root);
        asset.surface = gets(root.get("material.common"), "description");
    } catch (...) {
    }
}
// shortcut: a collection's length is not stamped with its item's file (an item replaced alone keeps the old length
// until the collection changes or the index cache is deleted); stamp it when overlay sounds are edited often.
static void read_sound_meta(const Vfs& vfs, Asset& asset) {
    asset.audio = snd_ogg(vfs, asset.name);
    OggInfo info = asset.audio.empty() ? OggInfo{} : read_ogg_info(vfs, asset.audio);
    asset.seconds = (float)info.seconds();
    asset.channels = info.channels;
}
static bool read_metadata(AssetIndex& index, const Vfs& vfs, Deadline deadline) {
    for (; index.metaKind < A_KIND_COUNT; index.metaKind++, index.metaNext = 0) {
        std::vector<Asset>& assets = index.assets[index.metaKind];
        for (; index.metaNext < (int)assets.size(); index.metaNext++) {
            Asset& asset = assets[index.metaNext];
            if (asset.metaKnown)
                continue;
            if (past(deadline))
                return false;
            if (asset.kind == A_MODEL) {
                if (!read_model_meta(index, vfs, asset, deadline))
                    return false;
                asset.textureStamp = texture_stamp(index, asset);
            } else if (asset.kind == A_TEXTURE)
                read_texture_meta(vfs, asset);
            else if (asset.kind == A_MATERIAL)
                read_material_meta(vfs, asset);
            else if (asset.kind == A_SOUND)
                read_sound_meta(vfs, asset);
            asset.metaKnown = true;
            index.metaRead = true;
        }
    }
    return true;
}

// A small folder: listed at once.
static void list_overlay(AssetIndex& index, const Vfs& vfs) {
    std::error_code error;
    for (const char* top : {"models", "particles", "textures", "material_instances", "sounds"}) {
        fs::path folder = vfs.overlay / top;
        if (vfs.overlay.empty() || !fs::is_directory(folder, error))
            continue;
        for (auto it = fs::recursive_directory_iterator(folder, error); !error && it != fs::end(it);
             it.increment(error)) {
            if (!it->is_regular_file(error))
                continue;
            std::string path = fs::relative(it->path(), vfs.overlay, error).generic_u8string();
            uint64_t time = (uint64_t)it->last_write_time(error).time_since_epoch().count();
            add_file(index, path, time, (uint64_t)it->file_size(error), true);
        }
    }
}
// Notes the map projects on the way (a walk of its own took 12 ms in one frame).
static bool walk_archives(AssetIndex& index, const Vfs& vfs, Deadline deadline) {
    for (int count = 0; index.walk != vfs.files.end(); ++index.walk, count++) {
        if (count % kWalkSlice == kWalkSlice - 1 && past(deadline))
            return false;
        const std::string& path = index.walk->first;
        const Vfs::Entry& entry = index.walk->second;
        add_file(index, path, ((uint64_t)entry.archive << 48) ^ entry.offset, entry.size, false);
        if (is_map_project(path))
            index.maps.push_back(
                {path.substr(9, path.size() - 9 - strlen(kProjectFile)), entry.archive, entry.offset, entry.size});
    }
    std::sort(index.maps.begin(), index.maps.end(),
              [](const MapSource& first, const MapSource& second) { return first.name < second.name; });
    return true;
}

const Asset* find_asset(const AssetIndex& index, AssetKind kind, const std::string& name) {
    auto found = index.byName[kind].find(name);
    return found == index.byName[kind].end() ? nullptr : &index.assets[kind][found->second];
}

// Assets from outside the game files (the prefab library's), sorted by name.
void set_assets(AssetIndex& index, AssetKind kind, std::vector<Asset> assets) {
    index.assets[kind] = std::move(assets);
    index.byName[kind].clear();
    index.folders[kind] = AssetFolder{};
    for (int assetIndex = 0; assetIndex < (int)index.assets[kind].size(); assetIndex++) {
        index.byName[kind].emplace(index.assets[kind][assetIndex].name, assetIndex);
        add_to_folders(index.folders[kind], index.assets[kind][assetIndex].name);
    }
}
void index_restart(AssetIndex& index) {
    AssetIndex fresh;
    fresh.cacheFile = index.cacheFile;
    fresh.cacheWriter = std::move(index.cacheWriter);
    fresh.cacheBytes = index.cacheBytes;
    index = std::move(fresh);
}

// Call every frame with that frame's deadline. Starts again by itself when the archives change.
bool index_step(AssetIndex& index, const Vfs& vfs, Deadline deadline) {
    if (index.stage != IX_START && index.vfsGeneration != vfs.generation)
        index_restart(index);
    if (index.stage == IX_DONE)
        return true;
    auto started = std::chrono::steady_clock::now();
    if (index.stage == IX_START) {
        if (index.cacheWriter)
            index.cacheWriter->wait();  // a refresh right after a save reads the whole file
        read_cache(index);
        index.vfsGeneration = vfs.generation;
        index.walk = vfs.files.begin();
        index.stage = IX_CACHE;
    }
    if (index.stage == IX_CACHE && parse_cache(index, deadline))
        index.stage = IX_ARCHIVES;
    if (index.stage == IX_ARCHIVES && walk_archives(index, vfs, deadline))
        index.stage = IX_OVERLAY;
    if (index.stage == IX_OVERLAY && !past(deadline)) {
        list_overlay(index, vfs);
        index.stage = IX_SORT;
    }
    while (index.stage == IX_SORT && !past(deadline))
        if (index.sortKind == kSortedKinds)
            index.stage = IX_METADATA;
        else if (finish_kind(index, deadline))
            index.sortKind++;
    if (index.stage == IX_METADATA && read_metadata(index, vfs, deadline)) {
        for (AssetKind kind : kSavedKinds)
            index.cached[kind].clear();
        index.materialTextures.clear();
        index.stage = index.metaRead && !index.cacheFile.empty() ? IX_SAVE : IX_DONE;
    }
    if (index.stage == IX_SAVE && save_cache(index, deadline))
        index.stage = IX_DONE;
    double sliceMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    index.buildMs += sliceMs;
    index.worstSliceMs = std::max(index.worstSliceMs, sliceMs);
    index.slices++;
    return index.stage == IX_DONE;
}

// Counts every string value of the map that is an asset's name. Prefabs stay 0: the Prefabs tab counts their
// linked copies.
void count_uses(const bc::Node& root, const AssetIndex& index, std::vector<int> uses[A_KIND_COUNT]) {
    for (int kind = 0; kind < A_KIND_COUNT; kind++)
        uses[kind].assign(index.assets[kind].size(), 0);
    std::vector<const bc::Node*> pending{&root};
    while (!pending.empty()) {
        const bc::Node* node = pending.back();
        pending.pop_back();
        for (const bc::Node& kid : node->kids)
            pending.push_back(&kid);
        if (node->kind() != bc::STRING || node->data.size() < 2)
            continue;
        const char* text = reinterpret_cast<const char*>(node->data.data());
        auto [first, last] = index.names.equal_range(std::string_view(text, strnlen(text, node->data.size())));
        for (auto found = first; found != last; ++found)
            uses[found->second.first][found->second.second]++;
    }
}
