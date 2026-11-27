#ifndef VOSTOK_RELEASE  // the live link writes into another process: developer builds only
#include "project/live_link.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"

bool live_load_layout(const Settings& settings, LiveLink& live) {
    if (!live.layout.empty())
        return true;
    FILE* file = _wfopen((settings.root / "data" / "env_layout_069d.json").c_str(), L"rb");
    if (!file) {
        live.status = "missing data/env_layout_069d.json";
        return false;
    }
    std::string all;
    char buffer[4096];
    size_t bytesRead;
    while ((bytesRead = fread(buffer, 1, sizeof buffer, file)) > 0)
        all.append(buffer, bytesRead);
    fclose(file);
    size_t at = 0;  // {"name": {..., "offset": N, "store": "f32"}, ...}
    while ((at = all.find("\": {", at)) != std::string::npos) {
        size_t nameQuote = all.rfind('"', at - 1);
        std::string name = all.substr(nameQuote + 1, at - nameQuote - 1);
        size_t end = all.find('}', at), offsetAt = all.find("\"offset\":", at), storeAt = all.find("\"store\": \"", at);
        if (offsetAt < end && storeAt < end) {
            std::string store = all.substr(storeAt + 10, all.find('"', storeAt + 10) - storeAt - 10);
            if (store == "f32" || store == "vec16" || store == "u8")
                live.layout[name] = {atoi(all.c_str() + offsetAt + 9), store == "vec16", store == "u8"};
        }
        at = end;
    }
    return !live.layout.empty();
}
void live_detach(LiveLink& live) {
    if (live.process)
        CloseHandle(live.process);
    live.process = nullptr;
    live.pid = 0;
    live.envs.clear();
    live.status = "not attached";
}
static bool env_value(const bc::Node& property, float out[4], int& count) {
    if (property.kind() == bc::FLOAT || property.kind() == bc::INT) {
        out[0] = property.as_float();
        count = 1;
        return true;
    }
    if (property.vec() && property.float_count() == 4) {
        memcpy(out, property.floats(), 16);
        count = 4;
        return true;
    }
    return false;
}
static void live_find_process(LiveLink& live, const std::string& install) {
    std::wstring dir = fs::u8path(install).wstring();
    for (auto& character : dir)
        character = towlower(character);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W processEntry{sizeof processEntry};
    for (BOOL ok = Process32FirstW(snap, &processEntry); ok; ok = Process32NextW(snap, &processEntry)) {
        if (_wcsicmp(processEntry.szExeFile, L"survarium.exe"))
            continue;
        HANDLE process =
            OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION, FALSE,
                        processEntry.th32ProcessID);
        if (!process)
            continue;
        wchar_t imagePath[1024];
        DWORD pathLength = 1024;
        QueryFullProcessImageNameW(process, 0, imagePath, &pathLength);
        std::wstring imageText(imagePath);
        for (auto& character : imageText)
            character = towlower(character);
        if (imageText.rfind(dir + L"\\", 0) == 0) {
            live.process = process;
            live.pid = processEntry.th32ProcessID;
            break;
        }  // the test copy only
        CloseHandle(process);
    }
    CloseHandle(snap);
}

