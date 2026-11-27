#include "browser/map_uses.h"

// Change the number when the line format changes: a file with another first line is rebuilt.
static const char* kMapUsesHeader = "# Vostok Editor map uses 1";

std::set<std::string> placed_models(const bc::Node& project) {
    std::set<std::string> models;
    if (const bc::Node* visuals = project.child("render_visuals"))
        for (const bc::Node& object : visuals->kids)
            if (const bc::Node* name = object.child("model_name"); name && !name->text().empty())
                models.insert(name->text());
    return models;
}
// Where the project file lies in the archives and its size: a patched map moves.
uint64_t map_stamp(const MapSource& map) {
    return ((uint64_t)map.archive << 48) ^ (map.offset * 1099511628211ull) ^ map.size;
}
// A line per map: name, stamp in hex, its models joined by '|'.
std::string map_uses_text(const std::map<std::string, MapEntry>& entries) {
    std::string text = std::string(kMapUsesHeader) + "\n";
    for (const auto& [name, entry] : entries) {
        char stamp[24];
        snprintf(stamp, sizeof stamp, "%llx", (unsigned long long)entry.stamp);
        text.append(name).append("\t").append(stamp).append("\t");
        for (size_t model = 0; model < entry.models.size(); model++)
            text.append(model ? "|" : "").append(entry.models[model]);
        text.push_back('\n');
    }
    return text;
}
std::map<std::string, MapEntry> parse_map_uses(const std::string& text) {
    std::map<std::string, MapEntry> entries;
    std::istringstream lines(text);
    std::string line;
    if (!std::getline(lines, line) || line != kMapUsesHeader)
        return entries;
    while (std::getline(lines, line)) {
        size_t nameEnd = line.find('\t'), stampEnd = line.find('\t', nameEnd + 1);
        if (nameEnd == std::string::npos || stampEnd == std::string::npos)
            continue;
        MapEntry& entry = entries[line.substr(0, nameEnd)];
        entry.stamp = std::strtoull(line.substr(nameEnd + 1, stampEnd - nameEnd - 1).c_str(), nullptr, 16);
        for (size_t start = stampEnd + 1; start < line.size();) {
            size_t end = std::min(line.find('|', start), line.size());
            entry.models.push_back(line.substr(start, end - start));
            start = end + 1;
        }
    }
    return entries;
}

static std::string file_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    std::string text(in ? (size_t)in.tellg() : 0, '\0');
    in.seekg(0);
    in.read(text.data(), (std::streamsize)text.size());
    return text;
}
// Uses the thread's own archive handles (opened on first use); no models when the project is unreadable.
static MapEntry read_map(const MapSource& map, const std::vector<fs::path>& archives, std::vector<FILE*>& handles) {
    MapEntry entry;
    entry.stamp = map_stamp(map);
    if (map.archive < 0 || map.archive >= (int)archives.size())
        return entry;
    handles.resize(archives.size(), nullptr);
    FILE*& handle = handles[map.archive];
    if (!handle)
        handle = _wfopen(archives[map.archive].c_str(), L"rb");
    std::vector<uint8_t> bytes((size_t)map.size);
    if (!handle || _fseeki64(handle, (int64_t)map.offset, SEEK_SET) != 0 ||
        fread(bytes.data(), 1, bytes.size(), handle) != bytes.size())
        return entry;
    try {
        std::set<std::string> models = placed_models(bc::load(bytes));
        entry.models.assign(models.begin(), models.end());
    } catch (...) {
    }
    return entry;
}

// Waits for the thread to finish the map it is reading.
MapUseIndex::~MapUseIndex() {
    stop();
}
void MapUseIndex::start(uint64_t generation, std::vector<MapSource> maps, std::vector<fs::path> archives,
                        fs::path cacheFile) {
    stop();
    generation_ = generation;
    started_ = true;
    count_ = (int)maps.size();
    thread_ = std::thread(&MapUseIndex::run, this, std::move(maps), std::move(archives), std::move(cacheFile));
    SetThreadPriority(thread_.native_handle(), THREAD_PRIORITY_BELOW_NORMAL);  // the frame comes first
}
void MapUseIndex::stop() {
    stop_ = true;
    if (thread_.joinable())
        thread_.join();
    stop_ = false;
    ready_ = false;
    started_ = false;
    read_ = 0;
    count_ = 0;
    seconds_ = 0;
    maps_.clear();
    byModel_.clear();
}
bool MapUseIndex::started_for(uint64_t generation) const {
    return started_ && generation_ == generation;
}
bool MapUseIndex::ready() const {
    return ready_;
}
int MapUseIndex::maps_read() const {
    return read_;
}
int MapUseIndex::map_count() const {
    return count_;
}
double MapUseIndex::build_seconds() const {
    return ready_ ? seconds_ : 0;
}
std::vector<std::string> MapUseIndex::maps_placing(const std::string& model) const {
    std::vector<std::string> names;
    if (!ready_)
        return names;  // the thread still fills the maps: not even end() may be read yet
    auto found = byModel_.find(model);
    if (found != byModel_.end())
        for (int map : found->second)
            names.push_back(maps_[map]);
    return names;
}

// Takes each map's models from the cache file while its stamp matches, else reads its project.
void MapUseIndex::run(std::vector<MapSource> maps, std::vector<fs::path> archives, fs::path cacheFile) {
    auto started = std::chrono::steady_clock::now();
    std::map<std::string, MapEntry> cached = parse_map_uses(cacheFile.empty() ? "" : file_text(cacheFile));
    std::map<std::string, MapEntry> entries;
    std::vector<FILE*> handles;
    bool readAny = false;
    for (const MapSource& map : maps) {
        if (stop_)
            break;
        auto known = cached.find(map.name);
        bool fresh = known != cached.end() && known->second.stamp == map_stamp(map);
        entries[map.name] = fresh ? known->second : read_map(map, archives, handles);
        readAny |= !fresh;
        read_++;
    }
    for (FILE* handle : handles)
        if (handle)
            fclose(handle);
    if (stop_)
        return;
    for (const auto& [name, entry] : entries) {
        for (const std::string& model : entry.models)
            byModel_[model].push_back((int)maps_.size());
        maps_.push_back(name);
    }
    if (readAny && !cacheFile.empty()) {
        std::error_code ignored;
        fs::create_directories(cacheFile.parent_path(), ignored);
        std::string text = map_uses_text(entries);
        std::ofstream(cacheFile, std::ios::binary).write(text.data(), (std::streamsize)text.size());
    }
    seconds_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    ready_ = true;  // after the lookups are made: the frame reads them from then on
}
