// The unsaved-changes question: one flow for every action that replaces or closes the open map.
#include "ui/ui.h"
#include "app/editor.h"
#include "project/project.h"

static const char* const kUnsavedPopup = "Unsaved changes###unsaved";

void confirm_unsaved(Editor& editor, UiState& ui, const std::string& doing, std::function<void()> action) {
    if (!editor.project.loaded || !editor.project.dirty) {
        action();
        return;
    }
    ui.unsaved.open = true;
    ui.unsaved.opening = true;
    ui.unsaved.doing = doing;
    ui.unsaved.action = std::move(action);
}

void request_open_map(Editor& editor, Renderer& renderer, UiState& ui, const std::string& name) {
    confirm_unsaved(editor, ui, "open " + name,
                    [&editor, &renderer, &ui, name] { open_map(editor, renderer, ui, name); });
}

// WM_QUIT ends the frame loop, which then closes the editor as usual (layout, autosave session).
void request_quit(Editor& editor, UiState& ui) {
    confirm_unsaved(editor, ui, "quit", [] { PostQuitMessage(0); });
}

static void answer(UiState& ui, bool run) {
    std::function<void()> action = std::move(ui.unsaved.action);
    ui.unsaved = {};
    ImGui::CloseCurrentPopup();
    if (run)
        action();
}

void ui_unsaved_prompt(Editor& editor, UiState& ui) {
    if (!ui.unsaved.open)
        return;
    if (ui.unsaved.opening) {
        ImGui::OpenPopup(kUnsavedPopup);
        ui.unsaved.opening = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    if (!ImGui::BeginPopupModal(kUnsavedPopup, nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ui.unsaved = {};  // closed some other way: nothing runs
        return;
    }
    ImGui::Text("%s has unsaved changes.", editor.project.name.c_str());
    ImGui::Text("Save them before you %s?", ui.unsaved.doing.c_str());
    ImGui::Spacing();
    bool save = theme::primary_button("Save");
    ImGui::SameLine();
    bool discard = ImGui::Button("Don't save");
    ImGui::SameLine();
    bool cancel = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (save)
        answer(ui, save_project(editor));  // a failed save has shown its error: the map stays open with its changes
    else if (discard)
        answer(ui, true);
    else if (cancel)
        answer(ui, false);
    ImGui::EndPopup();
}
