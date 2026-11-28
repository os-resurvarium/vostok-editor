#include "app/app.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"
#include "render/d3d_debug.h"
#include "render/renderer.h"

LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)lp)->lpCreateParams);
    WindowContext* context = (WindowContext*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp))
        return true;
    if (!context)
        return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                context->renderer->resizeW = LOWORD(lp);
                context->renderer->resizeH = HIWORD(lp);
            }
            return 0;
        case WM_CLOSE:
            if (context->editor->project.dirty && MessageBoxW(hwnd, L"Unsaved changes. Quit anyway?", L"Vostok Editor",
                                                              MB_YESNO | MB_ICONWARNING) != IDYES)
                return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Static: Windows calls the crash handler without any context.
static const Settings* g_crashSettings = nullptr;
void watch_crashes(const Settings& settings) {
    g_crashSettings = &settings;
    SetUnhandledExceptionFilter(on_crash);
}
// Function names in the report need the .pdb next to the exe.
LONG WINAPI on_crash(EXCEPTION_POINTERS* exceptionPointers) {
    const Settings& settings = *g_crashSettings;
    fs::path base = (settings.settingsDir.empty() ? settings.root : settings.settingsDir) / "VostokEditor_crash";
    HANDLE dumpFile =
        CreateFileW((base.wstring() + L".dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (dumpFile != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION exceptionInfo{GetCurrentThreadId(), exceptionPointers, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dumpFile, MiniDumpNormal, &exceptionInfo, nullptr,
                          nullptr);
        CloseHandle(dumpFile);
    }
    std::string report = "exception " + std::to_string(exceptionPointers->ExceptionRecord->ExceptionCode) + "\n";
    HANDLE proc = GetCurrentProcess();
    SymInitialize(proc, nullptr, TRUE);
    void* frames[32];
    USHORT frameCount = RtlCaptureStackBackTrace(0, 32, frames, nullptr);
    char symbolBuffer[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO* symbol = (SYMBOL_INFO*)symbolBuffer;
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;
    for (USHORT frameIndex = 0; frameIndex < frameCount; frameIndex++) {
        DWORD64 address = (DWORD64)frames[frameIndex], displacement = 0;
        IMAGEHLP_LINE64 lineInfo{sizeof(lineInfo)};
        DWORD lineDisplacement = 0;
        report += SymFromAddr(proc, address, &displacement, symbol) ? symbol->Name : "?";
        if (SymGetLineFromAddr64(proc, address, &lineDisplacement, &lineInfo))
            report += std::string("  ") + lineInfo.FileName + ":" + std::to_string(lineInfo.LineNumber);
        report += "\n";
    }
    report += d3d_debug_crash_report();
    if (FILE* textFile = _wfopen((base.wstring() + L".txt").c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), textFile);
        fclose(textFile);
    }
    if (!settings.headless)
        MessageBoxW(nullptr, (L"Vostok Editor crashed. Details: " + base.wstring() + L".txt / .dmp").c_str(),
                    L"Vostok Editor", MB_OK | MB_ICONERROR);
    return EXCEPTION_EXECUTE_HANDLER;
}

void find_settings_file(Settings& settings, const fs::path& exeDir) {
    settings.settingsDir = exeDir;
    fs::path probe = exeDir / "VostokEditor.ini";
    if (!fs::exists(probe)) {
        fs::path testFile = exeDir / ".write_test";
        FILE* file = _wfopen(testFile.c_str(), L"wb");
        if (file) {
            fclose(file);
            std::error_code ec;
            fs::remove(testFile, ec);
        } else {
            wchar_t* localAppData = nullptr;
            size_t length = 0;
            _wdupenv_s(&localAppData, &length, L"LOCALAPPDATA");
            if (localAppData) {
                settings.settingsDir = fs::path(localAppData) / "VostokEditor";
                free(localAppData);
            }
        }
    }
    settings.settingsFile = settings.settingsDir / "VostokEditor.ini";
}
