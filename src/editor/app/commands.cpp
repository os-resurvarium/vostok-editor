#include "app/commands.h"
#include "app/editor.h"
#include "project/project.h"
#include "render/renderer.h"
#include "tools/terrain_sculpt.h"

// Ground strokes keep large file copies, so fewer of them are kept; the oldest go first.
static const size_t kMaxCommands = 40;
static const size_t kMaxFileCommands = 20;

CommandGroup::CommandGroup(Project& owner, const std::string& name) : project(owner) {
    begin_command(project, name);
    project.history.group++;
}
CommandGroup::~CommandGroup() {
    project.history.group--;
}

static bool same_tree(const bc::Node& first, const bc::Node& second) {
    if (first.name != second.name || first.hash != second.hash || first.val != second.val ||
        first.type != second.type || first.extra != second.extra || first.count != second.count ||
        first.data != second.data || first.kids.size() != second.kids.size())
        return false;
    for (size_t index = 0; index < first.kids.size(); index++)
        if (!same_tree(first.kids[index], second.kids[index]))
            return false;
    return true;
}
// Drops the last command when it changed nothing (a click on a field or handle without an edit).
static void drop_unchanged(Project& project) {
    History& history = project.history;
    if (history.done == 0)
        return;
    Command& last = history.commands[history.done - 1];
    if (!last.files.empty() || !same_tree(last.tree, project.root))
        return;
    history.commands.erase(history.commands.begin() + (history.done - 1));
    if (history.savedAt >= history.done)
        history.savedAt--;  // the states after it move down one; the state it made equals the one before it
    history.done--;
}
static void trim(History& history) {
    for (;;) {
        size_t withFiles = 0;
        for (auto& command : history.commands)
            withFiles += !command.files.empty();
        if (history.commands.size() <= kMaxCommands && withFiles <= kMaxFileCommands)
            return;
        history.commands.erase(history.commands.begin());
        history.done--;
        history.savedAt = history.savedAt > 0 ? history.savedAt - 1 : -1;
    }
}

void begin_command(Project& project, const std::string& name) {
    History& history = project.history;
    project.dirty = true;
    history.revision++;
    if (history.group > 0)
        return;
    history.commands.resize(history.done);
    if (history.savedAt > history.done)
        history.savedAt = -1;  // the saved state was undone and is dropped with the commands after it
    drop_unchanged(project);
    history.commands.push_back({name, project.root, {}});
    history.done = (int)history.commands.size();
    trim(history);
}
// files: the ground files a stroke changed, as they were before it.
void add_command_files(Project& project, std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    History& history = project.history;
    if (history.done == 0 || files.empty())
        return;
    auto& target = history.commands[history.done - 1].files;
    for (auto& file : files)
        target.push_back(std::move(file));
    files.clear();
    trim(history);
}
bool can_undo(const Project& project) {
    return project.history.done > 0;
}
bool can_redo(const Project& project) {
    return project.history.done < (int)project.history.commands.size();
}

// Undo and autosave wait while a mouse edit or a lighting bake (stepped over frames) runs.
bool edit_in_progress(const Editor& editor) {
    return editor.terrain.stroke || editor.tools.stroke || editor.tools.gizmoDrag >= 0 || editor.tools.dragging ||
           task_running(editor.tasks, "probes");
}
// Undo and redo are the same swap.
static void swap_state(Editor& editor, Command& command, std::set<std::string>& models) {
    std::swap(editor.project.root, command.tree);
    for (auto& [path, fileBytes] : command.files) {
        std::swap(editor.vfs.mem[path], fileBytes);
        editor.terrain.dirty.insert(path);  // Save writes it again, also when it is back to the archive's bytes
        size_t modelEnd = path.find(".model/");
        if (path.rfind("models/", 0) == 0 && modelEnd != std::string::npos)
            models.insert(path.substr(7, modelEnd - 7));
    }
}
void undo_to(Editor& editor, Renderer& renderer, int done) {
    History& history = editor.project.history;
    if (edit_in_progress(editor))
        return;
    done = std::clamp(done, 0, (int)history.commands.size());
    if (done == history.done)
        return;
    history.revision++;
    std::set<std::string> models;
    while (history.done > done) {
        history.done--;
        swap_state(editor, history.commands[history.done], models);
    }
    while (history.done < done) {
        swap_state(editor, history.commands[history.done], models);
        history.done++;
    }
    for (auto& model : models)
        drop_model(renderer, model);
    rebuild(editor, renderer);
    // Unsaved only when it differs from the saved map: back at the saved state it is clean again.
    editor.project.dirty = history.done != history.savedAt || !same_tree(editor.project.root, history.savedTree);
    if (!models.empty())
        terr_collect(editor, true);
}
void undo(Editor& editor, Renderer& renderer) {
    if (!edit_in_progress(editor))
        drop_unchanged(editor.project);
    undo_to(editor, renderer, editor.project.history.done - 1);
}
void redo(Editor& editor, Renderer& renderer) {
    undo_to(editor, renderer, editor.project.history.done + 1);
}

// list < 0: a field of the environment.
bool set_property(Editor& editor, Renderer& renderer, int list, int index, const std::string& key,
                  const std::string& value) {
    bc::Node* object = list < 0 ? env_node(editor.project) : obj(editor.project, list, index);
    if (!object)
        return false;
    begin_command(editor.project, "Set " + key);
    set_field(*object, key, value);
    rebuild(editor, renderer);
    return true;
}
