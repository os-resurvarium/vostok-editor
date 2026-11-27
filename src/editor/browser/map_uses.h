// Which shipped maps place each model: built on a thread of its own, cached in cache\map_uses.tsv by each
// project's place in the archives so a later start reads only the changed projects. The frame only asks.
#pragma once
#include "core/common.h"

struct MapSource {
    std::string name;
    int archive = 0;
    uint64_t offset = 0, size = 0;
};

struct MapEntry {
    uint64_t stamp = 0;
    std::vector<std::string> models;
};

// The lookups answer only once ready().
class MapUseIndex {
public:
    MapUseIndex() = default;
    MapUseIndex(const MapUseIndex&) = delete;
    MapUseIndex& operator=(const MapUseIndex&) = delete;
    ~MapUseIndex();
    void start(uint64_t generation, std::vector<MapSource> maps, std::vector<fs::path> archives, fs::path cacheFile);
    void stop();
    bool started_for(uint64_t generation) const;
    bool ready() const;
    int maps_read() const;
    int map_count() const;
    double build_seconds() const;
    std::vector<std::string> maps_placing(const std::string& model) const;

private:
    void run(std::vector<MapSource> maps, std::vector<fs::path> archives, fs::path cacheFile);
    uint64_t generation_ = 0;
    bool started_ = false;
    std::thread thread_;
    std::atomic<bool> stop_{false}, ready_{false};
    std::atomic<int> read_{0};
    int count_ = 0;
    double seconds_ = 0;
    std::vector<std::string> maps_;
    std::unordered_map<std::string, std::vector<int>> byModel_;
};

std::set<std::string> placed_models(const bc::Node& project);
uint64_t map_stamp(const MapSource& map);
std::string map_uses_text(const std::map<std::string, MapEntry>& entries);
std::map<std::string, MapEntry> parse_map_uses(const std::string& text);
