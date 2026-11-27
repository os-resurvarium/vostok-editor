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
// Not while typing into a field, using a widget, capturing a key, or during a lighting bake.
void ui_shortcuts(Editor& editor, Renderer& renderer, UiState& ui) {
    if (ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() || ui.keys.capturing >= 0)
        return;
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
