// Undo history: an edit calls begin_command before it changes anything; the command keeps a copy of the tree.
#pragma once
#include "core/common.h"

// While it exists, the commands begun inside join its single command.
struct CommandGroup {
    CommandGroup(Project& project, const std::string& name);
    ~CommandGroup();
    Project& project;
};

void add_command_files(Project& project, std::vector<std::pair<std::string, std::vector<uint8_t>>>& files);
void begin_command(Project& project, const std::string& name);
bool can_redo(const Project& project);
bool can_undo(const Project& project);
bool edit_in_progress(const Editor& editor);
void redo(Editor& editor, Renderer& renderer);
bool set_property(Editor& editor, Renderer& renderer, int list, int index, const std::string& key,
                  const std::string& value);
void undo(Editor& editor, Renderer& renderer);
void undo_to(Editor& editor, Renderer& renderer, int done);
