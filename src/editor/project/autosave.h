// Autosaves never touch the user's own files; a session file left by a dead process marks a crashed run.
#pragma once
#include "core/common.h"

// time: seconds since 1970. files[0] is the project tree, then the edited ground files.
struct AutosaveFile {
    std::string map;
    int64_t time = 0;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
};

struct AutosaveEntry {
    fs::path file;
    std::string map;
    int64_t time = 0;
    bool newerThanSave = true;
};

// report is empty while the writer thread runs; mutex guards report, bytes and writeMs.
struct Autosaver {
    Autosaver() = default;
    Autosaver(const Autosaver&) = delete;
    Autosaver& operator=(const Autosaver&) = delete;
    ~Autosaver();
    unsigned savedRevision = 0;
    std::string savedMap;
    bool due = false;
    std::chrono::steady_clock::time_point dueAt;
    std::thread writer;
    std::mutex mutex;
    std::string report;
    bool reportShown = true;
    double copyMs = 0, writeMs = 0;
    size_t bytes = 0;
};

std::string autosave_folder_name(const std::string& map);
std::string autosave_file_name(int64_t unixMilliseconds);
std::vector<std::string> autosaves_to_drop(std::vector<std::string> names, size_t keep);
std::vector<uint8_t> encode_autosave(const AutosaveFile& autosave);
bool decode_autosave(const std::vector<uint8_t>& bytes, AutosaveFile& autosave, bool headerOnly = false);
fs::path autosave_root(const fs::path& overlay);
std::vector<AutosaveEntry> list_autosaves(const fs::path& overlay);
void autosave_tick(Editor& editor);
bool autosave_now(Editor& editor);
void autosave_wait(Autosaver& autosaver);
bool recover_autosave(Editor& editor, Renderer& renderer, const AutosaveEntry& entry);
bool discard_autosave(const AutosaveEntry& entry);
std::vector<fs::path> session_begin(const Settings& settings);
void session_note_data(const Settings& settings, const fs::path& data);
void session_end(const Settings& settings);
