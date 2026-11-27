#include "project/lists.h"
#include "app/editor.h"

// Indexed by level number (level_NN).
static const char* kLevelNames[] = {"",
                                    "Rudnya",
                                    "School",
                                    "Vostok",
                                    "Chemical Plant",
                                    "Tarakanovsky Fort",
                                    "Mamayev Kurgan",
                                    "Vector Laboratory",
                                    "Cologne Bridge",
                                    "London",
                                    "CNPP Cooling Tower",
                                    "Duga"};
ModelShelf model_shelf(const std::string& name) {
    auto has = [&](const char* part) {
        return name.find(part) != std::string::npos;
    };
    std::string top = name.substr(0, name.find('/')),
                rest = name.find('/') == std::string::npos ? "" : name.substr(name.find('/') + 1);
    std::string second = rest.substr(0, rest.find('/'));
    if (top == "import")
        return {"Imported", second};
    if (top == "weapons" || top == "item")
        return {"Gameplay items (not for maps)", top};
    if (top == "editor" || top == "test_object" || top == "environment" || top == "fx")
        return {"Editor, effects", top};
    if (has("terrain") || has("/background") || has("bkg") || has("bg_") || has("back_plane") || has("l7back") ||
        has("black_box"))
        return {"Terrain and far background", top == "level" ? second : top};
    if (top == "decals" || has("decal"))
        return {"Decals", second};
    if (top == "vehicle")
        return {"Vehicles", second.empty() ? "vehicles" : second};
    bool plant = top == "flora" || top == "flora2" || top == "forest";
    if (has("rock") || has("stone") || has("boulder") || has("rubble") || top == "debris")
        return {"Rocks, rubble, debris", top == "debris" ? "debris" : "rocks"};
    if (plant || has("tree") || has("bush") || has("grass") || has("pine") || has("birch") || has("willow") ||
        has("fern"))
        return {"Vegetation", has("anomal")                                                ? "anomaly growth"
                              : has("grass") || has("fern") || has("plant") || has("weed") ? "grass and plants"
                              : has("bush") || has("shrub")                                ? "bushes"
                              : has("tree") || has("pine") || has("birch") || has("willow") || has("forest") ? "trees"
                                                                                                             : second};
    if (top == "building")
        return {"Buildings", "town buildings"};
    if (top == "props" || top == "generic")
        return {"Props", second};
    if (top == "level") {  // shipped maps' own pieces: buildings, parts, set dressing
        int number = atoi(second.c_str());
        std::string map = number > 0 && number < 12 ? std::string(kLevelNames[number]) + " (" + second + ")" : second;
        return {"Map pieces", map};
    }
    return {"Other", top};
}

void scan_lists(Editor& editor) {
    std::set<std::string> projectNames;
    for (auto& [filePath, entry] : editor.vfs.files)
        if (filePath.rfind("projects/", 0) == 0 && filePath.size() > 15 &&
            filePath.compare(filePath.size() - 15, 15, "/client_project") == 0)
            projectNames.insert(filePath.substr(9, filePath.size() - 24));
    std::error_code ec;
    fs::path projectsFolder = editor.settings.overlay / "projects";
    if (fs::exists(projectsFolder, ec))
        for (auto& entry : fs::recursive_directory_iterator(projectsFolder, ec))
            if (entry.path().filename() == "client_project")
                projectNames.insert(fs::relative(entry.path().parent_path(), projectsFolder, ec).generic_u8string());
    editor.projects.assign(projectNames.begin(), projectNames.end());
}
