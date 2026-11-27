#include "ui/outliner.h"
#include "ui/panel_titles.h"
#include "app/editor.h"
#include "project/editor_groups.h"
#include "project/editor_layers.h"
#include "project/project.h"
#include "project/selection.h"
#include "project/visibility.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/viewport.h"
#include "ui/ui.h"
#include <imgui_internal.h>

enum OutlinerName {
    NAME_NONE,
    NAME_NEW_GROUP,
    NAME_NEW_LAYER,
    NAME_NEW_SET,
    NAME_RENAME_GROUP,
    NAME_RENAME_LAYER
};
static const char* const kNameTitle[] = {
    "", "New group", "New layer", "New selection set", "Rename group", "Rename layer"};

// ObjectKind order, then the headers: list, layer, group.
static const char* const kKindIcon[OK_COUNT] = {ICON_LC_BOX,  ICON_LC_SHAPES,  ICON_LC_VOLUME_2,      ICON_LC_LIGHTBULB,
                                                ICON_LC_ATOM, ICON_LC_MAP_PIN, ICON_LC_SQUARE_DASHED, ICON_LC_SHIELD};
static const char* const kHeaderIcon[] = {ICON_LC_LAYERS, ICON_LC_FOLDER, ICON_LC_PACKAGE};

// Opened at the panel's level: menus cannot open it from inside the table.
static void ask_name(OutlinerUi& outliner, OutlinerName action, const std::string& target = "") {
    outliner.nameAction = action;
    outliner.nameTarget = target;
    outliner.nameRequested = true;
    snprintf(outliner.name, sizeof outliner.name, "%s", target.c_str());
}
static std::vector<Sel> row_objects(const Editor& editor, const OutlinerUi& outliner, const OutlinerRow& row) {
    std::vector<Sel> objects;
    for (int at = row.first; at < row.first + row.count; at++) {
        const Inst& inst = editor.project.inst[outliner.tree.order[at]];
        objects.push_back({inst.list, inst.index});
    }
    return objects;
}
static void follow_selection(Editor& editor, OutlinerUi& outliner) {
    if (editor.sel == outliner.shownSel) {
        outliner.clicked = false;
        return;
    }
    outliner.shownSel = editor.sel;
    if (outliner.clicked || !editor.sel.valid()) {
        outliner.clicked = false;
        return;
    }
    const Inst* inst = inst_of(editor.project, editor.sel.list, editor.sel.index);
    if (!inst)
        return;
    for (const std::string& key : {outliner_key(inst->list), outliner_key(inst->list, inst->layer),
                                   outliner_key(inst->list, inst->layer, inst->group)})
        outliner.open.insert(key);
    outliner.openRevision++;
    outliner.scrollToSel = true;
}
static void refresh_tree(Editor& editor, const Renderer& renderer, OutlinerUi& outliner) {
    bool viewChanged = outliner.inView && memcmp(&outliner.builtView, &renderer.viewProj, sizeof renderer.viewProj);
    if (outliner.built && outliner.builtInstRevision == editor.project.instRevision &&
        outliner.builtOpenRevision == outliner.openRevision && outliner.builtSearch == outliner.search &&
        outliner.builtKinds == outliner.kinds && outliner.builtInView == outliner.inView && !viewChanged)
        return;
    OutlinerFilter filter;
    filter.query = parse_search(outliner.search);
    filter.kinds = outliner.kinds;
    filter.inView = outliner.inView;
    filter.viewProj = renderer.viewProj;
    filter.camPos = renderer.cam.pos;
    outliner.tree = build_outliner_tree(editor.project, filter, outliner.open);
    outliner.built = true;
    outliner.builtInstRevision = editor.project.instRevision;
    outliner.builtOpenRevision = outliner.openRevision;
    outliner.builtSearch = outliner.search;
    outliner.builtKinds = outliner.kinds;
    outliner.builtInView = outliner.inView;
    outliner.builtView = renderer.viewProj;
}

