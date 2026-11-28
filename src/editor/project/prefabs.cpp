#include "project/prefabs.h"
#include "app/commands.h"
#include "app/editor.h"
#include "browser/prefab_library.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "project/editor_data.h"
#include "project/editor_groups.h"
#include "project/edits.h"
#include "project/project.h"
#include "render/models.h"
#include "tools/edit_tools.h"

PrefabLibrary* open_library(Editor& editor) {
    if (editor.settings.wsOpen < 0)
        return nullptr;
    fs::path folder = ws_data(editor.settings, editor.settings.workspaces[editor.settings.wsOpen]) / "prefabs";
    fs::path starter = editor.settings.root / "tools" / "data" / "prefabs";
    if (library_open(editor.prefabs, folder, starter) && !editor.prefabs.report.empty())
        logln(editor.log, "prefabs: " + editor.prefabs.report);
    return &editor.prefabs;
}
static std::function<CollisionKinds(const std::string&)> kinds_lookup(const Vfs& vfs) {
    return [&vfs](const std::string& model) {
        return model_collision_kinds(vfs, model);
    };
}
static std::map<int, std::vector<int>> pairs_of(const Project& project, const std::vector<Sel>& objects) {
    std::vector<int> visuals;
    for (const Sel& object : objects)
        if (object.list == L_VISUAL)
            visuals.push_back(object.index);
    return paired_collisions(project, visuals);
}
// Walker collision stops players; plain collision stops bullets and objects.
static bool walker_collision(const bc::Node* collision) {
    return gets(collision, "model_name").find(".model/walker_collision") != std::string::npos;
}
static CollisionKinds paired_kinds(const Project& project, const std::vector<int>& pairs) {
    CollisionKinds kinds;
    for (int index : pairs)
        (walker_collision(obj(project, L_COLLISION, index)) ? kinds.walker : kinds.collision) = true;
    return kinds;
}
// As Duplicate treats them: whole anomaly spots; collision paired with a mesh is left out (the mesh names its kinds).
std::vector<Sel> with_companions(Editor& editor, const std::vector<Sel>& objects) {
    std::set<long long> chosen;
    std::vector<Sel> result;
    auto add = [&](const Sel& object) {
        if (obj(editor.project, object.list, object.index) && chosen.insert(sel_key(object.list, object.index)).second)
            result.push_back(object);
    };
    for (const Sel& object : objects)
        add(object);
    Anomalies anomalies;
    anom_scan(editor.project, anomalies);
    for (const AnomSpot& spot : anomalies.spots)
        if (std::any_of(spot.parts.begin(), spot.parts.end(),
                        [&](const AnomRef& part) { return chosen.count(sel_key(part.list, part.index)) > 0; }))
            for (const AnomRef& part : spot.parts)
                add({part.list, part.index});
    std::set<long long> paired;
    for (const auto& [visual, pairs] : pairs_of(editor.project, result))
        for (int index : pairs)
            paired.insert(sel_key(L_COLLISION, index));
    result.erase(
        std::remove_if(result.begin(), result.end(),
                       [&](const Sel& object) { return paired.count(sel_key(object.list, object.index)) > 0; }),
        result.end());
    return result;
}
static std::vector<std::pair<XMFLOAT3, XMFLOAT3>> bounds_of(Project& project, const std::vector<Sel>& objects) {
    std::vector<std::pair<XMFLOAT3, XMFLOAT3>> boxes;
    for (const Sel& object : objects) {
        float position[3];
        if (const Inst* inst = inst_of(project, object.list, object.index))
            boxes.push_back({inst->wmin, inst->wmax});
        else if (getv(obj(project, object.list, object.index), "position", position))
            boxes.push_back({{position[0], position[1], position[2]}, {position[0], position[1], position[2]}});
    }
    return boxes;
}

static std::vector<PrefabLink> map_links(const Project& project) {
    std::vector<PrefabLink> links;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(project, list))
            for (const bc::Node& object : objects->kids)
                if (PrefabLink link = read_link(&object); !link.prefab.empty())
                    links.push_back(std::move(link));
    return links;
}

