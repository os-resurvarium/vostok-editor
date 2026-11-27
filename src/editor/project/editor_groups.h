// A group is the objects sharing an editor_group name; inside the open group (Editor::openGroup) they select one by one.
#pragma once
#include "core/common.h"

struct Project;
struct Sel;

std::vector<Sel> with_groups(const Project& project, const std::string& openGroup, const std::vector<Sel>& objects);
std::vector<Sel> group_members(const Project& project, const std::string& group);
std::vector<std::string> group_names(const Project& project);
std::string free_group_name(const Project& project, const std::string& base);
void select_clicked(Editor& editor, const Sel& clicked, bool toggle);
std::string make_group(Editor& editor, const std::vector<Sel>& objects, const std::string& name);
void ungroup(Editor& editor, const std::vector<Sel>& objects);
void rename_group(Editor& editor, const std::string& from, const std::string& to);
void enter_group(Editor& editor, const std::string& group);
void leave_group(Editor& editor);
