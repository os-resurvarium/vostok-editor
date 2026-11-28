#include "ui/ui.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "core/settings.h"
#include <imgui_internal.h>

void ensure_commands(Editor& editor, UiState& ui) {
    if (!ui.commands.commands.empty())
        return;
    register_editor_commands(ui.commands);
    apply_bindings(ui.commands, editor.settings.keyBindings);
}
// Escape closes the topmost popup (a menu, a list, the task list) and does nothing else, as in any studio; ImGui does
// this only with keyboard navigation, which the editor leaves off (its keys fly the camera). A modal question
// waits for its own answer but still takes the key. True when the key was taken.
static bool escape_popup() {
    ImGuiContext& context = *GImGui;
    if (context.OpenPopupStack.empty() || !ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        return false;
    const ImGuiWindow* top = context.OpenPopupStack.back().Window;
    if (!top || !(top->Flags & ImGuiWindowFlags_Modal))
        ImGui::ClosePopupToLevel(context.OpenPopupStack.Size - 1, true);
    return true;
}
// Not while typing into a field, using a widget, capturing a key, or during a lighting bake.
void ui_shortcuts(Editor& editor, Renderer& renderer, UiState& ui) {
    if (ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() || ui.keys.capturing >= 0)
        return;
    if (escape_popup())
        return;
    if (ImGui::GetTopMostPopupModal())
        return;  // a modal question (unsaved changes, New map) waits for its answer: no command runs behind it
    if (task_running(editor.tasks, "probes"))
        return;  // a lighting bake holds the map: no edit until it has ended or is cancelled
    CommandContext context{editor, renderer, ui};
    for (int index = 0; index < (int)ui.commands.commands.size(); index++) {
        ImGuiKeyChord key = ui.commands.keys[index];
        ImGuiInputFlags flags = ui.commands.commands[index].repeats ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None;
        if (key && ImGui::IsKeyChordPressed(key, flags))
            run_command(ui.commands, index, context);
    }
}