// Objects of the source copy keep their keys (an apply); the others get new keys after the old prefab's highest.
// The old prefab's objects keep their order (its anchor stays first). keys: each object's key, in the order of objects.
static Prefab build_prefab(const Project& project, const std::vector<Sel>& objects, const PrefabFrame& frame,
                           const Prefab& old, const PrefabLink& source, const std::map<int, std::vector<int>>& pairs,
                           std::vector<std::string>& keys) {
    std::map<std::string, size_t> oldOrder;
    int nextKey = 1;
    for (const PrefabObject& object : old.objects) {
        oldOrder.emplace(object.key, oldOrder.size());
        nextKey = std::max(nextKey, atoi(object.key.c_str()) + 1);
    }
    Prefab prefab;
    for (const Sel& object : objects) {
        const bc::Node* node = obj(project, object.list, object.index);
        PrefabLink link = read_link(node);
        bool keep = !source.prefab.empty() && link.prefab == source.prefab && link.instance == source.instance &&
                    oldOrder.count(link.key) && std::find(keys.begin(), keys.end(), link.key) == keys.end();
        PrefabObject saved;
        saved.key = keep ? link.key : std::to_string(nextKey++);
        saved.list = object.list;
        auto paired = object.list == L_VISUAL ? pairs.find(object.index) : pairs.end();
        saved.collision = paired != pairs.end() ? paired_kinds(project, paired->second) : CollisionKinds{};
        saved.node = *node;
        strip_editor_fields(saved.node);
        write_transform(saved.node, frame_remove(frame, read_transform(*node)));
        keys.push_back(saved.key);
        prefab.objects.push_back(std::move(saved));
    }
    auto rank = [&](const PrefabObject& object) {
        auto found = oldOrder.find(object.key);
        return found != oldOrder.end() ? (long long)found->second
                                       : (long long)oldOrder.size() + atoi(object.key.c_str());
    };
    std::stable_sort(prefab.objects.begin(), prefab.objects.end(),
                     [&](const PrefabObject& first, const PrefabObject& second) { return rank(first) < rank(second); });
    return prefab;
}
static void link_source(Project& project, const std::vector<Sel>& objects, const std::vector<std::string>& keys,
                        const std::map<int, std::vector<int>>& pairs, PrefabLink link) {
    for (size_t at = 0; at < objects.size(); at++) {
        link.key = keys[at];
        write_link(*obj(project, objects[at].list, objects[at].index), link);
        auto paired = objects[at].list == L_VISUAL ? pairs.find(objects[at].index) : pairs.end();
        if (paired == pairs.end())
            continue;
        for (int index : paired->second) {
            bc::Node* collision = obj(project, L_COLLISION, index);
            PrefabLink pairLink = link;
            pairLink.key = keys[at] + (walker_collision(collision) ? "/walker_collision" : "/collision");
            write_link(*collision, pairLink);
        }
    }
}

// Collected before anything changes, so the copies' objects keep their indices meanwhile. linked: every object of
// the copies (they get the new revision).
struct CopyChanges {
    std::vector<std::pair<Sel, bc::Node>> changed;
    std::vector<std::pair<int, bc::Node>> added;
    std::vector<Sel> removed, linked;
    int revision = 0, copies = 0;
};