static void same_line_if_fits(float width) {
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    float right = ImGui::GetItemRectMax().x + spacing + width;
    if (right <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
        ImGui::SameLine();
}
static void outliner_chips(OutlinerUi& outliner) {
    for (int kind = 0; kind < OK_COLLISION; kind++) {
        bool on = (outliner.kinds >> kind) & 1;
        if (kind > 0)
            same_line_if_fits(ImGui::CalcTextSize(kObjectKindWord[kind]).x + 2 * ImGui::GetStyle().FramePadding.x + 2);
        if (theme::chip(kObjectKindWord[kind], on))
            outliner.kinds ^= 1u << kind;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            outliner.kinds = 1u << kind;
    }
    same_line_if_fits(ImGui::GetFrameHeight() * 1.4f + ImGui::CalcTextSize("in view").x +
                      ImGui::GetStyle().ItemInnerSpacing.x);
    theme::toggle("in view", &outliner.inView);
    ImGui::SetItemTooltip("only what the camera sees");
}
static void sets_menu(Editor& editor, OutlinerUi& outliner) {
    std::vector<Sel> selection = sel_list(editor);
    for (const std::string& set : set_names(editor.project)) {
        if (!ImGui::BeginMenu(set.c_str()))
            continue;
        if (ImGui::MenuItem("Select"))
            select_set(editor, set_members(editor.project, set));
        if (ImGui::MenuItem("Add the selection", nullptr, false, !selection.empty()))
            add_to_set(editor, selection, set);
        if (ImGui::MenuItem("Remove the selection", nullptr, false, !selection.empty()))
            remove_from_set(editor, selection, set);
        if (ImGui::MenuItem("Delete the set"))
            delete_set(editor, set);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("New set from the selection...", nullptr, false, !selection.empty()))
        ask_name(outliner, NAME_NEW_SET);
}
static void outliner_toolbar(Editor& editor, Renderer& renderer, OutlinerUi& outliner) {
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", "search: words, !not, \"phrase\", t:light, in:props/, tri>5000",
                             &outliner.search);
    outliner_chips(outliner);
    if (ImGui::SmallButton(editor.view.isolating ? "End isolation" : "Isolate selection"))
        toggle_isolation(editor, renderer);
    ImGui::SameLine();
    if (ImGui::SmallButton("Selection sets"))
        ImGui::OpenPopup("selection sets");
    if (ImGui::BeginPopup("selection sets")) {
        sets_menu(editor, outliner);
        ImGui::EndPopup();
    }
    if (!editor.openGroup.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(theme::vec(theme::ACCENT), "inside group \"%s\"", editor.openGroup.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Leave"))
            leave_group(editor);
    }
    std::string error = parse_search(outliner.search).error;
    if (!error.empty())
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "%s", error.c_str());
}

static void selection_menu(Editor& editor, Renderer& renderer, OutlinerUi& outliner) {
    std::vector<Sel> selection = sel_list(editor);
    ImGui::BeginDisabled(selection.empty());
    ImGui::TextDisabled("%d selected", (int)selection.size());
    if (ImGui::MenuItem("Hide"))
        set_hidden(editor, renderer, selection, true);
    if (ImGui::MenuItem("Freeze"))
        set_frozen(editor, selection, true);
    if (ImGui::MenuItem(editor.view.isolating ? "End isolation" : "Isolate"))
        toggle_isolation(editor, renderer);
    if (ImGui::MenuItem("Group..."))
        ask_name(outliner, NAME_NEW_GROUP);
    if (ImGui::MenuItem("Ungroup"))
        ungroup(editor, selection);
    if (ImGui::BeginMenu("Move to layer")) {
        for (const std::string& layer : layer_names(editor.project))
            if (ImGui::MenuItem(layer.c_str()))
                move_to_layer(editor, selection, layer);
        if (ImGui::MenuItem("No layer"))
            move_to_layer(editor, selection, "");
        if (ImGui::MenuItem("New layer..."))
            ask_name(outliner, NAME_NEW_LAYER);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Selection sets")) {
        sets_menu(editor, outliner);
        ImGui::EndMenu();
    }
    ImGui::EndDisabled();
}
static void row_menu(Editor& editor, Renderer& renderer, OutlinerUi& outliner, const OutlinerRow& row) {
    if (!ImGui::BeginPopupContextItem("row menu"))
        return;
    if (row.type == OutlinerRow::GROUP) {
        ImGui::TextDisabled("group \"%s\"", row.name.c_str());
        bool inside = editor.openGroup == row.name;
        if (ImGui::MenuItem(inside ? "Leave group" : "Enter group")) {
            if (inside)
                leave_group(editor);
            else
                enter_group(editor, row.name);
        }
        if (ImGui::MenuItem("Rename group..."))
            ask_name(outliner, NAME_RENAME_GROUP, row.name);
        if (ImGui::MenuItem("Ungroup"))
            ungroup(editor, group_members(editor.project, row.name));
        ImGui::Separator();
    } else if (row.type == OutlinerRow::LAYER) {
        ImGui::TextDisabled("layer \"%s\"", row.name.c_str());
        if (ImGui::MenuItem("Rename layer..."))
            ask_name(outliner, NAME_RENAME_LAYER, row.name);
        ImGui::Separator();
    }
    selection_menu(editor, renderer, outliner);
    ImGui::EndPopup();
}

