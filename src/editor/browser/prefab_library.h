// The prefab library: <data>\prefabs\<catalog>\<name>.vprefab, its picture <name>.dds next to it, read into memory
// when the library opens.
#pragma once
#include "core/common.h"
#include "core/file_writer.h"
#include "project/prefab_format.h"

struct JVal;

// id: "catalog/name"; stamp: of its text (a changed prefab gets a new thumbnail key).
struct PrefabEntry {
    std::string id;
    Prefab prefab;
    fs::path file;
    uint64_t stamp = 0;
};

// folder: empty until opened; entries: sorted by id; revision: counts changes, so views know when to update;
// report: what the last opening found (unreadable files, the starter import).
struct PrefabLibrary {
    fs::path folder;
    std::vector<PrefabEntry> entries;
    unsigned revision = 0;
    std::string report;
    FileWriter writer;
};

bool library_open(PrefabLibrary& library, const fs::path& folder, const fs::path& starterFolder);
const PrefabEntry* find_prefab(const PrefabLibrary& library, const std::string& id);
std::string prefab_id(const std::string& catalog, const std::string& name);
std::string prefab_catalog(const std::string& id);
std::string prefab_name(const std::string& id);
std::string prefab_name_problem(const std::string& name);
fs::path prefab_picture(const fs::path& file);
bool library_save(PrefabLibrary& library, const std::string& id, const Prefab& prefab, std::string& error);
bool library_rename(PrefabLibrary& library, const std::string& from, const std::string& to, std::string& error);
bool library_delete(PrefabLibrary& library, const std::string& id, std::string& error);
Prefab starter_prefab(const JVal& item);
