#include "project/autosave.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"
#include "tools/terrain_sculpt.h"
#include <sys/stat.h>

static const char* const kAutosaveSuffix = ".vautosave";
static const char* const kFormatLine = "vautosave 1";
// Enough for an autosave's header; listing reads only this much.
static const size_t kHeaderBytes = 4096;

std::string autosave_folder_name(const std::string& map) {
    std::string folder = map;
    std::replace(folder.begin(), folder.end(), '/', '+');
    std::replace(folder.begin(), folder.end(), '\\', '+');
    return folder;
}
// Local time, zero-padded so the names sort by time.
std::string autosave_file_name(int64_t unixMilliseconds) {
    time_t seconds = (time_t)(unixMilliseconds / 1000);
    tm local{};
    localtime_s(&local, &seconds);
    char name[64];
    snprintf(name, sizeof name, "%04d%02d%02d-%02d%02d%02d-%03d%s", local.tm_year + 1900, local.tm_mon + 1,
             local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, (int)(unixMilliseconds % 1000), kAutosaveSuffix);
    return name;
}
std::vector<std::string> autosaves_to_drop(std::vector<std::string> names, size_t keep) {
    size_t suffixLength = strlen(kAutosaveSuffix);
    names.erase(std::remove_if(names.begin(), names.end(),
                               [&](const std::string& name) {
                                   return name.size() <= suffixLength ||
                                          name.compare(name.size() - suffixLength, suffixLength, kAutosaveSuffix) != 0;
                               }),
                names.end());
    std::sort(names.begin(), names.end());
    if (names.size() <= keep)
        return {};
    return std::vector<std::string>(names.begin(), names.end() - (std::ptrdiff_t)keep);
}
std::vector<uint8_t> encode_autosave(const AutosaveFile& autosave) {
    std::string header = std::string(kFormatLine) + "\nmap " + autosave.map + "\ntime " +
                         std::to_string(autosave.time) + "\nfiles " + std::to_string(autosave.files.size()) + "\n";
    std::vector<uint8_t> bytes(header.begin(), header.end());
    for (const auto& [path, fileBytes] : autosave.files) {
        std::string line = "file " + std::to_string(fileBytes.size()) + " " + path + "\n";
        bytes.insert(bytes.end(), line.begin(), line.end());
        bytes.insert(bytes.end(), fileBytes.begin(), fileBytes.end());
        bytes.push_back('\n');
    }
    return bytes;
}
static bool next_line(const std::vector<uint8_t>& bytes, size_t& at, std::string& line) {
    auto end = std::find(bytes.begin() + (std::ptrdiff_t)at, bytes.end(), (uint8_t)'\n');
    if (end == bytes.end())
        return false;
    line.assign(bytes.begin() + (std::ptrdiff_t)at, end);
    at = (size_t)(end - bytes.begin()) + 1;
    return true;
}
bool decode_autosave(const std::vector<uint8_t>& bytes, AutosaveFile& autosave, bool headerOnly) {
    size_t at = 0;
    std::string format, map, time, count;
    if (!next_line(bytes, at, format) || format != kFormatLine || !next_line(bytes, at, map) ||
        map.rfind("map ", 0) != 0 || !next_line(bytes, at, time) || time.rfind("time ", 0) != 0 ||
        !next_line(bytes, at, count) || count.rfind("files ", 0) != 0)
        return false;
    autosave.map = map.substr(4);
    autosave.time = _atoi64(time.c_str() + 5);
    autosave.files.clear();
    if (headerOnly)
        return true;
    for (int file = atoi(count.c_str() + 6); file > 0; file--) {
        std::string line;
        if (!next_line(bytes, at, line) || line.rfind("file ", 0) != 0)
            return false;
        size_t space = line.find(' ', 5);
        size_t size = (size_t)_atoi64(line.c_str() + 5);
        if (space == std::string::npos || at + size + 1 > bytes.size())
            return false;
        autosave.files.push_back(
            {line.substr(space + 1),
             std::vector<uint8_t>(bytes.begin() + (std::ptrdiff_t)at, bytes.begin() + (std::ptrdiff_t)(at + size))});
        at += size + 1;
    }
    return true;
}

