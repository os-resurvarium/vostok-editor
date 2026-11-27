#include "project/visibility.h"
#include "app/editor.h"
#include "project/editor_data.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"

AllObjectsShown::AllObjectsShown(Editor& owner) : editor(owner), before(owner.view.allShown) {
    editor.view.allShown = true;
}
AllObjectsShown::~AllObjectsShown() {
    editor.view.allShown = before;
}

bool view_hides(const Editor& editor, const Inst& inst) {
    if (editor.view.allShown)
        return false;
    if (inst.hidden)
        return true;
    const ViewFilters& view = editor.view;
    return view.isolating && inst.index < view.listSizes[inst.list] && !view.kept.count(sel_key(inst.list, inst.index));
}
bool inst_shown(const Editor& editor, const Inst& inst) {
    return editor.listShown[inst.list] && !view_hides(editor, inst);
}
bool inst_selectable(const Editor& editor, const Inst& inst) {
    if (!inst_shown(editor, inst) || (inst.frozen && !editor.view.allShown))
        return false;
    return !(editor.lockGround && inst.list == L_VISUAL && is_ground_model(inst.label));
}

static void deselect_unselectable(Editor& editor) {
    std::vector<Sel> kept;
    for (const Sel& selected : editor.selSet) {
        const bc::Node* object = obj(editor.project, selected.list, selected.index);
        if (object && !read_editor_flag(object, kHiddenField) && !read_editor_flag(object, kFrozenField))
            kept.push_back(selected);
    }
    if (kept.size() != editor.selSet.size())
        select_set(editor, kept);
}
void set_hidden(Editor& editor, Renderer& renderer, const std::vector<Sel>& objects, bool hidden) {
    auto change = [hidden](bc::Node& object) {
        write_editor_flag(object, kHiddenField, hidden);
    };
    if (!edit_objects(editor, hidden ? "Hide" : "Show", objects, change))
        return;
    deselect_unselectable(editor);
    renderer.shadowDirty = true;
}
// Frozen objects leave the selection; the Outliner can still select them.
void set_frozen(Editor& editor, const std::vector<Sel>& objects, bool frozen) {
    auto change = [frozen](bc::Node& object) {
        write_editor_flag(object, kFrozenField, frozen);
    };
    if (edit_objects(editor, frozen ? "Freeze" : "Unfreeze", objects, change))
        deselect_unselectable(editor);
}

void toggle_isolation(Editor& editor, Renderer& renderer) {
    ViewFilters& view = editor.view;
    if (view.isolating) {
        view.isolating = false;
        editor.log.status = "isolation ended";
    } else if (editor.selKeys.empty()) {
        editor.log.status = "select the objects to isolate first";
        return;
    } else {
        view.isolating = true;
        view.kept = editor.selKeys;
        for (int list = 0; list < L_COUNT; list++) {
            const bc::Node* objects = list_node(editor.project, list);
            view.listSizes[list] = objects ? (int)objects->kids.size() : 0;
        }
        editor.log.status = std::to_string(view.kept.size()) + " objects isolated";
    }
    renderer.shadowDirty = true;
}
// A shorter list moved its indices: the kept numbers would name other objects.
void check_isolation(Editor& editor) {
    ViewFilters& view = editor.view;
    if (!view.isolating)
        return;
    for (int list = 0; list < L_COUNT; list++) {
        const bc::Node* objects = list_node(editor.project, list);
        if ((objects ? (int)objects->kids.size() : 0) < view.listSizes[list]) {
            view.isolating = false;
            editor.log.status = "isolation ended: objects were removed";
            return;
        }
    }
}
