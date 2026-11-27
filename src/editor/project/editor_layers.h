// An object is in one layer at most (editor_layer) but in any number of selection sets (editor_sets).
#pragma once
#include "core/common.h"

struct Project;
struct Sel;

std::vector<std::string> layer_names(const Project& project);
std::vector<Sel> layer_members(const Project& project, const std::string& layer);
void move_to_layer(Editor& editor, const std::vector<Sel>& objects, const std::string& layer);
void rename_layer(Editor& editor, const std::string& from, const std::string& to);
std::vector<std::string> set_names(const Project& project);
std::vector<Sel> set_members(const Project& project, const std::string& set);
void add_to_set(Editor& editor, const std::vector<Sel>& objects, const std::string& set);
void remove_from_set(Editor& editor, const std::vector<Sel>& objects, const std::string& set);
void delete_set(Editor& editor, const std::string& set);