fs::path autosave_root(const fs::path& overlay) {
    return overlay.parent_path() / "autosave";
}
Autosaver::~Autosaver() {
    if (writer.joinable())
        writer.join();
}
void autosave_wait(Autosaver& autosaver) {
    if (autosaver.writer.joinable())
        autosaver.writer.join();
}
static bool write_whole(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write((const char*)bytes.data(), (std::streamsize)bytes.size());
    return (bool)out;
}
static void rotate(const fs::path& folder, size_t keep) {
    std::vector<std::string> names;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error))
        names.push_back(entry.path().filename().u8string());
    for (const std::string& name : autosaves_to_drop(names, keep))
        fs::remove(folder / fs::u8path(name), error);
}
// Written as .tmp and renamed, so a crash while writing leaves the older autosaves whole.
static void write_autosave(Autosaver* autosaver, bc::Node tree, AutosaveFile autosave, fs::path target, size_t keep) {
    auto started = std::chrono::steady_clock::now();
    std::string report;
    std::vector<uint8_t> bytes;
    try {
        autosave.files.insert(autosave.files.begin(), {"projects/" + autosave.map + "/client_project", bc::dump(tree)});
        bytes = encode_autosave(autosave);
        std::error_code error;
        fs::create_directories(target.parent_path(), error);
        fs::path temporary = target;
        temporary += ".tmp";
        bool written = write_whole(temporary, bytes) && MoveFileExW(temporary.c_str(), target.c_str(),
                                                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        rotate(target.parent_path(), keep);
        report = written ? "autosaved " + autosave.map : "autosave failed: cannot write " + target.u8string();
    } catch (std::exception& problem) {
        report = std::string("autosave failed: ") + problem.what();
    }
    std::lock_guard<std::mutex> lock(autosaver->mutex);
    autosaver->report = report;
    autosaver->bytes = bytes.size();
    autosaver->writeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
}
static int64_t unix_milliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}
// The frame only copies the tree and ground files; the thread encodes and writes them.
bool autosave_now(Editor& editor) {
    Autosaver& autosaver = editor.autosaver;
    if (!editor.project.loaded)
        return false;
    {
        std::lock_guard<std::mutex> lock(autosaver.mutex);
        if (autosaver.writer.joinable() && autosaver.report.empty())
            return false;  // still writing
    }
    autosave_wait(autosaver);
    auto started = std::chrono::steady_clock::now();
    int64_t now = unix_milliseconds();
    AutosaveFile autosave;
    autosave.map = editor.project.name;
    autosave.time = now / 1000;
    bc::Node tree = editor.project.root;
    for (const std::string& path : editor.terrain.dirty)
        if (auto file = editor.vfs.mem.find(path); file != editor.vfs.mem.end())
            autosave.files.push_back(*file);
    autosaver.copyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    autosaver.report.clear();
    autosaver.reportShown = false;
    autosaver.savedRevision = editor.project.history.revision;
    autosaver.savedMap = editor.project.name;
    fs::path target = autosave_root(editor.settings.overlay) / fs::u8path(autosave_folder_name(autosave.map)) /
                      autosave_file_name(now);
    size_t keep = (size_t)std::max(1, editor.settings.autosaveKeep);
    autosaver.writer = std::thread(write_autosave, &autosaver, std::move(tree), std::move(autosave), target, keep);
    return true;
}
void autosave_tick(Editor& editor) {
    Autosaver& autosaver = editor.autosaver;
    const Project& project = editor.project;
    {
        std::lock_guard<std::mutex> lock(autosaver.mutex);
        if (!autosaver.report.empty() && !autosaver.reportShown) {
            editor.log.status = autosaver.report;
            autosaver.reportShown = true;
        }
    }
    bool saved = autosaver.savedMap == project.name && autosaver.savedRevision == project.history.revision;
    if (editor.settings.autosaveMinutes <= 0 || !project.loaded || !project.dirty || saved) {
        autosaver.due = false;
        return;
    }
    auto now = std::chrono::steady_clock::now();
    if (!autosaver.due) {
        autosaver.due = true;
        autosaver.dueAt = now + std::chrono::minutes(editor.settings.autosaveMinutes);
    } else if (now >= autosaver.dueAt && !edit_in_progress(editor) && autosave_now(editor))
        autosaver.due = false;
}

