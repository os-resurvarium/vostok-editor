#include "ui/ui.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/multi_edit.h"
#include "project/project.h"
#include "project/selection.h"
#include "browser/asset_index.h"
#include "tools/edit_tools.h"
#include <imgui_internal.h>

// Shown when the selected objects hold different values.
static const char* const kMixed = "\xE2\x80\x94";

// ImGui shows no focus on a dragged field.
static void focus_border(const char* label = "") {
    if (!ImGui::IsItemActive())
        return;
    float labelWidth = ImGui::CalcTextSize(label, nullptr, true).x;
    ImVec2 high = ImGui::GetItemRectMax();
    if (labelWidth > 0)
        high.x -= labelWidth + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), high, theme::col(theme::ACCENT),
                                        ImGui::GetStyle().FrameRounding);
}

// Returns the component changed (-1: none); activated: the user began to edit one.
static int drag_components(const char* label, float* values, int count, const bool* mixed, float speed,
                           const char* format, bool& activated) {
    int changed = -1;
    activated = false;
    ImGui::BeginGroup();
    ImGui::PushID(label);
    ImGui::PushMultiItemsWidths(count, ImGui::CalcItemWidth());
    for (int component = 0; component < count; component++) {
        ImGui::PushID(component);
        if (component > 0)
            ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        if (mixed[component])
            ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::TEXT_3));  // the mixed mark is quieter than values
        if (ImGui::DragFloat("", &values[component], speed, 0, 0, mixed[component] ? kMixed : format))
            changed = component;
        if (mixed[component])
            ImGui::PopStyleColor();
        focus_border();
        activated |= ImGui::IsItemActivated();
        ImGui::PopID();
        ImGui::PopItemWidth();
    }
    ImGui::PopID();
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextUnformatted(label, ImGui::FindRenderedTextEnd(label));
    ImGui::EndGroup();
    return changed;
}

// The command begins before the change.
static bool edit_flag(Project& project, const std::vector<bc::Node*>& peers, const std::string& label) {
    bool value = peers[0]->val != 0;
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, values_differ(peers));
    bool changed = ImGui::Checkbox(label.c_str(), &value);
    ImGui::PopItemFlag();
    if (changed) {
        begin_command(project, "Edit " + label);
        peers[0]->val = value;
        copy_value(*peers[0], peers);
    }
    return changed;
}
// The command begins when the widget is activated, before the first change.
static bool edit_scalar(Project& project, const std::vector<bc::Node*>& peers, const std::string& label) {
    bc::Node& first = *peers[0];
    bool mixed = values_differ(peers);
    bool changed = false;
    if (mixed)
        ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::TEXT_3));  // the mixed mark is quieter than values
    if (first.kind() == bc::INT) {
        int value = first.as_int();
        int step = 1;
        int fastStep = 100;
        changed = ImGui::InputScalar(label.c_str(), ImGuiDataType_S32, &value, &step, &fastStep, mixed ? kMixed : "%d");
        if (changed)
            first.set_int(value);
    } else if (first.kind() == bc::FLOAT) {
        float value = first.as_float();
        changed = ImGui::DragFloat(label.c_str(), &value, 0.01f, 0, 0, mixed ? kMixed : "%.4g");
        focus_border(label.c_str());
        if (changed)
            first.set_float(value);
    } else {
        std::string text = mixed ? "" : first.text();
        changed = ImGui::InputTextWithHint(label.c_str(), mixed ? kMixed : "", &text);
        focus_border(label.c_str());
        if (changed)
            first.set_text(text);
    }
    if (mixed)
        ImGui::PopStyleColor();
    if (ImGui::IsItemActivated())
        begin_command(project, "Edit " + label);
    if (changed)
        copy_value(first, peers);
    return changed;
}
// A change sets only the component changed.
static bool edit_vector(Project& project, const std::vector<bc::Node*>& peers, const std::string& label) {
    int count = peers[0]->float_count();
    if (count < 2 || count > 4)
        return false;
    float values[4];
    bool mixed[4];
    memcpy(values, peers[0]->floats(), 4 * count);
    for (int component = 0; component < count; component++)
        mixed[component] = component_differs(peers, component);
    bool activated = false;
    int changed = drag_components(label.c_str(), values, count, mixed, 0.01f, "%.4g", activated);
    if (activated)
        begin_command(project, "Edit " + label);
    if (changed >= 0)
        set_component(peers, changed, values[changed]);
    return changed >= 0;
}

