// No ImGui here, so the unit tests build trees too.
#include "ui/outliner.h"
#include "project/project.h"
#include "render/models.h"
#include "tools/picking.h"

const char* const kObjectKindWord[OK_COUNT] = {"visual",  "client", "sound", "light",
                                               "anomaly", "spawn",  "zone",  "collision"};

ObjectKind object_kind(const Inst& inst) {
    switch (inst.list) {
        case L_VISUAL:
            return OK_VISUAL;
        case L_COLLISION:
            return OK_COLLISION;
        case L_RESPAWN:
            return OK_SPAWN;
        case L_ZONE:
            return OK_ZONE;
        default:
            break;
    }
    if (inst.type.find("sound") != std::string::npos)
        return OK_SOUND;
    if (inst.type.find("light") != std::string::npos)
        return OK_LIGHT;
    if (inst.type.find("anomal") != std::string::npos)
        return OK_ANOMALY;
    return OK_CLIENT;
}
// 0 for other objects and for meshes whose model is not loaded.
long long object_triangles(const Inst& inst) {
    return inst.model ? (long long)inst.model->indices.size() / 3 : 0;
}

// Row vectors, depth 0..1: inside unless one frustum plane has all eight corners outside.
bool box_in_view(const XMFLOAT4X4& viewProj, XMFLOAT3 boxMin, XMFLOAT3 boxMax) {
    XMMATRIX matrix = XMLoadFloat4x4(&viewProj);
    int outside[6] = {};
    for (int corner = 0; corner < 8; corner++) {
        XMVECTOR point = XMVectorSet(corner & 1 ? boxMax.x : boxMin.x, corner & 2 ? boxMax.y : boxMin.y,
                                     corner & 4 ? boxMax.z : boxMin.z, 1);
        XMFLOAT4 clip;
        XMStoreFloat4(&clip, XMVector4Transform(point, matrix));
        outside[0] += clip.x < -clip.w;
        outside[1] += clip.x > clip.w;
        outside[2] += clip.y < -clip.w;
        outside[3] += clip.y > clip.w;
        outside[4] += clip.z < 0;
        outside[5] += clip.z > clip.w;
    }
    return std::none_of(std::begin(outside), std::end(outside), [](int count) { return count == 8; });
}

// Either one a beginning of the other: t:light, t:anomal.
static bool kind_matches(ObjectKind kind, const std::string& value) {
    std::string word = kObjectKindWord[kind];
    return word.compare(0, value.size(), value) == 0 || value.compare(0, word.size(), word) == 0;
}
// The Outliner knows t:, in: and tri; other filter keys of the browser's syntax match nothing here.
static bool term_matches(const SearchTerm& term, const Inst& inst, const std::string& name, const std::string& type) {
    bool result = false;
    switch (term.op) {
        case SearchTerm::CONTAINS:
            result = name.find(term.text) != std::string::npos || type.find(term.text) != std::string::npos;
            break;
        case SearchTerm::PATTERN:
            result =
                pattern_matches(term.text.c_str(), name.c_str()) || pattern_matches(term.text.c_str(), type.c_str());
            break;
        case SearchTerm::IS:
            result = (term.key == "t" && kind_matches(object_kind(inst), term.text)) ||
                     (term.key == "in" && name.compare(0, term.text.size(), term.text) == 0);
            break;
        default: {
            if (term.key != "tri" || inst.list != L_VISUAL)
                return false;
            double number = (double)object_triangles(inst);
            result = term.op == SearchTerm::LESS            ? number < term.number
                     : term.op == SearchTerm::LESS_EQUAL    ? number <= term.number
                     : term.op == SearchTerm::GREATER       ? number > term.number
                     : term.op == SearchTerm::GREATER_EQUAL ? number >= term.number
                                                            : number == term.number;
        }
    }
    return result != term.negate;
}
bool outliner_matches(const OutlinerFilter& filter, const Inst& inst) {
    if (filter.kinds && !(filter.kinds & (1u << object_kind(inst))))
        return false;
    if (filter.inView) {
        float distance = XMVectorGetX(XMVector3Length(XMLoadFloat3(&inst.pos) - XMLoadFloat3(&filter.camPos)));
        if (inst.hidden || !box_in_view(filter.viewProj, inst.wmin, inst.wmax) ||
            (inst.list != L_VISUAL && distance > kMarkerDist))
            return false;
    }
    if (filter.query.groups.empty())
        return true;
    std::string name = lower_text(inst.label);
    std::string type = lower_text(inst.type);
    for (const std::vector<SearchTerm>& group : filter.query.groups)
        if (std::none_of(group.begin(), group.end(),
                         [&](const SearchTerm& term) { return term_matches(term, inst, name, type); }))
            return false;
    return true;
}

