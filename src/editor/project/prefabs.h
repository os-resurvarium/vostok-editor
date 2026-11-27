#pragma once
#include "core/common.h"
#include "project/prefab_links.h"

struct PrefabLibrary;
struct ModelPlacement;

// name and catalog: the prefab file's name and folder.
struct PrefabMeta {
    std::string name, catalog, author, description;
    std::vector<std::string> tags;
};

PrefabLibrary* open_library(Editor& editor);
std::vector<Sel> with_companions(Editor& editor, const std::vector<Sel>& objects);
bool save_prefab(Editor& editor, Renderer& renderer, const std::vector<Sel>& selection, const PrefabMeta& meta);
int place_prefab(Editor& editor, Renderer& renderer, const std::string& id, const PrefabFrame& frame, bool linked,
                 const std::string& commandName);
bool edit_prefab_metadata(Editor& editor, const std::string& id, const PrefabMeta& meta);
bool apply_to_prefab(Editor& editor, Renderer& renderer, const std::vector<Sel>& selection);
int unlink_prefab(Editor& editor, const std::vector<Sel>& selection);
int update_out_of_date(Editor& editor, Renderer& renderer);
std::string prefab_link_report(Editor& editor);
std::map<std::string, int> linked_copy_counts(const Project& project);
bool selection_linked(const Editor& editor);
void prefab_ghost(const Prefab& prefab, std::vector<ModelPlacement>& parts);