static int64_t file_time(const fs::path& path) {
    struct _stat64 info{};
    return _wstat64(path.c_str(), &info) == 0 ? (int64_t)info.st_mtime : 0;
}
static std::vector<uint8_t> file_start(const fs::path& path, size_t count) {
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> bytes(count);
    in.read((char*)bytes.data(), (std::streamsize)count);
    bytes.resize((size_t)in.gcount());
    return bytes;
}
std::vector<AutosaveEntry> list_autosaves(const fs::path& overlay) {
    std::vector<AutosaveEntry> entries;
    std::error_code error;
    for (const auto& folder : fs::directory_iterator(autosave_root(overlay), error))
        for (const auto& file : fs::directory_iterator(folder.path(), error)) {
            AutosaveFile header;
            if (file.path().extension() != kAutosaveSuffix ||
                !decode_autosave(file_start(file.path(), kHeaderBytes), header, true))
                continue;
            int64_t saved = file_time(overlay / "projects" / fs::u8path(header.map) / "client_project");
            entries.push_back({file.path(), header.map, header.time, header.time > saved});
        }
    std::sort(entries.begin(), entries.end(), [](const AutosaveEntry& first, const AutosaveEntry& second) {
        return first.time != second.time ? first.time > second.time : first.file > second.file;
    });
    return entries;
}
// The replaced ground files go into the command, so undo returns the map to what it read when opened.
static void apply_autosave(Editor& editor, Renderer& renderer, AutosaveFile& autosave, bc::Node tree) {
    begin_command(editor.project, "Recover autosave");
    std::vector<std::pair<std::string, std::vector<uint8_t>>> before;
    std::set<std::string> models;
    for (size_t index = 1; index < autosave.files.size(); index++) {
        auto& [path, bytes] = autosave.files[index];
        std::vector<uint8_t> current;
        if (auto file = editor.vfs.mem.find(path); file != editor.vfs.mem.end())
            current = file->second;
        else
            editor.vfs.read(path, current);
        if (current == bytes)
            continue;  // a ground file read for a stroke but unchanged: nothing to recover
        before.push_back({path, std::move(current)});
        editor.vfs.mem[path] = std::move(bytes);
        editor.terrain.dirty.insert(path);
        size_t modelEnd = path.find(".model/");
        if (path.rfind("models/", 0) == 0 && modelEnd != std::string::npos)
            models.insert(path.substr(7, modelEnd - 7));
    }
    add_command_files(editor.project, before);
    editor.project.root = std::move(tree);
    for (const std::string& model : models)
        drop_model(renderer, model);
    rebuild(editor, renderer);
    if (!models.empty())
        terr_collect(editor, true);
}
bool recover_autosave(Editor& editor, Renderer& renderer, const AutosaveEntry& entry) {
    std::error_code error;
    std::vector<uint8_t> bytes = file_start(entry.file, (size_t)fs::file_size(entry.file, error));
    AutosaveFile autosave;
    bc::Node tree;
    try {
        if (!decode_autosave(bytes, autosave) || autosave.files.empty())
            throw std::runtime_error("not an autosave of this version");
        tree = bc::load(autosave.files[0].second);
    } catch (std::exception& problem) {
        report_error(editor.log, "Cannot recover " + entry.file.u8string() + ": " + problem.what());
        return false;
    }
    if ((!editor.project.loaded || editor.project.name != autosave.map) &&
        !open_project(editor, renderer, autosave.map))
        return false;
    apply_autosave(editor, renderer, autosave, std::move(tree));
    editor.log.status = "recovered " + autosave.map + " from its autosave (not saved yet: Save keeps it)";
    return true;
}
bool discard_autosave(const AutosaveEntry& entry) {
    std::error_code error;
    return fs::remove(entry.file, error);
}

static fs::path sessions_folder(const Settings& settings) {
    return settings.settingsDir / "sessions";
}
static fs::path own_session(const Settings& settings) {
    return sessions_folder(settings) / (std::to_string(GetCurrentProcessId()) + ".txt");
}
// The running editor keeps its session file open without sharing, so the file opens only once its owner is gone.
static HANDLE sessionFile = INVALID_HANDLE_VALUE;

static bool session_held(const fs::path& path) {
    HANDLE probe = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (probe == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(probe);
    return false;
}
static void write_session(const Settings& settings, const fs::path& data) {
    if (sessionFile == INVALID_HANDLE_VALUE) {
        std::error_code error;
        fs::create_directories(sessions_folder(settings), error);
        sessionFile = CreateFileW(own_session(settings).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (sessionFile == INVALID_HANDLE_VALUE)
        return;
    std::string text = "data " + data.u8string() + "\n";
    DWORD written = 0;
    SetFilePointer(sessionFile, 0, nullptr, FILE_BEGIN);
    WriteFile(sessionFile, text.data(), (DWORD)text.size(), &written, nullptr);
    SetEndOfFile(sessionFile);
}
std::vector<fs::path> session_begin(const Settings& settings) {
    std::vector<fs::path> crashed;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(sessions_folder(settings), error)) {
        if (session_held(entry.path()))
            continue;  // another editor that is still running
        std::vector<uint8_t> bytes = file_start(entry.path(), kHeaderBytes);
        std::istringstream text(std::string(bytes.begin(), bytes.end()));
        std::string word, data;
        text >> word;
        std::getline(text, data);
        data.erase(0, data.find_first_not_of(' '));
        bool known = std::find(crashed.begin(), crashed.end(), fs::u8path(data)) != crashed.end();
        if (word == "data" && !data.empty() && !known)
            crashed.push_back(fs::u8path(data));
        fs::remove(entry.path(), error);
    }
    write_session(settings, {});
    return crashed;
}
void session_note_data(const Settings& settings, const fs::path& data) {
    write_session(settings, data);
}
void session_end(const Settings& settings) {
    if (sessionFile != INVALID_HANDLE_VALUE)
        CloseHandle(sessionFile);
    sessionFile = INVALID_HANDLE_VALUE;
    std::error_code error;
    fs::remove(own_session(settings), error);
}
