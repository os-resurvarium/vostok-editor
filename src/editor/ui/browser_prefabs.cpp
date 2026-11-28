#include "ui/browser_prefabs.h"
#include "app/editor.h"
#include "browser/prefab_library.h"
#include "browser/thumbnails.h"
#include "project/edits.h"
#include "project/prefabs.h"
#include "project/project.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "ui/ui.h"
#include "ui/panel_titles.h"

// One asset per prefab ("catalog/name", shelf: its catalog), with the models its thumbnail shows.
void sync_prefab_assets(Editor& editor, Renderer& renderer, PrefabUi& prefabs) {
    PrefabLibrary* library = open_library(editor);
    AssetIndex& index = editor.assets;
    if (!library)
        return;
    auto stamp = [&] {
        return std::to_string(library->revision) + "/" + std::to_string(index.assets[A_PREFAB].size());
    };
    if (stamp() == prefabs.assetsFor)
        return;
    std::vector<Asset> assets;
    for (const PrefabEntry& entry : library->entries) {
        Asset asset;
        asset.kind = A_PREFAB;
        asset.name = entry.id;
        asset.lowerName = lower_text(entry.id);
        asset.file = entry.file.u8string();
        asset.group = "Prefabs";
        asset.shelf = prefab_catalog(entry.id);
        asset.lowerShelf = lower_text(asset.group + "/" + asset.shelf);
        asset.stamp = entry.stamp;
        asset.metaKnown = true;
        asset.objects = (int)entry.prefab.objects.size();
        asset.tags = entry.prefab.tags;
        prefab_ghost(entry.prefab, renderer.thumbs.prefabModels[entry.id]);
        assets.push_back(std::move(asset));
    }
    set_assets(index, A_PREFAB, std::move(assets));
    prefabs.assetsFor = stamp();
}
void count_prefab_uses(const Editor& editor, std::vector<int>& uses) {
    std::map<std::string, int> copies = linked_copy_counts(editor.project);
    const std::vector<Asset>& assets = editor.assets.assets[A_PREFAB];
    uses.assign(assets.size(), 0);
    for (size_t at = 0; at < assets.size(); at++) {
        auto found = copies.find(assets[at].name);
        uses[at] = found == copies.end() ? 0 : found->second;
    }
}
void prefab_activate(Editor& editor, Renderer&, const Asset& asset) {
    start_place_prefab(editor.tools, asset.name, editor.tools.placeLinked);
    editor.log.status =
        "click in the 3D view to place " + asset.name + (editor.tools.placeLinked ? " as a linked copy" : " as a copy");
}
static void open_editing(PrefabUi& state, const PrefabEntry& entry) {
    show_window(state.open, kPrefabWindowId);
    state.editing = entry.id;
    state.name = prefab_name(entry.id);
    state.catalog = prefab_catalog(entry.id);
    state.tags.clear();
    for (const std::string& tag : entry.prefab.tags)
        state.tags += (state.tags.empty() ? "" : ", ") + tag;
    state.author = entry.prefab.author;
    state.description = entry.prefab.description;
}
static void open_saving(Editor& editor, PrefabUi& state) {
    std::string model = object_model(obj(editor.project, editor.sel.list, editor.sel.index));
    show_window(state.open, kPrefabWindowId);
    state.editing.clear();
    state.name = model.empty() ? "prefab" : model.substr(model.rfind('/') + 1);
    state.tags.clear();
    state.description.clear();
}
void prefab_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset) {
    const PrefabEntry* entry = find_prefab(editor.prefabs, asset.name);
    if (!entry)
        return;
    const Prefab& prefab = entry->prefab;
    if (!prefab.description.empty())
        ImGui::TextWrapped("%s", prefab.description.c_str());
    ImGui::TextDisabled("by %s, revision %d", prefab.author.empty() ? "?" : prefab.author.c_str(), prefab.revision);
    for (const std::string& tag : prefab.tags) {
        ImGui::SameLine();
        ImGui::TextDisabled("[%s]", tag.c_str());
    }
    theme::section_header("Place");
    if (ImGui::RadioButton("Linked copy", editor.tools.placeLinked))
        editor.tools.placeLinked = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("Copy", !editor.tools.placeLinked))
        editor.tools.placeLinked = false;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("A linked copy follows the prefab when it is saved again; a copy is plain objects");
    if (ImGui::Button("Place with mouse"))
        prefab_activate(editor, renderer, asset);
    ImGui::TextDisabled("or drag the tile into the 3D view (Alt: aligned)");
    theme::section_header("Prefab");
    if (ImGui::Button("Edit metadata..."))
        open_editing(ui.browser.prefabs, *entry);
    ImGui::SameLine();
    if (ImGui::Button("Delete..."))
        ui.browser.prefabs.confirmDelete = asset.name;
    const std::vector<int>& uses = ui.browser.uses[A_PREFAB];
    size_t at = (size_t)(&asset - editor.assets.assets[A_PREFAB].data());
    int count = at < uses.size() ? uses[at] : 0;
    ImGui::TextDisabled("%d linked copies in this map", count);
    if (!count || !ImGui::Button("Select them"))
        return;
    std::vector<Sel> copies;
    for (const auto& [instance, objects] : linked_copies(editor.project, asset.name))
        for (const CopyObject& object : objects)
            copies.push_back(object.at);
    select_set(editor, copies);
}
void prefab_menu(Editor& editor, Renderer&, BrowserUi& browser, const Asset& asset) {
    if (ImGui::MenuItem("Place linked"))
        start_place_prefab(editor.tools, asset.name, true);
    if (ImGui::MenuItem("Place as copy"))
        start_place_prefab(editor.tools, asset.name, false);
    const PrefabEntry* entry = find_prefab(editor.prefabs, asset.name);
    if (ImGui::MenuItem("Edit metadata...", nullptr, false, entry != nullptr))
        open_editing(browser.prefabs, *entry);
    if (ImGui::MenuItem("Delete prefab..."))
        browser.prefabs.confirmDelete = asset.name;
}

