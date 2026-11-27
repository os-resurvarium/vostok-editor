#include "project/selection.h"
#include "app/editor.h"

long long sel_key(int list, int index) {
    return ((long long)list << 32) | (unsigned)index;
}
void sel_changed(Editor& editor) {
    editor.selKeys.clear();
    for (auto& selected : editor.selSet)
        editor.selKeys.insert(sel_key(selected.list, selected.index));
}
bool is_selected(Editor& editor, int list, int index) {
    return editor.selKeys.count(sel_key(list, index)) > 0;
}
// Code that assigns editor.sel directly means "select only this one".
void sync_sel(Editor& editor) {
    if (!editor.sel.valid()) {
        if (!editor.selSet.empty()) {
            editor.selSet.clear();
            sel_changed(editor);
        }
        return;
    }
    if (!is_selected(editor, editor.sel.list, editor.sel.index)) {
        editor.selSet = {editor.sel};
        sel_changed(editor);
    }
}