// framesFrom: the prefab version the copy was placed from, to read its frame.
static void collect_changes(Editor& editor, const PrefabLink& copy, const std::vector<CopyObject>& objects,
                            const Prefab& framesFrom, const Prefab& target, CopyChanges& changes) {
    PrefabFrame frame = copy_frame(framesFrom, objects);
    std::vector<PlacedObject> expected = expand_prefab(target, frame, editor.project, kinds_lookup(editor.vfs));
    CopyDiff diff = diff_copy(expected, objects);
    std::string group = read_editor_text(objects[0].node, kGroupField);
    std::string layer = read_editor_text(objects[0].node, kLayerField);
    PrefabLink link = copy;
    for (const auto& [at, index] : diff.changed) {
        bc::Node node = merged_object(*obj(editor.project, at.list, at.index), expected[index].node);
        link.key = expected[index].key;
        write_link(node, link);
        changes.changed.push_back({at, std::move(node)});
    }
    for (int index : diff.added) {
        bc::Node node = expected[index].node;
        fresh_guid(node);
        write_editor_text(node, kGroupField, group);
        write_editor_text(node, kLayerField, layer);
        link.key = expected[index].key;
        write_link(node, link);
        changes.added.push_back({expected[index].list, std::move(node)});
    }
    changes.removed.insert(changes.removed.end(), diff.removed.begin(), diff.removed.end());
    for (const CopyObject& object : objects)
        changes.linked.push_back(object.at);
    changes.copies += !diff.empty();
}
// Removed objects are erased from the back of each list, so the indices still to erase stay valid.
static void make_changes(Project& project, CopyChanges& changes) {
    for (auto& [at, node] : changes.changed)
        *obj(project, at.list, at.index) = std::move(node);
    for (const Sel& at : changes.linked)
        write_editor_number(*obj(project, at.list, at.index), kPrefabRevisionField, changes.revision);
    for (auto& [list, node] : changes.added)
        if (bc::Node* objects = list_node(project, list))
            objects->kids.push_back(std::move(node));
    std::sort(changes.removed.begin(), changes.removed.end(), [](const Sel& first, const Sel& second) {
        return first.list != second.list ? first.list < second.list : first.index > second.index;
    });
    for (const Sel& at : changes.removed) {
        bc::Node* objects = list_node(project, at.list);
        objects->kids.erase(objects->kids.begin() + at.index);
    }
}
// Inside the caller's command; each copy keeps its own frame. Returns how many copies changed.
static int update_copies(Editor& editor, Renderer& renderer, const std::string& id, const Prefab& framesFrom,
                         const Prefab& target) {
    CopyChanges changes;
    changes.revision = target.revision;
    for (const auto& [instance, objects] : linked_copies(editor.project, id))
        collect_changes(editor, {id, instance, "", target.revision}, objects, framesFrom, target, changes);
    make_changes(editor.project, changes);
    rebuild(editor, renderer);
    if (!changes.removed.empty())
        select_only(editor, {});  // indices moved
    return changes.copies;
}

// One command. A copy of it among the objects (source) gives the frame and keeps its keys (an apply); otherwise the
// pivot is the objects' ground centre. meta null: keep the old prefab's.
static bool store_prefab(Editor& editor, Renderer& renderer, const std::string& id, const std::vector<Sel>& objects,
                         const PrefabLink& source, const PrefabMeta* meta) {
    PrefabLibrary* library = open_library(editor);
    const PrefabEntry* oldEntry = library ? find_prefab(*library, id) : nullptr;
    Prefab old = oldEntry ? oldEntry->prefab : Prefab{};
    std::map<int, std::vector<CopyObject>> copies = linked_copies(editor.project, id);
    const float level[3] = {0, 0, 0};
    PrefabFrame frame = frame_at(ground_centre(bounds_of(editor.project, objects)), level, 1);
    if (oldEntry && !source.prefab.empty())
        frame = copy_frame(old, copies[source.instance]);
    std::vector<std::string> keys;
    std::map<int, std::vector<int>> pairs = pairs_of(editor.project, objects);
    Prefab prefab = build_prefab(editor.project, objects, frame, old, source, pairs, keys);
    prefab.revision = oldEntry ? old.revision + 1 : 1;
    prefab.author = meta ? meta->author : old.author;
    prefab.description = meta ? meta->description : old.description;
    prefab.tags = meta ? meta->tags : old.tags;
    std::string error = library ? "" : "open a game folder first";
    if (!library || !library_save(*library, id, prefab, error)) {
        report_error(editor.log, "Prefab not saved: " + error);
        return false;
    }
    editor.log.status = "saved prefab " + id + ": " + std::to_string(prefab.objects.size()) + " objects";
    if (!oldEntry || copies.empty())
        return true;
    begin_command(editor.project,
                  (source.prefab.empty() ? "Update linked copies of " : "Apply changes to prefab ") + prefab_name(id));
    if (!source.prefab.empty())
        link_source(editor.project, objects, keys, pairs, {id, source.instance, "", old.revision});
    int changed = update_copies(editor, renderer, id, old, prefab);
    editor.log.status +=
        ", " + std::to_string(changed) + " of " + std::to_string(copies.size()) + " linked copies in this map updated";
    return true;
}