void prefab_selection_menu(Editor& editor, Renderer& renderer, UiState& ui) {
    if (!ImGui::BeginMenu("Prefabs"))
        return;
    bool linked = selection_linked(editor);
    if (ImGui::MenuItem("Save selection as prefab...", nullptr, false, editor.project.loaded && editor.sel.valid()))
        open_saving(editor, ui.browser.prefabs);
    if (ImGui::MenuItem("Apply changes to prefab", nullptr, false, linked))
        apply_to_prefab(editor, renderer, sel_list(editor));
    if (ImGui::MenuItem("Unlink prefab", nullptr, false, linked))
        unlink_prefab(editor, sel_list(editor));
    if (ImGui::MenuItem("Update linked copies", nullptr, false, editor.project.loaded))
        update_out_of_date(editor, renderer);
    ImGui::EndMenu();
}

static PrefabMeta typed_meta(const PrefabUi& state) {
    PrefabMeta meta{state.name, state.catalog, state.author, state.description, {}};
    std::istringstream tags(state.tags);
    for (std::string tag; std::getline(tags, tag, ',');) {
        size_t first = tag.find_first_not_of(' ');
        if (first != std::string::npos)
            meta.tags.push_back(tag.substr(first, tag.find_last_not_of(' ') - first + 1));
    }
    return meta;
}
static void catalog_field(const Editor& editor, PrefabUi& state) {
    ImGui::InputText("catalog", &state.catalog);
    ImGui::SameLine();
    if (!ImGui::BeginCombo("##catalogs", "", ImGuiComboFlags_NoPreview))
        return;
    std::set<std::string> catalogs;
    for (const PrefabEntry& entry : editor.prefabs.entries)
        catalogs.insert(prefab_catalog(entry.id));
    for (const std::string& catalog : catalogs)
        if (ImGui::Selectable(catalog.c_str(), catalog == state.catalog))
            state.catalog = catalog;
    ImGui::EndCombo();
}
static void prefab_form(Editor& editor, Renderer& renderer, PrefabUi& state) {
    if (state.editing.empty())
        ImGui::TextDisabled("the selection: %d objects, with their collision and anomaly parts",
                            (int)editor.selSet.size());
    ImGui::InputText("name", &state.name);
    catalog_field(editor, state);
    ImGui::InputTextWithHint("tags", "separated by commas", &state.tags);
    ImGui::InputText("author", &state.author);
    ImGui::InputTextMultiline("description", &state.description, {0, ImGui::GetTextLineHeight() * 4});
    PrefabMeta meta = typed_meta(state);
    std::string problem = prefab_name_problem(meta.catalog);
    problem = problem.empty() ? prefab_name_problem(meta.name) : problem;
    std::string id = prefab_id(meta.catalog, meta.name);
    bool taken = find_prefab(editor.prefabs, id) && id != state.editing;
    if (!problem.empty() || (taken && !state.editing.empty()))
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "%s",
                           problem.empty() ? ("a prefab " + id + " exists").c_str() : problem.c_str());
    else if (taken)
        theme::warning("replaces the prefab %s: its linked copies in this map follow", id.c_str());
    ImGui::BeginDisabled(!problem.empty() || (taken && !state.editing.empty()));
    if (ImGui::Button(state.editing.empty() ? "Save" : "Apply")) {
        bool done = state.editing.empty() ? save_prefab(editor, renderer, sel_list(editor), meta)
                                          : edit_prefab_metadata(editor, state.editing, meta);
        state.open = !done;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
        state.open = false;
}
static void delete_question(Editor& editor, PrefabUi& state) {
    if (state.confirmDelete.empty())
        return;
    if (!ImGui::IsPopupOpen("Delete prefab?"))
        ImGui::OpenPopup("Delete prefab?");
    if (!ImGui::BeginPopupModal("Delete prefab?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::Text("Delete the prefab %s (its file and picture)?", state.confirmDelete.c_str());
    if (int copies = linked_copy_counts(editor.project)[state.confirmDelete])
        ImGui::TextDisabled("Its %d linked copies in this map stay as they are.", copies);
    bool close = false;
    if (ImGui::Button("Delete")) {
        std::string error;
        editor.log.status = library_delete(editor.prefabs, state.confirmDelete, error)
                                ? "deleted the prefab " + state.confirmDelete
                                : error;
        close = true;
    }
    ImGui::SameLine();
    close |= ImGui::Button("Cancel");
    if (close) {
        state.confirmDelete.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
void ui_prefab_window(Editor& editor, Renderer& renderer, UiState& ui) {
    PrefabUi& state = ui.browser.prefabs;
    delete_question(editor, state);
    if (!state.open)
        return;
    std::string title = std::string(state.editing.empty() ? "Save as prefab" : "Prefab metadata") + kPrefabWindowId;
    if (ImGui::Begin(title.c_str(), &state.open, ImGuiWindowFlags_AlwaysAutoResize))
        prefab_form(editor, renderer, state);
    ImGui::End();
}