static void row_name(Editor& editor, Renderer& renderer, OutlinerUi& outliner, const OutlinerRow& row) {
    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    const Inst* inst = row.inst >= 0 ? &editor.project.inst[row.inst] : nullptr;
    char label[320];
    static const char* const kHeaderWord[] = {"", "layer: ", "group: "};
    if (inst) {
        flags |=
            ImGuiTreeNodeFlags_Leaf | (is_selected(editor, inst->list, inst->index) ? ImGuiTreeNodeFlags_Selected : 0);
        const std::string& name = inst->label.empty() ? inst->type : inst->label;
        size_t slash = name.rfind('/');  // the path's last part (the tooltip shows it all)
        snprintf(label, sizeof label, "%s  %s", kKindIcon[object_kind(*inst)],
                 slash == std::string::npos ? name.c_str() : name.c_str() + slash + 1);
    } else {
        flags |= ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        std::string name =
            row.type == OutlinerRow::LIST ? std::string(kListName[row.list]) : kHeaderWord[row.type] + row.name;
        bool inside = row.type == OutlinerRow::GROUP && editor.openGroup == row.name;
        snprintf(label, sizeof label, "%s  %s (%d)%s", kHeaderIcon[row.type], name.c_str(), row.count,
                 inside ? "  [inside]" : "");
        ImGui::SetNextItemOpen(outliner.open.count(row.key) > 0);
    }
    ImGui::Indent(row.depth * ImGui::GetStyle().IndentSpacing);
    bool open = ImGui::TreeNodeEx("##name", flags, "%s", label);
    ImGui::Unindent(row.depth * ImGui::GetStyle().IndentSpacing);
    if (flags & ImGuiTreeNodeFlags_Selected) {
        ImVec2 low = ImGui::GetItemRectMin();
        ImVec2 high = ImGui::GetItemRectMax();
        float left = ImGui::GetWindowPos().x;  // the bar at the table's edge, not the indented name
        ImGui::GetWindowDrawList()->AddRectFilled({left, low.y}, {left + 2, high.y}, theme::col(theme::ACCENT));
    }
    if (inst)
        ImGui::SetItemTooltip("%s  %s", inst->type.c_str(), inst->label.c_str());
    if (!inst && open != (outliner.open.count(row.key) > 0)) {
        if (open)
            outliner.open.insert(row.key);
        else
            outliner.open.erase(row.key);
        outliner.openRevision++;
    }
    bool ctrl = ImGui::GetIO().KeyCtrl;
    bool rightClick = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    if (inst && (ImGui::IsItemClicked(ImGuiMouseButton_Left) ||
                 (rightClick && !is_selected(editor, inst->list, inst->index)))) {
        outliner.clicked = true;
        select_clicked(editor, {inst->list, inst->index}, ctrl && !rightClick);
        if (!ctrl && !rightClick)
            frame_selection(editor, renderer);
    } else if (!inst && row.type != OutlinerRow::LIST && ImGui::IsItemClicked(ImGuiMouseButton_Left) &&
               !ImGui::IsItemToggledOpen()) {
        outliner.clicked = true;
        std::vector<Sel> objects = with_groups(editor.project, editor.openGroup, row_objects(editor, outliner, row));
        if (ctrl)
            objects.insert(objects.begin(), editor.selSet.begin(), editor.selSet.end());
        select_set(editor, objects);
    }
    row_menu(editor, renderer, outliner, row);
}
// mixed: a header whose objects differ.
static bool row_switch(const char* id, const char* onIcon, const char* offIcon, bool on, bool mixed) {
    float size = ImGui::GetTextLineHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, {size, size});
    bool hovered = ImGui::IsItemHovered();
    const char* icon = on || mixed ? onIcon : offIcon;
    ImU32 colour = hovered ? theme::col(theme::TEXT_1)
                   : on    ? theme::col(theme::TEXT_2)
                   : mixed ? theme::col(theme::TEXT_3)
                           : theme::col(theme::TEXT_3, 0.55f);
    ImVec2 iconSize = ImGui::CalcTextSize(icon);
    ImGui::GetWindowDrawList()->AddText({at.x + (size - iconSize.x) / 2, at.y + (size - iconSize.y) / 2}, colour, icon);
    return clicked;
}
// A list's eye is the list's view switch (View menu); the others act on the row's objects as one command.
static void row_switches(Editor& editor, Renderer& renderer, OutlinerUi& outliner, const OutlinerRow& row) {
    int hidden = 0;
    int frozen = 0;
    for (int at = row.first; at < row.first + row.count; at++) {
        const Inst& inst = editor.project.inst[outliner.tree.order[at]];
        hidden += inst.hidden;
        frozen += inst.frozen;
    }
    ImGui::TableNextColumn();
    if (row.type == OutlinerRow::LIST) {
        if (row_switch("##eye", ICON_LC_EYE, ICON_LC_EYE_OFF, editor.listShown[row.list], false)) {
            editor.listShown[row.list] = !editor.listShown[row.list];
            renderer.shadowDirty = true;
        }
    } else if (row_switch("##eye", ICON_LC_EYE, ICON_LC_EYE_OFF, hidden == 0, hidden > 0 && hidden < row.count))
        set_hidden(editor, renderer, row_objects(editor, outliner, row), hidden == 0);
    ImGui::TableNextColumn();
    if (row_switch("##lock", ICON_LC_LOCK, ICON_LC_LOCK_OPEN, frozen == row.count, frozen > 0 && frozen < row.count))
        set_frozen(editor, row_objects(editor, outliner, row), frozen < row.count);
}
static void draw_row(Editor& editor, Renderer& renderer, OutlinerUi& outliner, const OutlinerRow& row) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (row.inst >= 0)
        ImGui::PushID(row.inst);
    else
        ImGui::PushID(row.key.c_str());
    row_name(editor, renderer, outliner, row);
    row_switches(editor, renderer, outliner, row);
    ImGui::TableNextColumn();
    if (row.triangles > 0) {
        char triangles[24];
        snprintf(triangles, sizeof triangles, "%lld", row.triangles);
        ImGui::PushFont(theme::font(theme::FONT_MONO));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                             ImGui::CalcTextSize(triangles).x);
        ImGui::TextColored(theme::vec(theme::TEXT_2), "%s", triangles);
        ImGui::PopFont();
    }
    ImGui::PopID();
}
static void draw_rows(Editor& editor, Renderer& renderer, OutlinerUi& outliner) {
    ImGuiTableFlags flags =
        ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable("outliner rows", 4, flags))
        return;
    float switchWidth = ImGui::GetTextLineHeight();
    ImGui::PushFont(theme::font(theme::FONT_MONO));
    float trianglesWidth = ImGui::CalcTextSize("0000000").x;
    ImGui::PopFont();
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("NAME", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(ICON_LC_EYE, ImGuiTableColumnFlags_WidthFixed, switchWidth);
    ImGui::TableSetupColumn(ICON_LC_LOCK, ImGuiTableColumnFlags_WidthFixed, switchWidth);
    ImGui::TableSetupColumn("TRIS", ImGuiTableColumnFlags_WidthFixed, trianglesWidth);
    theme::table_headers();
    const std::vector<OutlinerRow>& rows = outliner.tree.rows;
    float rowHeight = ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().CellPadding.y;  // as tall as a line of text
    if (outliner.scrollToSel) {
        outliner.scrollToSel = false;
        for (size_t at = 0; at < rows.size(); at++) {
            const OutlinerRow& row = rows[at];
            if (row.inst >= 0 && Sel{row.list, editor.project.inst[row.inst].index} == editor.sel)
                ImGui::SetScrollY(std::max(0.f, at * rowHeight - ImGui::GetWindowHeight() / 2));
        }
    }
    ImGuiListClipper clipper;
    clipper.Begin((int)rows.size(), rowHeight);
    while (clipper.Step())
        for (int at = clipper.DisplayStart; at < clipper.DisplayEnd; at++)
            draw_row(editor, renderer, outliner, rows[at]);
    ImGui::EndTable();
}