bool save_prefab(Editor& editor, Renderer& renderer, const std::vector<Sel>& selection, const PrefabMeta& meta) {
    std::string problem = prefab_name_problem(meta.catalog);
    if (problem.empty())
        problem = prefab_name_problem(meta.name);
    std::vector<Sel> objects = with_companions(editor, selection);
    if (!problem.empty() || objects.empty()) {
        editor.log.status = "prefab not saved: " + (problem.empty() ? std::string("nothing selected") : problem);
        return false;
    }
    std::string id = prefab_id(meta.catalog, meta.name);
    PrefabLink source;
    for (const Sel& object : objects)
        if (PrefabLink link = read_link(obj(editor.project, object.list, object.index)); link.prefab == id) {
            source = link;
            break;
        }
    return store_prefab(editor, renderer, id, objects, source, &meta);
}
int place_prefab(Editor& editor, Renderer& renderer, const std::string& id, const PrefabFrame& frame, bool linked,
                 const std::string& commandName) {
    PrefabLibrary* library = open_library(editor);
    const PrefabEntry* entry = library ? find_prefab(*library, id) : nullptr;
    if (!entry || !editor.project.loaded) {
        editor.log.status = "no prefab " + id;
        return 0;
    }
    std::vector<PlacedObject> placed = expand_prefab(entry->prefab, frame, editor.project, kinds_lookup(editor.vfs));
    begin_command(editor.project, commandName + " " + prefab_name(id));
    std::string group = free_group_name(editor.project, prefab_name(id));
    PrefabLink link{id, next_instance(editor.project), "", entry->prefab.revision};
    std::vector<Sel> added;
    // shortcut: placed objects keep their full_name (as Duplicate does), so two copies of an anomaly spot share its
    // names and links; give each copy its own spot folder when anomaly prefabs are used in real maps.
    for (PlacedObject& object : placed) {
        bc::Node* objects = list_node(editor.project, object.list);
        if (!objects)
            continue;
        fresh_guid(object.node);
        write_editor_text(object.node, kGroupField, group);
        link.key = object.key;
        if (linked)
            write_link(object.node, link);
        objects->kids.push_back(std::move(object.node));
        added.push_back({object.list, (int)objects->kids.size() - 1});
    }
    rebuild(editor, renderer);
    select_set(editor, added);
    editor.log.status = "placed " + id + (linked ? " as linked copy " + std::to_string(link.instance) : " as a copy") +
                        ": " + std::to_string(added.size()) + " of " + std::to_string(placed.size()) + " objects";
    return (int)added.size();
}
// The revision stays: the objects did not change.
bool edit_prefab_metadata(Editor& editor, const std::string& id, const PrefabMeta& meta) {
    PrefabLibrary* library = open_library(editor);
    const PrefabEntry* entry = library ? find_prefab(*library, id) : nullptr;
    if (!entry) {
        editor.log.status = "no prefab " + id;
        return false;
    }
    Prefab prefab = entry->prefab;
    prefab.author = meta.author;
    prefab.description = meta.description;
    prefab.tags = meta.tags;
    std::string renamed = prefab_id(meta.catalog, meta.name), error;
    bool saved =
        library_save(*library, id, prefab, error) && (renamed == id || library_rename(*library, id, renamed, error));
    if (saved)
        editor.log.status = "prefab " + renamed + " saved";
    else
        report_error(editor.log, "Prefab not changed: " + error);
    if (!saved || renamed == id)
        return saved;
    std::vector<Sel> linked;
    for (const auto& [instance, objects] : linked_copies(editor.project, id))
        for (const CopyObject& object : objects)
            linked.push_back(object.at);
    edit_objects(editor, "Rename prefab", linked,
                 [&renamed](bc::Node& object) { write_editor_text(object, kPrefabField, renamed); });
    return true;
}
// The copy of the first linked object in the selection, with the plain objects in its group, becomes the prefab.
bool apply_to_prefab(Editor& editor, Renderer& renderer, const std::vector<Sel>& selection) {
    PrefabLink source;
    for (const Sel& object : selection)
        if (source.prefab.empty())
            source = read_link(obj(editor.project, object.list, object.index));
    PrefabLibrary* library = open_library(editor);
    if (source.prefab.empty() || !library || !find_prefab(*library, source.prefab)) {
        editor.log.status = source.prefab.empty() ? "no linked prefab copy selected"
                                                  : "the prefab " + source.prefab +
                                                        " is missing: Save selection as prefab makes it again";
        return false;
    }
    std::vector<Sel> objects;
    std::string group;
    std::vector<CopyObject> copy = linked_copies(editor.project, source.prefab)[source.instance];
    for (const CopyObject& object : copy) {
        objects.push_back(object.at);
        if (group.empty())
            group = read_editor_text(object.node, kGroupField);
    }
    for (const Sel& member : group_members(editor.project, group))
        if (read_link(obj(editor.project, member.list, member.index)).prefab.empty())
            objects.push_back(member);
    return store_prefab(editor, renderer, source.prefab, with_companions(editor, objects), source, nullptr);
}
int unlink_prefab(Editor& editor, const std::vector<Sel>& selection) {
    std::set<std::pair<std::string, int>> copies;
    for (const Sel& object : selection)
        if (PrefabLink link = read_link(obj(editor.project, object.list, object.index)); !link.prefab.empty())
            copies.insert({link.prefab, link.instance});
    std::vector<Sel> objects;
    for (const auto& [id, instance] : copies) {
        std::vector<CopyObject> copy = linked_copies(editor.project, id)[instance];
        for (const CopyObject& object : copy)
            objects.push_back(object.at);
    }
    if (!edit_objects(editor, "Unlink prefab", objects, remove_link)) {
        editor.log.status = "no linked prefab copy selected";
        return 0;
    }
    editor.log.status =
        "unlinked " + std::to_string(copies.size()) + " prefab copies (" + std::to_string(objects.size()) + " objects)";
    return (int)copies.size();
}
int update_out_of_date(Editor& editor, Renderer& renderer) {
    PrefabLibrary* library = open_library(editor);
    std::set<std::string> stale;
    for (const PrefabLink& link : map_links(editor.project)) {
        const PrefabEntry* entry = library ? find_prefab(*library, link.prefab) : nullptr;
        if (entry && link.revision != entry->prefab.revision)
            stale.insert(link.prefab);
    }
    if (stale.empty()) {
        editor.log.status = "every linked prefab copy is up to date";
        return 0;
    }
    begin_command(editor.project, "Update linked copies");
    int changed = 0;
    for (const std::string& id : stale) {
        const Prefab& prefab = find_prefab(*library, id)->prefab;
        changed += update_copies(editor, renderer, id, prefab, prefab);
    }
    editor.log.status = "linked prefab copies up to date (" + std::to_string(changed) + " changed)";
    return changed;
}

