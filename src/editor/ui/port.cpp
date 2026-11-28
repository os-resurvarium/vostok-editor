#include "ui/ui.h"
#include "app/editor.h"
#include "project/lists.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "ui/panel_titles.h"

void ui_port(Editor& editor, Renderer& renderer, UiState& ui) {
    if (ui.showPort) {
        auto& sources = ui.sources;
        auto& pickedSource = ui.pickedSource;
        auto& saveAs = ui.saveAs;
        ImGui::SetNextWindowSize({theme::px(560), theme::px(460)}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(kPortTitle, &ui.showPort)) {
            ImGui::TextWrapped("Maps the 0.47 folder has and this game lacks. Porting converts the project to 0.69's "
                               "schema, keeps 0.69's own light bake for every probe and fill light that still exists "
                               "(same object), converts the other probes from 0.47's bake, and converts the models, "
                               "materials and textures 0.69 lacks. The environment is the 0.69 map's own unless you "
                               "choose 0.47's weather below. The result goes into this game folder's edits; the log "
                               "has the full report. Evening / rain versions of maps 0.69 has are in File > Open "
                               "project.");
            ImGui::Checkbox("Use the 0.47 map's weather (sun position, fog, sun and fog colours)", &ui.portWeather047);
            // cli.py prints the maps as "source <name>" lines into the log.
            if (!editor.jobs.running && ImGui::Button(sources.empty() ? "List maps to port" : "Refresh")) {
                sources.clear();
                size_t mark;
                {
                    std::lock_guard<std::mutex> lock(editor.log.mutex);
                    mark = editor.log.text.size();
                }
                run_cli(editor.settings, editor.log, editor.jobs, editor.tasks, "portlist", "tool", "List maps to port",
                        [mark, &editor, &ui](int) {
                            std::lock_guard<std::mutex> lock(editor.log.mutex);
                            std::string out = editor.log.text.substr(mark);
                            size_t lineStart = 0, lineEnd;
                            while ((lineEnd = out.find('\n', lineStart)) != std::string::npos) {
                                std::string logLine = out.substr(lineStart, lineEnd - lineStart);
                                lineStart = lineEnd + 1;
                                // Runs later: the state itself, no capture.
                                if (logLine.rfind("source ", 0) == 0)
                                    ui.sources.push_back(logLine.substr(7));
                            }
                        });
            }
            if (editor.jobs.running) {
                ImGui::SameLine();
                ImGui::TextDisabled("working...");
            }
            ImGui::BeginChild("srcs", {0, -ImGui::GetFrameHeightWithSpacing() * 2});
            for (int sourceIndex = 0; sourceIndex < (int)sources.size(); sourceIndex++)
                if (ImGui::Selectable(sources[sourceIndex].c_str(), pickedSource == sourceIndex)) {
                    pickedSource = sourceIndex;
                    snprintf(saveAs, sizeof saveAs, "%s", sources[sourceIndex].c_str());
                }
            ImGui::EndChild();
            ImGui::SetNextItemWidth(theme::px(260));
            ImGui::InputText("save as", saveAs, sizeof saveAs);
            ImGui::SameLine();
            if (ImGui::Button("Port and open") && pickedSource >= 0 && !editor.jobs.running && strchr(saveAs, '/')) {
                std::string source = sources[pickedSource], destination = saveAs;
                show_window(ui.showLog, kLogTitle);
                std::string args = "port " + source + " " + destination + (ui.portWeather047 ? " --weather047" : "");
                run_cli(editor.settings, editor.log, editor.jobs, editor.tasks, args, "tool", "Port " + source,
                        [destination, &editor, &renderer, &ui](int exitCode) {
                            if (exitCode == 0) {
                                scan_lists(editor);
                                open_project(editor, renderer, destination);
                                renderer.view.lightCheck = true;
                                ui.checkNow = true;
                                ui.showPort = false;
                            } else
                                editor.log.status = "port failed, see log";
                        });
            }
        }
        ImGui::End();
    }
}
