// A vector's components are set one by one, so changing the height of several objects keeps where each one stands.
#pragma once
#include "core/common.h"

struct PeerField {
    std::string name;
    std::vector<bc::Node*> peers;
};

// The transform fields, in the order the Inspector shows them.
enum TransformField {
    TF_POSITION,
    TF_ROTATION,
    TF_SCALE,
    TF_COUNT
};
extern const char* const kTransformFieldName[TF_COUNT];

bool same_value(const bc::Node& first, const bc::Node& second);
bool values_differ(const std::vector<bc::Node*>& peers);
bool component_differs(const std::vector<bc::Node*>& peers, int component);
void copy_value(const bc::Node& from, const std::vector<bc::Node*>& peers);
void set_component(const std::vector<bc::Node*>& peers, int component, float value);
std::vector<PeerField> child_peers(const std::vector<bc::Node*>& parents);
void set_held_component(Editor& editor, Renderer& renderer, TransformField field, int component, float value);
