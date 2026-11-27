// Files are written by the library's writer thread; renaming and deleting wait for it first.
#include "browser/prefab_library.h"
#include "game/model_read.h"
#include "project/project.h"

static const char* const kPrefabExtension = ".vprefab";
static const char* const kPictureExtension = ".dds";
// A starter catalog's JSON file and the catalog it becomes.
struct StarterCatalog {
    const char* file;
    const char* catalog;
};
static const StarterCatalog kStarterCatalogs[] = {{"prefabs_buildings.json", "Buildings"},
                                                  {"prefabs_landmarks.json", "Landmarks"},
                                                  {"prefabs_rudnya.json", "Rudnya"}};

// FNV-1a: changes when the prefab does.
static uint64_t text_stamp(const std::string& text) {
    uint64_t hash = 14695981039346656037ull;
    for (char letter : text)
        hash = (hash ^ (uint8_t)letter) * 1099511628211ull;
    return hash;
}
std::string prefab_id(const std::string& catalog, const std::string& name) {
    return catalog + "/" + name;
}
std::string prefab_catalog(const std::string& id) {
    return id.substr(0, id.find('/'));
}
std::string prefab_name(const std::string& id) {
    size_t slash = id.find('/');
    return slash == std::string::npos ? id : id.substr(slash + 1);
}
// Empty when the text can be a prefab's name or catalog (a file or folder name).
std::string prefab_name_problem(const std::string& name) {
    if (name.empty())
        return "a name is needed";
    if (name.find_first_of("\\/:*?\"<>|") != std::string::npos ||
        std::any_of(name.begin(), name.end(), [](char letter) { return (unsigned char)letter < 0x20; }))
        return "a name cannot hold \\ / : * ? \" < > |";
    if (name.front() == ' ' || name.back() == ' ' || name.front() == '.' || name.back() == '.')
        return "a name cannot begin or end with a space or a dot";
    return "";
}
fs::path prefab_picture(const fs::path& file) {
    fs::path picture = file;
    return picture.replace_extension(kPictureExtension);
}
static fs::path prefab_file(const PrefabLibrary& library, const std::string& id) {
    return library.folder / fs::u8path(prefab_catalog(id)) / fs::u8path(prefab_name(id) + kPrefabExtension);
}
static std::vector<PrefabEntry>::iterator entry_of(PrefabLibrary& library, const std::string& id) {
    auto found =
        std::lower_bound(library.entries.begin(), library.entries.end(), id,
                         [](const PrefabEntry& entry, const std::string& wanted) { return entry.id < wanted; });
    return found != library.entries.end() && found->id == id ? found : library.entries.end();
}
const PrefabEntry* find_prefab(const PrefabLibrary& library, const std::string& id) {
    auto found = entry_of(const_cast<PrefabLibrary&>(library), id);
    return found == library.entries.end() ? nullptr : &*found;
}
// Keeps id order, replacing an entry of the same id.
static void keep_entry(PrefabLibrary& library, PrefabEntry entry) {
    auto at = std::lower_bound(library.entries.begin(), library.entries.end(), entry.id,
                               [](const PrefabEntry& kept, const std::string& wanted) { return kept.id < wanted; });
    if (at != library.entries.end() && at->id == entry.id)
        *at = std::move(entry);
    else
        library.entries.insert(at, std::move(entry));
    library.revision++;
}