static void name_window(Editor& editor, OutlinerUi& outliner) {
    if (outliner.nameRequested) {
        outliner.nameRequested = false;
        ImGui::OpenPopup("outliner name");
    }
    if (!ImGui::BeginPopup("outliner name"))
        return;
    ImGui::TextUnformatted(kNameTitle[outliner.nameAction]);
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    bool enter = ImGui::InputText("##name", outliner.name, sizeof outliner.name, ImGuiInputTextFlags_EnterReturnsTrue);
    if ((enter || ImGui::Button("OK")) && outliner.name[0]) {
        std::vector<Sel> selection = sel_list(editor);
        std::string name = outliner.name;
        switch (outliner.nameAction) {
            case NAME_NEW_GROUP:
                make_group(editor, selection, name);
                break;
            case NAME_NEW_LAYER:
                move_to_layer(editor, selection, name);
                break;
            case NAME_NEW_SET:
                add_to_set(editor, selection, name);
                break;
            case NAME_RENAME_GROUP:
                rename_group(editor, outliner.nameTarget, name);
                break;
            case NAME_RENAME_LAYER:
                rename_layer(editor, outliner.nameTarget, name);
                break;
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ui_outliner(Editor& editor, Renderer& renderer, UiState& ui, float displayHeight, float top) {
    ImGui::SetNextWindowPos({0, top}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(330), (displayHeight - top) * 0.6f}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(kOutlinerTitle) && editor.project.loaded) {
        OutlinerUi& outliner = ui.outliner;
        outliner_toolbar(editor, renderer, outliner);
        follow_selection(editor, outliner);
        refresh_tree(editor, renderer, outliner);
        draw_rows(editor, renderer, outliner);
        name_window(editor, outliner);
    }
    ImGui::End();
}
