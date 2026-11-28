#include "ui/ui.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/lists.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "ui/panel_titles.h"

// Over all game folders.
static const size_t kRecentMaps = 12;

// Unsaved changes of the open map are dropped (request_open_map asks first). False when it cannot be read.
bool open_map(Editor& editor, Renderer& renderer, UiState& ui, const std::string& name) {
    bool dropped = editor.project.loaded && editor.project.dirty;
    if (!open_project(editor, renderer, name))
        return false;
    if (dropped)
        editor.log.status = "unsaved changes were discarded; " + editor.log.status;
    ui.showOpen = false;
    if (editor.settings.wsOpen >= 0) {
        push_recent(editor.settings.recentProjects,
                    editor.settings.workspaces[editor.settings.wsOpen].name + "|" + name, kRecentMaps);
        if (!editor.settings.headless)
            save_settings(editor.settings);
    }
    return true;
}
static void recent_maps(Editor& editor, Renderer& renderer, UiState& ui) {
    if (editor.settings.wsOpen < 0)
        return;
    std::string prefix = editor.settings.workspaces[editor.settings.wsOpen].name + "|";
    std::vector<std::string> maps;
    for (const std::string& entry : editor.settings.recentProjects)
        if (entry.rfind(prefix, 0) == 0)
            maps.push_back(entry.substr(prefix.size()));
    if (maps.empty())
        return;
    theme::section_header("Recent");
    for (const std::string& map : maps) {
        ImGui::PushID(map.c_str());
        if (ImGui::Selectable(map.c_str()))
            request_open_map(editor, renderer, ui, map);
        ImGui::PopID();
    }
    theme::section_header("All maps");
}
void ui_open_project(Editor& editor, Renderer& renderer, UiState& ui) {
    if (ui.showOpen) {
        ImGui::SetNextWindowSize({theme::px(520), theme::px(560)}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(kOpenProjectTitle, &ui.showOpen)) {
            recent_maps(editor, renderer, ui);
            ImGui::InputTextWithHint("##p", "filter", ui.projFilter, sizeof ui.projFilter);
            ImGui::BeginChild("pl", {0, -ImGui::GetFrameHeightWithSpacing() * 6});
            for (auto& projectName : editor.projects)
                if (!*ui.projFilter || projectName.find(ui.projFilter) != std::string::npos)
                    if (ImGui::Selectable(projectName.c_str()))
                        request_open_map(editor, renderer, ui, projectName);
            ImGui::EndChild();
            bool haveRef = tools_full(editor.settings) && editor.settings.wsOpen >= 0 &&
                           !editor.settings.workspaces[editor.settings.wsOpen].reference.empty();
            if (tools_full(editor.settings))
                theme::section_header("Evening / rain variants (0.69 day map + 0.47 weather)");
            if (tools_full(editor.settings) && !haveRef)
                ImGui::TextDisabled("needs a 0.47 folder (optional, File > Game folders)");
            // cli.py prints the variants as "variant <name>" lines into the log.
            if (haveRef && editor.variants.empty() && !editor.jobs.running && ImGui::Button("List missing variants")) {
                editor.variants.clear();
                size_t mark;
                {
                    std::lock_guard<std::mutex> lock(editor.log.mutex);
                    mark = editor.log.text.size();
                }
                run_cli(editor.settings, editor.log, editor.jobs, editor.tasks, "variants", "tool",
                        "List missing variants", [mark, &editor](int) {
                            std::lock_guard<std::mutex> lock(editor.log.mutex);
                            std::string out = editor.log.text.substr(mark);
                            size_t lineStart = 0, lineEnd;
                            while ((lineEnd = out.find('\n', lineStart)) != std::string::npos) {
                                std::string logLine = out.substr(lineStart, lineEnd - lineStart);
                                lineStart = lineEnd + 1;
                                if (logLine.rfind("variant ", 0) == 0)
                                    editor.variants.push_back(logLine.substr(8));
                            }
                        });
            }
            auto& pickedVariant = ui.pickedVariant;
            if (!editor.variants.empty()) {
                ImGui::SetNextItemWidth(theme::px(250));
                if (ImGui::BeginCombo(
                        "##v",
                        editor.variants[std::min<int>(pickedVariant, (int)editor.variants.size() - 1)].c_str())) {
                    for (int variantIndex = 0; variantIndex < (int)editor.variants.size(); variantIndex++)
                        if (ImGui::Selectable(editor.variants[variantIndex].c_str(), variantIndex == pickedVariant))
                            pickedVariant = variantIndex;
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                if (ImGui::Button("Create and open") && !editor.jobs.running) {
                    std::string variant = editor.variants[pickedVariant];
                    show_window(ui.showLog, kLogTitle);
                    run_cli(editor.settings, editor.log, editor.jobs, editor.tasks, "variant " + variant, "tool",
                            "Build " + variant, [variant, &editor, &renderer, &ui](int exitCode) {
                                if (exitCode == 0) {
                                    scan_lists(editor);
                                    open_project(editor, renderer, variant);
                                    ui.showOpen = false;
                                } else
                                    editor.log.status = "variant failed, see log";
                            });
                }
            }
            if (editor.jobs.running)
                ImGui::TextDisabled("working...");
        }
        ImGui::End();
    }
}
