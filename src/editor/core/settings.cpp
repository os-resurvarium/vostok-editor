#include "core/settings.h"
#include "project/pipeline.h"
#include "render/scene.h"

bool tools_ok(const fs::path& folder) {
    std::error_code ec;
    return !folder.empty() && fs::exists(folder / "tools" / "bake.py", ec);
}
// The full tools (tools/cli.py) are needed for porting, weather variants and the 0.47 look bake.
bool tools_full(const Settings& settings) {
    std::error_code ec;
    return fs::exists(settings.root / "tools" / "cli.py", ec);
}
void apply_tools_dir(Settings& settings) {
    if (!settings.toolsDir.empty() && tools_ok(fs::u8path(settings.toolsDir))) {
        settings.root = fs::u8path(settings.toolsDir);
        return;
    }
    for (fs::path folder = settings.exeDir; !folder.empty() && folder != folder.root_path();
         folder = folder.parent_path())
        if (tools_ok(folder)) {
            settings.root = folder;
            return;
        }
    settings.root = settings.exeDir;
}
bool has_archives(const fs::path& folder) {
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(folder, ec)) {
        std::string fileName = entry.path().filename().string();
        if (fileName.rfind("resources.", 0) == 0 && fileName.size() > 13 &&
            fileName.compare(fileName.size() - 3, 3, ".db") == 0)
            return true;
    }
    return false;
}
std::string game_folder_of(const std::string& picked) {
    if (picked.empty())
        return "";
    fs::path folder = fs::u8path(picked);
    if (has_archives(folder))
        return picked;
    if (has_archives(folder / "game"))
        return (folder / "game").u8string();
    return "";
}
static std::string safe_name(std::string name) {
    for (auto& character : name)
        if (!isalnum((unsigned char)character) && character != '-' && character != '_' && character != '.')
            character = '_';
    return name.empty() ? "game" : name;
}
fs::path ws_data(Settings& settings, const Workspace& workspace) {
    return workspace.data.empty() ? settings.settingsDir / "workspaces" / safe_name(workspace.name)
                                  : fs::u8path(workspace.data);
}

