// A whole-object copy leaves out guid_path, the transform (the Inspector copies single fields) and editor-only fields.
#pragma once
#include "core/common.h"

struct CopiedValue {
    std::string name;
    bc::Node value;
};

bool is_object_identity(const std::string& field);
std::vector<CopiedValue> copy_values(const bc::Node& object);
bool same_kind(const bc::Node& first, const bc::Node& second);
void assign_value(bc::Node& target, const bc::Node& source);
int paste_values(const std::vector<CopiedValue>& values, const std::vector<bc::Node*>& objects);
void copy_selected_values(Editor& editor);
int paste_selected_values(Editor& editor, Renderer& renderer);
