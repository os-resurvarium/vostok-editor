#include "project/multi_edit.h"
#include "app/editor.h"
#include "project/edits.h"
#include "tools/edit_tools.h"

const char* const kTransformFieldName[TF_COUNT] = {"position", "rotation", "scale"};

// Children of tables are not compared.
bool same_value(const bc::Node& first, const bc::Node& second) {
    return first.kind() == second.kind() && first.val == second.val && first.data == second.data;
}
bool values_differ(const std::vector<bc::Node*>& peers) {
    for (const bc::Node* peer : peers)
        if (!same_value(*peers[0], *peer))
            return true;
    return false;
}
bool component_differs(const std::vector<bc::Node*>& peers, int component) {
    const bc::Node* first = nullptr;
    for (const bc::Node* peer : peers) {
        if (!peer->vec() || peer->float_count() <= component)
            continue;
        if (!first)
            first = peer;
        else if (peer->floats()[component] != first->floats()[component])
            return true;
    }
    return false;
}
void copy_value(const bc::Node& from, const std::vector<bc::Node*>& peers) {
    for (bc::Node* peer : peers) {
        if (peer == &from)
            continue;
        peer->val = from.val;
        peer->type = from.type;
        peer->extra = from.extra;
        peer->count = from.count;
        peer->data = from.data;
    }
}
void set_component(const std::vector<bc::Node*>& peers, int component, float value) {
    for (bc::Node* peer : peers)
        if (peer->vec() && peer->float_count() > component)
            peer->floats()[component] = value;
}
std::vector<PeerField> child_peers(const std::vector<bc::Node*>& parents) {
    std::vector<PeerField> fields;
    std::map<std::string, size_t> found;
    for (bc::Node* parent : parents)
        for (size_t index = 0; index < parent->kids.size(); index++) {
            bc::Node& kid = parent->kids[index];
            std::string name = parent->kind() == bc::ARRAY ? std::to_string(index) : kid.name;
            auto [at, added] = found.emplace(name, fields.size());
            if (added)
                fields.push_back({name, {}});
            fields[at->second].peers.push_back(&kid);
        }
    return fields;
}

// Starts from the values held when the edit began (hold_selection).
void set_held_component(Editor& editor, Renderer& renderer, TransformField field, int component, float value) {
    for (Held& item : editor.tools.held) {
        float position[3], rotation[3], scale[3];
        memcpy(position, item.startPos, sizeof position);
        memcpy(rotation, item.startRot, sizeof rotation);
        memcpy(scale, item.startScale, sizeof scale);
        float* edited = field == TF_POSITION ? position : field == TF_ROTATION ? rotation : scale;
        edited[component] = value;
        set_transform(editor.project, editor.vfs, renderer, item.heldSel, position, rotation, scale, item.pairs);
    }
}