// Shown when its name or a name below it contains the filter (lower case; empty: every field).
static bool field_shown(const bc::Node& node, const std::string& name, const std::string& filter) {
    if (filter.empty() || lower_text(name).find(filter) != std::string::npos)
        return true;
    for (size_t index = 0; index < node.kids.size(); index++)
        if (field_shown(node.kids[index], node.kind() == bc::ARRAY ? std::to_string(index) : node.kids[index].name,
                        filter))
            return true;
    return false;
}
static bool field_menu(const std::vector<bc::Node*>& peers, const std::vector<std::string>& path,
                       const std::string& label, const FieldOptions* options) {
    if (!options || !options->menu || !ImGui::BeginPopupContextItem("##field menu"))
        return false;
    bool changed = options->menu(peers, path, label);
    ImGui::EndPopup();
    return changed;
}
static bool edit_field(Project& project, const std::vector<bc::Node*>& peers, const std::string& label, size_t total,
                       const FieldOptions* options, std::vector<std::string>& path) {
    std::string filter = options ? options->filter : "";
    if (peers.empty() || !field_shown(*peers[0], label, filter))
        return false;
    std::string shown = label;
    if (peers.size() < total)
        shown += " (" + std::to_string(peers.size()) + " of " + std::to_string(total) + ")";
    bool changed = false;
    path.push_back(label);
    ImGui::PushID(peers[0]);
    switch (peers[0]->kind()) {
        case bc::BOOL:
            changed = edit_flag(project, peers, shown);
            break;
        case bc::INT:
        case bc::FLOAT:
        case bc::STRING:
            changed = edit_scalar(project, peers, shown);
            break;
        case bc::F2:
        case bc::F3:
        case bc::F4:
            changed = edit_vector(project, peers, shown);
            break;
        case bc::TABLE:
        case bc::ARRAY: {
            bool open = ImGui::TreeNode(shown.c_str(), "%s  (%d)", shown.c_str(), (int)peers[0]->kids.size());
            changed |= field_menu(peers, path, label, options);
            if (open) {
                // A table whose own name matches shows all its fields.
                FieldOptions inner = options ? *options : FieldOptions{};
                if (lower_text(label).find(inner.filter) != std::string::npos)
                    inner.filter.clear();
                for (PeerField& child : child_peers(peers))
                    changed |= edit_field(project, child.peers, child.name, peers.size(), &inner, path);
                ImGui::TreePop();
            }
            break;
        }
    }
    if (peers[0]->kind() != bc::TABLE && peers[0]->kind() != bc::ARRAY)
        changed |= field_menu(peers, path, label, options);
    ImGui::PopID();
    path.pop_back();
    return changed;
}
// peers: the node in each object that has it; total: how many objects are edited (the label says when only some
// have the field). A value the peers do not share shows as mixed; a change sets it on every peer.
bool edit_nodes(Project& project, const std::vector<bc::Node*>& peers, const std::string& label, size_t total,
                const FieldOptions* options) {
    std::vector<std::string> path;
    return edit_field(project, peers, label, total, options, path);
}
bool edit_node(Project& project, bc::Node& node, const std::string& label) {
    return edit_nodes(project, {&node}, label);
}

struct TransformWidget {
    const char* label;
    float speed;
    const char* format;
};
static const TransformWidget kTransformWidgets[TF_COUNT] = {
    {"position", 0.05f, "%.3f"}, {"rotation (deg)", 0.5f, "%.2f"}, {"scale", 0.01f, "%.3f"}};

// Nothing when the primary selection has no position.
void ui_transform(Editor& editor, Renderer& renderer) {
    std::vector<bc::Node*> objects;
    for (const Sel& selected : sel_list(editor))
        if (bc::Node* object = obj(editor.project, selected.list, selected.index))
            objects.push_back(object);
    if (objects.empty() || !objects[0]->child("position"))
        return;
    for (int field = 0; field < TF_COUNT; field++) {
        std::vector<bc::Node*> peers;
        for (bc::Node* object : objects)
            if (bc::Node* node = object->child(kTransformFieldName[field]))
                if (node->vec() && node->float_count() >= 3)
                    peers.push_back(node);
        if (peers.empty())
            continue;
        float values[3];
        bool mixed[3];
        for (int axis = 0; axis < 3; axis++) {
            float stored = peers[0]->floats()[axis];
            values[axis] = field == TF_ROTATION ? XMConvertToDegrees(stored) : stored;
            mixed[axis] = component_differs(peers, axis);
        }
        const TransformWidget& widget = kTransformWidgets[field];
        bool activated = false;
        int changed = drag_components(widget.label, values, 3, mixed, widget.speed, widget.format, activated);
        // Starting an edit begins a command and holds the selection (its transforms and paired collision objects).
        if (activated) {
            begin_command(editor.project, std::string("Edit ") + kTransformFieldName[field]);
            hold_selection(editor);
        }
        if (changed >= 0) {
            float value = field == TF_ROTATION ? XMConvertToRadians(values[changed]) : values[changed];
            set_held_component(editor, renderer, (TransformField)field, changed, value);
        }
    }
}
