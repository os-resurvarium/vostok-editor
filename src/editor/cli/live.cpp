// Headless --inject and --live-test: the in-game editor in a test copy. Not part of a release.
#include "cli/cli.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/live_link.h"
#include "project/project.h"
#include "render/renderer.h"

#ifndef VOSTOK_RELEASE

// --inject <test copy folder>: loads vostok_live.dll into the game running from that test copy.
int cli_inject(const Settings& settings, const CliArgs& args) {
    auto& out = args.out;
    std::wstring dir = out.wstring();
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
        dir.pop_back();
    std::wstring low = dir;
    for (auto& character : low)
        character = towlower(character);
    fs::path dll = settings.root / "vostok_live.dll";  // next to tools/
    if (!fs::exists(dll))
        dll = settings.exeDir / "vostok_live.dll";
    if (!fs::exists(dll))
        dll = settings.root / "build" / "dev" / "bin" / "vostok_live.dll";
    if (!fs::exists(dll)) {
        MessageBoxW(nullptr, L"vostok_live.dll not found", L"Vostok Editor", MB_OK);
        return 2;
    }
    if (FILE* file = _wfopen((dll.parent_path() / "vostok_live_allowed.txt").c_str(), L"wb")) {  // the DLL's guard list
        std::string folderText = fs::path(dir).u8string();
        fprintf(file, "# test copies the in-game editor may run in (it also needs -server=127.0.0.1)\n%s\n",
                folderText.c_str());
        fclose(file);
    }
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W processEntry{sizeof processEntry};
    for (BOOL ok = Process32FirstW(snap, &processEntry); ok && !pid; ok = Process32NextW(snap, &processEntry)) {
        if (_wcsicmp(processEntry.szExeFile, L"survarium.exe"))
            continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processEntry.th32ProcessID);
        if (!process)
            continue;
        wchar_t imagePath[1024];
        DWORD pathLength = 1024;
        QueryFullProcessImageNameW(process, 0, imagePath, &pathLength);
        CloseHandle(process);
        std::wstring imageText = imagePath;
        for (auto& character : imageText)
            character = towlower(character);
        if (imageText.rfind(low + L"\\", 0) == 0)
            pid = processEntry.th32ProcessID;  // the test copy only
    }
    CloseHandle(snap);
    if (!pid) {
        MessageBoxW(nullptr, (L"No survarium.exe running from " + dir).c_str(), L"Vostok Editor", MB_OK);
        return 3;
    }
    HANDLE process = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    std::wstring path = dll.wstring();
    size_t bytes = (path.size() + 1) * 2;
    void* mem = process ? VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) : nullptr;
    SIZE_T written = 0;
    HANDLE thread = nullptr;
    if (mem && WriteProcessMemory(process, mem, path.c_str(), bytes, &written))
        thread = CreateRemoteThread(
            process, nullptr, 0,
            (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"), mem, 0, nullptr);
    DWORD code = 0;
    if (thread) {
        WaitForSingleObject(thread, 15000);
        GetExitCodeThread(thread, &code);
        CloseHandle(thread);
    }
    if (mem)
        VirtualFreeEx(process, mem, 0, MEM_RELEASE);
    if (process)
        CloseHandle(process);
    FILE* file = _wfopen((dll.parent_path() / "vostok_live_inject.txt").c_str(), L"wb");
    if (file) {
        fprintf(file, "pid %lu loaded %s\n", pid, code ? "yes" : "no");
        fclose(file);
    }
    return code ? 0 : 4;
}

// --live-test <map> <test copy folder>: sets the exposure to 13 for 3 s, then restores it.
int cli_live_test(Editor& editor, Renderer& renderer, const CliArgs& args) {
    auto& project = args.project;
    auto& vfsOk = args.vfsOk;
    D3D_FEATURE_LEVEL featureLevel;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                 &renderer.dev, &featureLevel, &renderer.ctx)))
        return 5;
    if (!vfsOk || !open_project(editor, renderer, project))
        return 2;
    live_attach(editor.settings, editor.project, editor.live);
    FILE* file = _wfopen(L"live_test.txt", L"wb");
    if (file) {
        fputs((editor.live.status + "\n").c_str(), file);
        fclose(file);
    }
    if (editor.live.envs.empty())
        return 3;
    bc::Node* environment = env_node(editor.project);
    if (!environment)
        return 6;
    bc::Node* minExposure = environment->child("min_auto_exposure_value");
    bc::Node* maxExposure = environment->child("max_auto_exposure_value");
    if (!minExposure || !maxExposure)
        return 6;
    float oldMin = minExposure->as_float(), oldMax = maxExposure->as_float();
    minExposure->set_float(13);
    maxExposure->set_float(13);
    int written =
        live_push(editor.project, editor.live, minExposure) + live_push(editor.project, editor.live, maxExposure);
    Sleep(3000);
    minExposure->set_float(oldMin);
    maxExposure->set_float(oldMax);
    live_push(editor.project, editor.live, minExposure);
    live_push(editor.project, editor.live, maxExposure);
    return written == 2 ? 0 : 4;
}

#endif
