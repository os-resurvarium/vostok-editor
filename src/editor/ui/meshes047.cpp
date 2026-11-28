#include "ui/ui.h"
#include "app/editor.h"
#include "project/import047.h"
#include "render/models.h"
#include "render/renderer.h"
#include "tools/viewport.h"
#include "ui/panel_titles.h"

void ui_meshes047(Editor& editor, Renderer& renderer, UiState& ui) {
    if (ui.showImport) {
        ImGui::SetNextWindowSize({theme::px(560), theme::px(460)}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(kMeshes047Title, &ui.showImport)) {
            ImGui::TextWrapped("Meshes of the same 0.47 map that this map has no copy of within 1 m. Importable when "
                               "0.69 still ships the model; imported meshes are render only.");
            if (ImGui::Button("Select all available"))
                for (auto& entry : editor.imports047)
                    entry.take = entry.available;
            ImGui::SameLine();
            if (ImGui::Button("Import selected"))
                import_047(editor, renderer);
            ImGui::BeginChild("il");
            for (auto& entry : editor.imports047) {
                ImGui::PushID(&entry);
                ImGui::BeginDisabled(!entry.available);
                ImGui::Checkbox("##t", &entry.take);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::Text("%s  (%.1f, %.1f, %.1f)%s", entry.model.c_str(), entry.pos[0], entry.pos[1], entry.pos[2],
                            entry.available ? "" : "  [not in 0.69]");
                if (ImGui::IsItemClicked()) {
                    renderer.cam.pos = {entry.pos[0], entry.pos[1] + 8, entry.pos[2] - 12};
                    renderer.cam.pitch = -0.5f;
                    renderer.cam.yaw = 0;
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
        ImGui::End();
    }
}
