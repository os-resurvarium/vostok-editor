#include "ui/ui.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "project/workspace.h"
#include "render/renderer.h"

static void ws_table(Editor& editor, Renderer& renderer, UiState& ui) {
    if (!ImGui::BeginTable("ws", 3,
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp))
        return;
    for (int index = 0; index < (int)editor.settings.workspaces.size(); index++) {
        Workspace& workspace = editor.settings.workspaces[index];
        ImGui::PushID(index);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("%s%s", workspace.name.c_str(), index == editor.settings.wsOpen ? "  (open)" : "");
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", workspace.game.c_str());
        ImGui::TableNextColumn();
        if (ImGui::SmallButton("Open")) {
            if (editor.project.dirty && index != editor.settings.wsOpen)
                save_project(editor);
            open_workspace(editor, renderer, ui, index);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(ui.editWorkspace == index ? "Close settings" : "Settings"))
            ui.editWorkspace = ui.editWorkspace == index ? -1 : index;
        ImGui::SameLine();
        ImGui::BeginDisabled(index == editor.settings.wsOpen);
        if (ImGui::SmallButton("Remove")) {
            editor.settings.workspaces.erase(editor.settings.workspaces.begin() + index);
            if (editor.settings.wsOpen > index)
                editor.settings.wsOpen--;
            ui.editWorkspace = -1;
            save_settings(editor.settings);
            ImGui::EndDisabled();
            ImGui::PopID();
            break;
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// Its name is the install's folder name, made unique with a number.
static void ws_add(Settings& settings, const Renderer& renderer, UiState& ui) {
    if (!ImGui::Button("Add game folder..."))
        return;
    std::string pickedPath;
    if (!pick_path(renderer.window, pickedPath, true))
        return;
    std::string gameFolder = game_folder_of(pickedPath);
    if (gameFolder.empty()) {
        settings.wsError = "No resources.NN.db archives in " + pickedPath + " (or its game folder)";
        return;
    }
    Workspace workspace;
    workspace.game = gameFolder;
    workspace.bakeArgs = "--env min_auto_exposure_value=11 --env max_auto_exposure_value=11";
    fs::path gamePath = fs::u8path(gameFolder);
    workspace.name =
        (gamePath.filename() == "game" ? gamePath.parent_path().filename() : gamePath.filename()).u8string();
    std::string base = workspace.name;
    for (int suffix = 2; std::any_of(settings.workspaces.begin(), settings.workspaces.end(),
                                     [&](auto& existing) { return existing.name == workspace.name; });
         suffix++)
        workspace.name = base + " " + std::to_string(suffix);
    settings.workspaces.push_back(workspace);
    ui.editWorkspace = (int)settings.workspaces.size() - 1;
    settings.wsError.clear();
    save_settings(settings);
}

static void ws_path_row(HWND window, const char* label, std::string& value, bool folder, const char* help, int id,
                        bool& changed) {
    float browseWidth = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(-browseWidth - ImGui::CalcTextSize(label).x - 30);
    changed |= ImGui::InputText(label, &value);
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        if (pick_path(window, value, folder))
            changed = true;
    }
    if (help)
        ImGui::TextDisabled("%s", help);
    ImGui::PopID();
}

static void ws_settings(Settings& settings, const Renderer& renderer, const UiState& ui) {
    if (ui.editWorkspace < 0 || ui.editWorkspace >= (int)settings.workspaces.size())
        return;
    Workspace& workspace = settings.workspaces[ui.editWorkspace];
    HWND window = renderer.window;
    bool changed = false;
    theme::section_header(("Settings of " + workspace.name).c_str());
    ImGui::BeginDisabled(ui.editWorkspace == settings.wsOpen);  // switch away first: paths of the open one stay put
    ImGui::SetNextItemWidth(theme::px(300));
    changed |= ImGui::InputText("name", &workspace.name);
    ws_path_row(window, "game folder", workspace.game, true, nullptr, 1, changed);
    ws_path_row(window, "0.47 reference", workspace.reference, true,
                "a 0.47 game folder: meshes from 0.47, evening / rain variants, the colour grading Bake applies "
                "(optional)",
                2, changed);
    if (ImGui::BeginCombo("##ref", "use another game folder as reference")) {
        for (auto& other : settings.workspaces)
            if (&other != &workspace && ImGui::Selectable(other.name.c_str())) {
                workspace.reference = other.game;
                changed = true;
            }
        ImGui::EndCombo();
    }
    ws_path_row(window, "test copy", workspace.install, true,
                "where Bake builds the playable test copy: a new, empty folder of its own. NEVER a game "
                "installation - files there are overwritten and cannot be restored",
                3, changed);
    ws_path_row(window, "project data", workspace.data, true,
                ("edits and caches; empty = " + ws_data(settings, Workspace{workspace.name}).u8string()).c_str(), 4,
                changed);
    ImGui::SetNextItemWidth(-140);
    changed |= ImGui::InputText("bake options", &workspace.bakeArgs);
    ImGui::TextDisabled("build.py arguments, e.g. --env min_auto_exposure_value=11");
    ws_path_row(window, "checksum table", workspace.checksums, false,
                "test server's map_checksums.json to update on bake (optional)", 5, changed);
    ImGui::EndDisabled();
    if (ui.editWorkspace == settings.wsOpen)
        ImGui::TextDisabled("This game folder is open: switch to another one to change its paths.");
    if (changed)
        save_settings(settings);
}

static void ws_tools(Settings& settings, const Renderer& renderer) {
    ImGui::SetNextItemWidth(theme::px(560));
    bool changed = ImGui::InputTextWithHint(
        "##toolsdir", "found automatically - or name the folder that holds the tools folder", &settings.toolsDir);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##toolsdir") && pick_path(renderer.window, settings.toolsDir, true))
        changed = true;
    ImGui::SameLine();
    ImGui::TextUnformatted("Tools folder");
    if (changed && !settings.toolsFromCli) {
        apply_tools_dir(settings);
        save_settings(settings);
    }
    if (tools_ok(settings.root))
        ImGui::TextDisabled("helper tools in use: %s%s", settings.root.u8string().c_str(),
                            !settings.toolsDir.empty() && settings.root != fs::u8path(settings.toolsDir)
                                ? "   (the folder above has no tools: using the one found)"
                                : "");
    else
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT),
                           "No helper tools found: choose the folder that holds the tools "
                           "folder of the editor. Without it Bake does not work.");
}