std::string outliner_key(int list, const std::string& layer, const std::string& group) {
    std::string key = "L" + std::to_string(list);
    if (!layer.empty())
        key += "/l:" + layer;
    if (!group.empty())
        key += "/g:" + group;
    return key;
}

// Named ones by name, the empty one (no layer, no group) last.
static bool sorts_before(const std::string& first, const std::string& second) {
    if (first.empty() != second.empty())
        return second.empty();
    return first < second;
}
// Within each layer and group the list order stays.
static void sort_by_layer_and_group(const Project& project, std::vector<int>& objects) {
    std::stable_sort(objects.begin(), objects.end(), [&project](int first, int second) {
        const Inst& one = project.inst[first];
        const Inst& other = project.inst[second];
        if (one.layer != other.layer)
            return sorts_before(one.layer, other.layer);
        return one.group != other.group && sorts_before(one.group, other.group);
    });
}
static size_t run_end(const Project& project, const std::vector<int>& objects, size_t begin, bool sameGroup) {
    const Inst& first = project.inst[objects[begin]];
    size_t end = begin + 1;
    while (end < objects.size() && project.inst[objects[end]].layer == first.layer &&
           (!sameGroup || project.inst[objects[end]].group == first.group))
        end++;
    return end;
}
static bool add_header(const Project& project, OutlinerTree& tree, OutlinerRow::Type type, int depth, int list,
                       const std::string& name, const std::string& key, int first, int count,
                       const std::set<std::string>& open) {
    OutlinerRow row;
    row.type = type;
    row.depth = depth;
    row.list = list;
    row.name = name;
    row.key = key;
    row.first = first;
    row.count = count;
    for (int at = first; at < first + count; at++)
        row.triangles += object_triangles(project.inst[tree.order[at]]);
    tree.rows.push_back(row);
    return open.count(key) > 0;
}
static void add_objects(const Project& project, OutlinerTree& tree, int first, int end, int depth) {
    for (int at = first; at < end; at++) {
        OutlinerRow row;
        row.depth = depth;
        row.inst = tree.order[at];
        row.list = project.inst[row.inst].list;
        row.first = at;
        row.count = 1;
        row.triangles = object_triangles(project.inst[row.inst]);
        tree.rows.push_back(row);
    }
}
static void add_list(const Project& project, OutlinerTree& tree, int list, std::vector<int>& objects,
                     const std::set<std::string>& open) {
    sort_by_layer_and_group(project, objects);
    int start = (int)tree.order.size();
    tree.order.insert(tree.order.end(), objects.begin(), objects.end());
    if (!add_header(project, tree, OutlinerRow::LIST, 0, list, "", outliner_key(list), start, (int)objects.size(),
                    open))
        return;
    for (size_t at = 0; at < objects.size();) {
        const std::string& layer = project.inst[objects[at]].layer;
        size_t layerEnd = run_end(project, objects, at, false);
        int depth = layer.empty() ? 1 : 2;
        if (!layer.empty() && !add_header(project, tree, OutlinerRow::LAYER, 1, list, layer, outliner_key(list, layer),
                                          start + (int)at, (int)(layerEnd - at), open)) {
            at = layerEnd;
            continue;
        }
        while (at < layerEnd) {
            const std::string& group = project.inst[objects[at]].group;
            size_t groupEnd = run_end(project, objects, at, true);
            if (group.empty())
                add_objects(project, tree, start + (int)at, start + (int)groupEnd, depth);
            else if (add_header(project, tree, OutlinerRow::GROUP, depth, list, group, outliner_key(list, layer, group),
                                start + (int)at, (int)(groupEnd - at), open))
                add_objects(project, tree, start + (int)at, start + (int)groupEnd, depth + 1);
            at = groupEnd;
        }
    }
}

// Rows below a closed header are left out, but their objects stay in the order so its eye and lock still reach them.
OutlinerTree build_outliner_tree(const Project& project, const OutlinerFilter& filter,
                                 const std::set<std::string>& open) {
    std::vector<int> matching[L_COUNT];
    for (int instIndex = 0; instIndex < (int)project.inst.size(); instIndex++)
        if (outliner_matches(filter, project.inst[instIndex]))
            matching[project.inst[instIndex].list].push_back(instIndex);
    OutlinerTree tree;
    tree.order.reserve(project.inst.size());
    for (int list = 0; list < L_COUNT; list++)
        if (!matching[list].empty())
            add_list(project, tree, list, matching[list], open);
    return tree;
}
