// Read-only view of the game's resources.NN.db archives plus our edited files; port of tools/resindex.py.
// Lookup order: session edits (`mem`), the overlay folder, the archives (newest wins; a patch archive can erase files).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <regex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct Vfs {
    struct Entry {
        int archive;
        uint64_t offset, size;
    };
    std::vector<FILE*> archiveFiles;                  // open archive files, oldest first
    std::vector<std::filesystem::path> archivePaths;  // their paths (a background reader opens its own handles)
    std::unordered_map<std::string, Entry> files;
    std::filesystem::path overlay;
    std::unordered_map<std::string, std::vector<uint8_t>>
        mem;                  // files edited in this session and not written yet (ground sculpting): seen first
    uint64_t generation = 0;  // counts open() and reset(): what was built from `files` is stale when it changed

    ~Vfs() {
        reset();
    }
    void reset() {
        for (auto archiveFile : archiveFiles)
            if (archiveFile)
                fclose(archiveFile);
        archiveFiles.clear();
        archivePaths.clear();
        files.clear();
        mem.clear();
        generation++;
    }

    bool open(const std::filesystem::path& game_dir, std::string& err) {
        namespace fs = std::filesystem;

        std::vector<std::pair<int, fs::path>> names;
        std::error_code ec;
        for (auto& dirEntry : fs::directory_iterator(game_dir, ec)) {
            std::smatch match;
            std::string fileName = dirEntry.path().filename().string();
            if (std::regex_match(fileName, match, std::regex(R"(resources\.(\d+)\.db)")))
                names.push_back({std::stoi(match[1]), dirEntry.path()});
        }
        if (names.empty()) {
            err = "no resources.NN.db in " + game_dir.string();
            return false;
        }
        std::sort(names.begin(), names.end());

        // Oldest first: newer archives overwrite.
        generation++;
        for (auto& [num, archivePath] : names) {
            FILE* archiveFile = _wfopen(archivePath.c_str(), L"rb");
            if (!archiveFile) {
                err = "cannot open " + archivePath.string();
                return false;
            }

            // The file table ends at the u32 at 0x14.
            uint8_t header[0x18];
            if (fread(header, 1, 0x18, archiveFile) != 0x18) {
                fclose(archiveFile);
                continue;
            }
            uint32_t tableEnd;
            memcpy(&tableEnd, header + 0x14, 4);
            std::vector<uint8_t> table((size_t)tableEnd + 0x1000);
            _fseeki64(archiveFile, 0, SEEK_SET);
            table.resize(fread(table.data(), 1, table.size(), archiveFile));
            int archiveIndex = (int)archiveFiles.size();
            archiveFiles.push_back(archiveFile);
            archivePaths.push_back(archivePath);
            if (table.size() < 0x60)
                continue;
            std::unordered_map<std::string, Entry> found;
            std::unordered_set<std::string> erased;
            walk_folder(table, read_u64(table, 0x58), "", archiveIndex, 0, found, erased);

            // A patch archive erases files / folders: their older copies go.
            if (!erased.empty())
                for (auto it = files.begin(); it != files.end();) {
                    bool gone = false;
                    for (std::string key = it->first; !key.empty() && !gone;
                         key = key.find('/') == std::string::npos ? "" : key.substr(0, key.rfind('/')))
                        gone = erased.count(key) > 0;
                    it = gone ? files.erase(it) : std::next(it);
                }
            for (auto& [key, entry] : found)
                files[key] = entry;
        }
        return true;
    }

    bool read(const std::string& path, std::vector<uint8_t>& out, bool use_overlay = true) const {
        if (use_overlay) {
            auto edited = mem.find(path);
            if (edited != mem.end()) {
                out = edited->second;
                return true;
            }
        }

        if (use_overlay && !overlay.empty()) {
            auto overlayPath = overlay / std::filesystem::u8path(path);
            if (FILE* overlayFile = _wfopen(overlayPath.c_str(), L"rb")) {
                _fseeki64(overlayFile, 0, SEEK_END);
                out.resize((size_t)_ftelli64(overlayFile));
                _fseeki64(overlayFile, 0, SEEK_SET);
                size_t got = fread(out.data(), 1, out.size(), overlayFile);
                fclose(overlayFile);
                out.resize(got);
                return true;
            }
        }

        auto it = files.find(path);
        if (it == files.end())
            return false;
        FILE* archiveFile = archiveFiles[it->second.archive];
        out.resize((size_t)it->second.size);
        _fseeki64(archiveFile, (int64_t)it->second.offset, SEEK_SET);
        return fread(out.data(), 1, out.size(), archiveFile) == out.size();
    }
    bool read_range(const std::string& path, uint64_t offset, uint64_t count, std::vector<uint8_t>& out) const {
        auto edited = mem.find(path);
        if (edited != mem.end()) {
            size_t start = (size_t)std::min<uint64_t>(offset, edited->second.size());
            size_t end = start + (size_t)std::min<uint64_t>(count, edited->second.size() - start);
            out.assign(edited->second.begin() + start, edited->second.begin() + end);
            return true;
        }
        FILE* overlayFile =
            overlay.empty() ? nullptr : _wfopen((overlay / std::filesystem::u8path(path)).c_str(), L"rb");
        FILE* source = overlayFile;
        uint64_t start = 0, size = 0;
        if (overlayFile) {
            _fseeki64(overlayFile, 0, SEEK_END);
            size = (uint64_t)_ftelli64(overlayFile);
        } else {
            auto it = files.find(path);
            if (it == files.end())
                return false;
            source = archiveFiles[it->second.archive];
            start = it->second.offset;
            size = it->second.size;
        }
        offset = std::min(offset, size);
        out.resize((size_t)std::min(count, size - offset));
        _fseeki64(source, (int64_t)(start + offset), SEEK_SET);
        bool ok = fread(out.data(), 1, out.size(), source) == out.size();
        if (overlayFile)
            fclose(overlayFile);
        return ok;
    }
    bool size(const std::string& path, uint64_t& bytes) const {
        auto edited = mem.find(path);
        if (edited != mem.end()) {
            bytes = edited->second.size();
            return true;
        }
        std::error_code error;
        if (!overlay.empty()) {
            uint64_t overlayBytes = std::filesystem::file_size(overlay / std::filesystem::u8path(path), error);
            if (!error) {
                bytes = overlayBytes;
                return true;
            }
        }
        auto it = files.find(path);
        if (it == files.end())
            return false;
        bytes = it->second.size;
        return true;
    }
    bool exists(const std::string& path) const {
        return files.count(path) || mem.count(path) ||
               (!overlay.empty() && std::filesystem::exists(overlay / std::filesystem::u8path(path)));
    }