void ui_workspaces(Editor& editor, Renderer& renderer, UiState& ui) {
    if (!ui.showWorkspaces)
        return;
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(io.DisplaySize.x - 40, 900.f * ImGui::GetFontSize() / 13.f), 0},
                             ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::Begin("Game folders", editor.settings.wsOpen >= 0 ? &open : nullptr, ImGuiWindowFlags_NoCollapse)) {
        if (ImGui::IsWindowAppearing())
            ImGui::SetWindowFocus();
        ImGui::TextWrapped("Choose the game folders to work on. Each one is a separate project with its own edits. "
                           "Game files are only read; edits go to the project's own folder. Bake writes a separate "
                           "test copy folder that you choose: "
                           "never point it at a game installation, its files would be overwritten for good.");
        ws_table(editor, renderer, ui);
        if (editor.settings.workspaces.empty())
            theme::warning("No game folder yet: add one (the Survarium install or its game folder).");
        ws_add(editor.settings, renderer, ui);
        if (!editor.settings.wsError.empty())
            ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "%s", editor.settings.wsError.c_str());
        ws_settings(editor.settings, renderer, ui);
        ImGui::Separator();
        ws_tools(editor.settings, renderer);
        ImGui::SetNextItemWidth(theme::px(240));
        if (ImGui::InputText("Python command", &editor.settings.python))
            save_settings(editor.settings);
        ImGui::SameLine();
        ImGui::TextDisabled(tools_full(editor.settings) ? "(for Bake and weather variants)" : "(for Bake)");
        if (ImGui::Checkbox("At start, open the last game folder without asking", &editor.settings.autoOpenLast))
            save_settings(editor.settings);
        ImGui::TextDisabled("Vostok Editor %s - by Dunnyel and his friend Claude", VOSTOK_VERSION);
        ImGui::TextDisabled("settings: %s", editor.settings.settingsFile.u8string().c_str());
    }
    ImGui::End();
    if (!open)
        ui.showWorkspaces = false;
}