std::map<std::string, int> linked_copy_counts(const Project& project) {
    std::set<std::pair<std::string, int>> copies;
    for (const PrefabLink& link : map_links(project))
        copies.insert({link.prefab, link.instance});
    std::map<std::string, int> counts;
    for (const auto& copy : copies)
        counts[copy.first]++;
    return counts;
}
// Nothing is changed or deleted: the objects stay as saved.
std::string prefab_link_report(Editor& editor) {
    std::vector<PrefabLink> links = map_links(editor.project);
    if (links.empty())
        return "";
    PrefabLibrary* library = open_library(editor);
    std::map<std::string, std::set<int>> missing, stale;
    for (const PrefabLink& link : links) {
        const PrefabEntry* entry = library ? find_prefab(*library, link.prefab) : nullptr;
        if (!entry)
            missing[link.prefab].insert(link.instance);
        else if (link.revision != entry->prefab.revision)
            stale[link.prefab].insert(link.instance);
    }
    std::string report;
    for (const auto& [id, instances] : missing)
        report += "; " + id + ": the prefab file is missing, its " + std::to_string(instances.size()) +
                  " linked copies stay as they are";
    for (const auto& [id, instances] : stale)
        report += "; " + id + ": " + std::to_string(instances.size()) +
                  " linked copies placed from an older version (Edit > Prefabs > Update linked copies)";
    return report.empty() ? "" : "prefabs: " + report.substr(2);
}
bool selection_linked(const Editor& editor) {
    return std::any_of(editor.selSet.begin(), editor.selSet.end(), [&](const Sel& object) {
        return !read_link(obj(editor.project, object.list, object.index)).prefab.empty();
    });
}
void prefab_ghost(const Prefab& prefab, std::vector<ModelPlacement>& parts) {
    parts.clear();
    for (const PrefabObject& object : prefab.objects) {
        std::string model = object_model(&object.node);
        if (object.list != L_VISUAL || model.empty())
            continue;
        parts.push_back({model, {}});
        XMStoreFloat4x4(&parts.back().world, world_of(&object.node));
    }
}