static bc::Node vector_field(const char* name, const JVal& values, double fallback) {
    bc::Node field;
    field.name = name;
    field.hash = bc::name_hash(name);
    field.type = bc::F3;
    field.data.resize(12);
    for (size_t axis = 0; axis < 3; axis++)
        field.floats()[axis] = (float)values[axis].as_double(fallback);
    field.count = 12;
    return field;
}
// Transforms are relative to the pivot (the anchor's floor centre at its lowest point). "collision" turns on both
// collision kinds; the model's own kinds decide which are placed.
Prefab starter_prefab(const JVal& item) {
    Prefab prefab;
    std::string source = item["source"].text;
    prefab.author = "tools/prefabs.py";
    prefab.description =
        "Cut from " + source + " by tools/prefabs.py: " + item["anchor"].text + " with what stands around it";
    prefab.tags = {"starter", source};
    for (const JVal& object : item["objects"].items) {
        PrefabObject placed;
        placed.key = std::to_string(prefab.objects.size() + 1);
        placed.list = L_VISUAL;
        bool collide = object["collision"].type != JVal::BOOL || object["collision"].number != 0;
        placed.collision = {collide, collide};
        placed.node.type = bc::TABLE;
        placed.node.kids.push_back(vector_field("rotation", object["r"], 0));
        placed.node.kids.push_back(vector_field("scale", object["s"], 1));
        bc::Node model;
        model.name = "model_name";
        model.hash = bc::name_hash(model.name);
        model.type = bc::STRING;
        model.set_text(object["model"].text);
        placed.node.kids.push_back(model);
        placed.node.kids.push_back(vector_field("position", object["p"], 0));
        placed.node.count = (uint16_t)placed.node.kids.size();
        prefab.objects.push_back(std::move(placed));
    }
    return prefab;
}
// The prefabs folder is made even when no catalog is found, so this runs once.
static void import_starter(PrefabLibrary& library, const fs::path& starterFolder) {
    std::error_code error;
    fs::create_directories(library.folder, error);
    int made = 0;
    for (const StarterCatalog& catalog : kStarterCatalogs) {
        std::vector<uint8_t> bytes;
        if (!file_bytes(starterFolder / catalog.file, bytes))
            continue;
        JVal root;
        const char* cursor = (const char*)bytes.data();
        if (!json_parse(cursor, cursor + bytes.size(), root))
            continue;
        std::string problem;
        for (const JVal& item : root.items)
            if (prefab_name_problem(item["name"].text).empty() &&
                library_save(library, prefab_id(catalog.catalog, item["name"].text), starter_prefab(item), problem))
                made++;
    }
    library.report = made ? "starter library made: " + std::to_string(made) + " prefabs"
                          : "no starter catalogs in " + starterFolder.u8string();
}
// One subfolder per catalog. A picture older than its prefab file (changed outside the editor) is removed, so it is
// made again; a file that cannot be read is named in the report.
static void read_folder(PrefabLibrary& library) {
    std::error_code error;
    for (const fs::directory_entry& catalog : fs::directory_iterator(library.folder, error)) {
        if (!catalog.is_directory(error))
            continue;
        for (const fs::directory_entry& file : fs::directory_iterator(catalog.path(), error)) {
            if (file.path().extension() != kPrefabExtension)
                continue;
            std::vector<uint8_t> bytes;
            file_bytes(file.path(), bytes);
            std::string text(bytes.begin(), bytes.end()), problem;
            PrefabEntry entry{prefab_id(catalog.path().filename().u8string(), file.path().stem().u8string()),
                              {},
                              file.path(),
                              text_stamp(text)};
            if (!parse_prefab(text, entry.prefab, problem)) {
                library.report += (library.report.empty() ? "" : "; ") + entry.id + ": " + problem;
                continue;
            }
            fs::path picture = prefab_picture(file.path());
            if (fs::exists(picture, error) && fs::last_write_time(picture, error) < file.last_write_time(error))
                fs::remove(picture, error);
            keep_entry(library, std::move(entry));
        }
    }
}
// Makes the starter library when the folder does not exist yet; false when this folder is open already.
bool library_open(PrefabLibrary& library, const fs::path& folder, const fs::path& starterFolder) {
    if (library.folder == folder)
        return false;
    library.writer.wait();
    library.folder = folder;
    library.entries.clear();
    library.report.clear();
    library.revision++;
    std::error_code error;
    if (!fs::exists(folder, error))
        import_starter(library, starterFolder);
    else
        read_folder(library);
    return true;
}

// Its old picture is removed so a new one is made. False (with the reason) when the id is not a valid catalog and
// name.
bool library_save(PrefabLibrary& library, const std::string& id, const Prefab& prefab, std::string& error) {
    error = prefab_name_problem(prefab_catalog(id));
    if (error.empty())
        error = prefab_name_problem(prefab_name(id));
    if (!error.empty() || library.folder.empty())
        return false;
    std::string text = prefab_text(prefab);
    fs::path file = prefab_file(library, id);
    std::error_code removeError;
    fs::remove(prefab_picture(file), removeError);
    library.writer.write(file, std::vector<uint8_t>(text.begin(), text.end()));
    keep_entry(library, {id, prefab, file, text_stamp(text)});
    return true;
}
// Moves its file and picture, possibly into another catalog; false when the new id is taken or not valid.
bool library_rename(PrefabLibrary& library, const std::string& from, const std::string& to, std::string& error) {
    auto found = entry_of(library, from);
    error = prefab_name_problem(prefab_catalog(to));
    if (error.empty())
        error = prefab_name_problem(prefab_name(to));
    if (error.empty() && (found == library.entries.end() || find_prefab(library, to)))
        error = found == library.entries.end() ? "no prefab " + from : "a prefab " + to + " exists already";
    if (!error.empty())
        return false;
    library.writer.wait();
    fs::path file = prefab_file(library, to);
    std::error_code fileError;
    fs::create_directories(file.parent_path(), fileError);
    fs::rename(found->file, file, fileError);
    if (fileError) {
        error = "cannot move " + found->file.u8string() + ": " + fileError.message();
        return false;
    }
    fs::rename(prefab_picture(found->file), prefab_picture(file), fileError);
    fs::remove(found->file.parent_path(), fileError);  // the old catalog's folder, when it is empty now
    PrefabEntry entry = std::move(*found);
    library.entries.erase(found);
    entry.id = to;
    entry.file = file;
    keep_entry(library, std::move(entry));
    return true;
}
// Also removes its catalog's folder when it is empty then.
bool library_delete(PrefabLibrary& library, const std::string& id, std::string& error) {
    auto found = entry_of(library, id);
    if (found == library.entries.end()) {
        error = "no prefab " + id;
        return false;
    }
    library.writer.wait();
    std::error_code fileError;
    fs::remove(found->file, fileError);
    fs::remove(prefab_picture(found->file), fileError);
    fs::remove(found->file.parent_path(), fileError);
    library.entries.erase(found);
    library.revision++;
    return true;
}