void save_settings(const Settings& settings) {
    std::string text =
        "# Vostok Editor: settings and game folders (one [workspace] block each)\npython=" + settings.python +
        "\ntools=" + (settings.toolsFromCli ? "" : settings.toolsDir) +
        "\nauto_open_last=" + (settings.autoOpenLast ? "1" : "0") + "\nlast=" + settings.lastWs +
        "\nautosave_minutes=" + std::to_string(settings.autosaveMinutes) +
        "\nautosave_keep=" + std::to_string(settings.autosaveKeep) +
        "\nplay_intro_seen=" + (settings.playIntroSeen ? "1" : "0") +
        "\npivot=" + (settings.pivotAtOrigin ? "origin" : "centre") +
        "\nui_scale=" + (settings.uiScale > 0 ? std::to_string(settings.uiScale) : "auto") + "\n";
    for (const auto& [command, key] : settings.keyBindings)
        text += "key." + command + "=" + key + "\n";
    for (const std::string& recent : settings.recentProjects)
        text += "recent_project=" + recent + "\n";
    for (const std::string& pick : settings.recentPicks)
        text += "recent_pick=" + pick + "\n";
    for (auto& workspace : settings.workspaces)
        text += "\n[workspace]\nname=" + workspace.name + "\ngame=" + workspace.game +
                "\nreference=" + workspace.reference + "\ninstall=" + workspace.install + "\ndata=" + workspace.data +
                "\nbake_args=" + workspace.bakeArgs + "\nchecksums=" + workspace.checksums + "\n";
    std::error_code ec;
    fs::create_directories(settings.settingsFile.parent_path(), ec);
    if (FILE* file = _wfopen(settings.settingsFile.c_str(), L"wb")) {
        fwrite(text.data(), 1, text.size(), file);
        fclose(file);
    }
}
static void load_editor_setting(Settings& settings, const std::string& key, const std::string& value) {
    if (key == "autosave_minutes")
        settings.autosaveMinutes = std::max(0, atoi(value.c_str()));
    else if (key == "autosave_keep")
        settings.autosaveKeep = std::max(1, atoi(value.c_str()));
    else if (key == "play_intro_seen")
        settings.playIntroSeen = value == "1";
    else if (key == "pivot")
        settings.pivotAtOrigin = value == "origin";
    else if (key == "ui_scale")
        settings.uiScale = value == "auto" ? 0 : std::clamp((float)atof(value.c_str()), 0.5f, 4.f);
    else if (key.rfind("key.", 0) == 0)
        settings.keyBindings[key.substr(4)] = value;
    else if (key == "recent_project")
        settings.recentProjects.push_back(value);
    else if (key == "recent_pick")
        settings.recentPicks.push_back(value);
}
void push_recent(std::vector<std::string>& list, const std::string& entry, size_t keep) {
    list.erase(std::remove(list.begin(), list.end(), entry), list.end());
    list.insert(list.begin(), entry);
    if (list.size() > keep)
        list.resize(keep);
}
bool load_settings(Settings& settings) {
    FILE* file = _wfopen(settings.settingsFile.c_str(), L"rb");
    if (!file)
        return false;
    std::string all;
    char buf[4096];
    size_t count;
    while ((count = fread(buf, 1, sizeof buf, file)) > 0)
        all.append(buf, count);
    fclose(file);
    settings.workspaces.clear();
    settings.keyBindings.clear();
    settings.recentProjects.clear();
    settings.recentPicks.clear();
    bool inWs = false;
    size_t lineStart = 0;
    while (lineStart < all.size()) {
        size_t lineEnd = all.find('\n', lineStart);
        if (lineEnd == std::string::npos)
            lineEnd = all.size();
        std::string line = all.substr(lineStart, lineEnd - lineStart);
        lineStart = lineEnd + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        if (line == "[workspace]") {
            settings.workspaces.push_back({});
            inWs = true;
            continue;
        }
        size_t equals = line.find('=');
        if (equals == std::string::npos)
            continue;
        std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        if (!inWs) {
            if (key == "python")
                settings.python = value;
            else if (key == "tools") {
                if (!settings.toolsFromCli) {
                    settings.toolsDir = value;
                    apply_tools_dir(settings);
                }
            } else if (key == "auto_open_last")
                settings.autoOpenLast = value == "1";
            else if (key == "last")
                settings.lastWs = value;
            else
                load_editor_setting(settings, key, value);
            continue;
        }
        Workspace& workspace = settings.workspaces.back();
        if (key == "name")
            workspace.name = value;
        else if (key == "game")
            workspace.game = value;
        else if (key == "reference")
            workspace.reference = value;
        else if (key == "install")
            workspace.install = value;
        else if (key == "data")
            workspace.data = value;
        else if (key == "bake_args")
            workspace.bakeArgs = value;
        else if (key == "checksums")
            workspace.checksums = value;
    }
    return true;
}
std::vector<std::string> find_steam_games() {
    std::vector<fs::path> libs;
    std::vector<std::string> out;
    wchar_t buf[1024];
    DWORD bufferSize = sizeof buf;
    // The Steam folder itself is the first library; libraryfolders.vdf lists the others.
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buf,
                     &bufferSize) == ERROR_SUCCESS) {
        fs::path steamPath = buf;
        libs.push_back(steamPath);
        if (FILE* file = _wfopen((steamPath / "steamapps" / "libraryfolders.vdf").c_str(), L"rb")) {
            std::string all;
            char chunk[4096];
            size_t count;
            while ((count = fread(chunk, 1, sizeof chunk, file)) > 0)
                all.append(chunk, count);
            fclose(file);
            size_t at = 0;
            // Each "path" value has its backslashes doubled.
            while ((at = all.find("\"path\"", at)) != std::string::npos) {
                size_t quoteStart = all.find('"', at + 6),
                       quoteEnd = quoteStart == std::string::npos ? quoteStart : all.find('"', quoteStart + 1);
                at += 6;
                if (quoteEnd == std::string::npos)
                    break;
                std::string quoted = all.substr(quoteStart + 1, quoteEnd - quoteStart - 1), unescaped;
                for (size_t index = 0; index < quoted.size(); index++) {
                    if (quoted[index] == '\\' && index + 1 < quoted.size() && quoted[index + 1] == '\\')
                        index++;
                    unescaped += quoted[index];
                }
                libs.push_back(fs::u8path(unescaped));
            }
        }
    }
    for (auto& library : libs) {
        fs::path gameFolder = library / "steamapps" / "common" / "Survarium" / "game";
        std::error_code ec;
        if (!has_archives(gameFolder))
            continue;
        std::string canonical = fs::weakly_canonical(gameFolder, ec).u8string();
        if (std::find(out.begin(), out.end(), canonical) == out.end())
            out.push_back(canonical);
    }
    return out;
}
void first_run_defaults(Settings& settings) {
#ifdef VOSTOK_RELEASE
    for (auto& gameFolder : find_steam_games()) {
        Workspace workspace;
        workspace.name = "Survarium (Steam)";
        workspace.game = gameFolder;
        settings.workspaces.push_back(workspace);
    }
#else  // the development repository
    std::string bake = "--env min_auto_exposure_value=11 --env max_auto_exposure_value=11";
    std::error_code ec;
    bool repo = fs::exists(settings.root / "work", ec);
    std::string ref =
        repo && has_archives(settings.root / "game047" / "game") ? (settings.root / "game047" / "game").u8string() : "";
    for (auto& gameFolder : find_steam_games()) {
        Workspace workspace;
        workspace.name = "Survarium (Steam)";
        workspace.game = gameFolder;
        workspace.bakeArgs = bake;
        workspace.reference = ref;
        if (repo) {  // keep the edits, cache and test copy made so far
            workspace.data = (settings.root / "work").u8string();
            workspace.bakeArgs = bake + " --add-map level_01/rain_tdm --add-map level_01/evn_tdm";
        }
        settings.workspaces.push_back(workspace);
    }
    if (!ref.empty()) {
        Workspace workspace;
        workspace.name = "Survarium 0.47b2";
        workspace.game = ref;
        settings.workspaces.push_back(workspace);
    }
#endif
}

// io: the start path in, the picked path out; false when nothing was picked.
bool pick_path(HWND owner, std::string& io, bool folder) {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return false;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
    if (!io.empty()) {
        IShellItem* startItem = nullptr;
        fs::path start = fs::u8path(io);
        if (!folder)
            start = start.parent_path();
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&startItem)))) {
            dialog->SetFolder(startItem);
            startItem->Release();
        }
    }
    bool ok = false;
    if (SUCCEEDED(dialog->Show(owner))) {
        IShellItem* result = nullptr;
        if (SUCCEEDED(dialog->GetResult(&result))) {
            PWSTR pathText = nullptr;
            if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &pathText))) {
                io = fs::path(pathText).u8string();
                CoTaskMemFree(pathText);
                ok = true;
            }
            result->Release();
        }
    }
    dialog->Release();
    return ok;
}