static void live_scan(LiveLink& live, const std::vector<std::pair<int, float>>& fields,
                      const std::pair<int, float>& anchor) {
    MEMORY_BASIC_INFORMATION mbi;
    uint64_t address = 0;
    std::vector<uint8_t> memory;
    while (VirtualQueryEx(live.process, (LPCVOID)address, &mbi, sizeof mbi) == sizeof mbi) {
        uint64_t base = (uint64_t)mbi.BaseAddress, size = mbi.RegionSize;
        address = base + size;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)))
            continue;
        memory.resize((size_t)size);
        SIZE_T got = 0;
        if (!ReadProcessMemory(live.process, (LPCVOID)base, memory.data(), (SIZE_T)size, &got))
            continue;
        for (size_t offset = 0; offset + 4 <= got; offset += 4) {
            float value;
            memcpy(&value, &memory[offset], 4);
            if (value != anchor.second)
                continue;
            uint64_t env = base + offset - anchor.first;
            int match = 0, tried = 0;
            for (auto& field : fields) {
                float stored;
                SIZE_T bytesRead = 0;
                if (!ReadProcessMemory(live.process, (LPCVOID)(env + field.first), &stored, 4, &bytesRead))
                    break;
                tried++;
                match += fabsf(stored - field.second) <= 1e-4f * std::max(1.f, fabsf(field.second));
            }
            if (tried == (int)fields.size() && match >= (int)fields.size() * 9 / 10)
                live.envs.push_back(env);
        }
        if (address >= 0x7fffffffffffULL)
            break;
    }
}

void live_attach(Settings& settings, Project& project, LiveLink& live) {
    live_detach(live);
    if (settings.wsOpen < 0 || settings.workspaces[settings.wsOpen].install.empty()) {
        live.status = "set the test copy folder (File > Game folders)";
        return;
    }
    if (!live_load_layout(settings, live))
        return;
    live_find_process(live, settings.workspaces[settings.wsOpen].install);
    if (!live.process) {
        live.status = "no survarium.exe running from " + settings.workspaces[settings.wsOpen].install;
        return;
    }
    bc::Node* environment = env_node(project);
    if (!environment) {
        live.status = "open the map that is loaded in the game";
        return;
    }
    // Anchor: the field with the largest value, the most distinctive one to scan for.
    std::vector<std::pair<int, float>> fields;
    for (auto& property : environment->kids) {
        auto it = live.layout.find(property.name);
        float values[4];
        int valueCount;
        if (it != live.layout.end() && !it->second.vec && !it->second.u8 && env_value(property, values, valueCount))
            fields.push_back({it->second.offset, values[0]});
    }
    if (fields.size() < 8) {
        live.status = "too few known fields in this map's environment";
        return;
    }
    auto anchor = *std::max_element(fields.begin(), fields.end(), [](auto& left, auto& right) {
        return fabsf(left.second) < fabsf(right.second) ||
               (fabsf(left.second) == fabsf(right.second) && left.first > right.first);
    });
    live_scan(live, fields, anchor);
    char message[200];
    snprintf(message, sizeof message, "attached to pid %lu: %d environment(s) of %s found (%d fields)", live.pid,
             (int)live.envs.size(), project.name.c_str(), (int)fields.size());
    live.status = live.envs.empty() ? "test copy found, but not this map's environment: is " + project.name +
                                          " the map loaded in the game?"
                                    : message;
}
int live_push(Project& project, LiveLink& live, const bc::Node* only) {
    if (!live.process || live.envs.empty())
        return 0;
    bc::Node* environment = env_node(project);
    if (!environment)
        return 0;
    int count = 0;
    for (auto& property : environment->kids) {
        if (only && only != &property)
            continue;
        auto it = live.layout.find(property.name);
        float values[4];
        int valueCount;
        if (it != live.layout.end() && it->second.u8 && property.kind() == bc::BOOL) {  // switches: one byte
            uint8_t byteValue = property.val ? 1 : 0;
            for (uint64_t env : live.envs) {
                SIZE_T written = 0;
                WriteProcessMemory(live.process, (LPVOID)(env + it->second.offset), &byteValue, 1, &written);
            }
            count++;
            continue;
        }
        if (it == live.layout.end() || it->second.u8 || !env_value(property, values, valueCount) ||
            (valueCount == 4) != it->second.vec)
            continue;
        for (uint64_t env : live.envs) {
            SIZE_T written = 0;
            WriteProcessMemory(live.process, (LPVOID)(env + it->second.offset), values, valueCount * 4, &written);
        }
        count++;
    }
    return count;
}
#endif
