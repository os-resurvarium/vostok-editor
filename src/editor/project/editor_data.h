// editor_ fields: editor-only object data that the bake strips (tools/mapbuild/normalize.py), so the game never sees it.
#pragma once
#include "core/common.h"

struct Inst;
struct Project;
struct Sel;

extern const char* const kHiddenField;
extern const char* const kFrozenField;
extern const char* const kGroupField;
extern const char* const kLayerField;
extern const char* const kSetsField;
extern const char* const kPrefabField;
extern const char* const kPrefabInstanceField;
extern const char* const kPrefabKeyField;
extern const char* const kPrefabRevisionField;

bool is_editor_field(const std::string& name);
bool read_editor_flag(const bc::Node* object, const char* field);
std::string read_editor_text(const bc::Node* object, const char* field);
int read_editor_number(const bc::Node* object, const char* field);
void write_editor_flag(bc::Node& object, const char* field, bool on);
void write_editor_text(bc::Node& object, const char* field, const std::string& text);
void write_editor_number(bc::Node& object, const char* field, int number);
void strip_editor_fields(bc::Node& copy, bool keepLayer = false);
void read_editor_fields(const Project& project, Inst& inst);
void refresh_editor_fields(Project& project);
std::vector<std::string> split_names(const std::string& lines);
bool has_name(const std::string& lines, const std::string& name);
std::string with_name(const std::string& lines, const std::string& name, bool member);
bool edit_objects(Editor& editor, const std::string& commandName, const std::vector<Sel>& objects,
                  const std::function<void(bc::Node&)>& change);