private:
    static uint64_t read_u64(const std::vector<uint8_t>& table, uint64_t at) {
        uint64_t value = 0;
        if (at + 8 <= table.size())
            memcpy(&value, table.data() + at, 8);
        return value;
    }
    static uint8_t read_u8(const std::vector<uint8_t>& table, uint64_t at) {
        return at < table.size() ? table[at] : 0;
    }

    // A folder record: +0x08 first child, +0x30 next sibling, +0x48 flags, +0x49 more flags, +0x4b the NUL-ended name.
    void walk_folder(const std::vector<uint8_t>& table, uint64_t base, const std::string& path, int archive, int depth,
                     std::unordered_map<std::string, Entry>& found, std::unordered_set<std::string>& erased) {
        if (depth > 64)
            return;
        uint64_t child = read_u64(table, base + 8);
        std::unordered_set<uint64_t> seen;  // guards against loops in a damaged table
        while (child && child + 0x4c < table.size() && seen.insert(child).second) {
            uint8_t flags = table[child + 0x48];
            const char* nameStart = reinterpret_cast<const char*>(table.data() + child + 0x4b);
            std::string name(nameStart, strnlen(nameStart, table.size() - child - 0x4b));
            std::string childPath = path.empty() ? name : path + "/" + name;
            if ((flags & 0x01) && flags != 0x04)
                walk_folder(table, child, childPath, archive, depth + 1, found, erased);
            else {
                // A file. Flag 0x02: a deduplication link (+0x10 points to the record with the bytes).
                uint64_t target = child;
                for (int hop = 0; hop < 8; hop++) {
                    if (!(read_u8(table, target + 0x49) & 0x02))
                        break;
                    target = read_u64(table, target + 0x10);
                }
                // The record holds the size at +0x00 and the offset at +0x08; flag 0x08: erased by this archive.
                if (!(read_u8(table, target + 0x49) & 0x08))
                    found[childPath] = {archive, read_u64(table, target + 8), read_u64(table, target)};
                else
                    erased.insert(childPath);
            }
            child = read_u64(table, child + 0x30);
        }
    }
};
