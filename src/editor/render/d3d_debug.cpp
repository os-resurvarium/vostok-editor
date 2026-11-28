#include "render/d3d_debug.h"
#include <dxgidebug.h>
#include <deque>

namespace {

struct DebugState {
    bool on = false;
    fs::path logFile;
    ID3D11InfoQueue* d3dQueue = nullptr;
    IDXGIInfoQueue* dxgiQueue = nullptr;
    std::mutex mutex;
    std::deque<std::string> recent;
};

DebugState& state() {
    static DebugState instance;
    return instance;
}

const char* severity_name(D3D11_MESSAGE_SEVERITY severity) {
    static const char* names[] = {"CORRUPTION", "ERROR", "WARNING", "INFO", "MESSAGE"};
    return (UINT)severity < 5 ? names[severity] : "?";
}

const char* severity_name(DXGI_INFO_QUEUE_MESSAGE_SEVERITY severity) {
    static const char* names[] = {"CORRUPTION", "ERROR", "WARNING", "INFO", "MESSAGE"};
    return (UINT)severity < 5 ? names[severity] : "?";
}

// Called with the mutex held.
void append(DebugState& debug, const std::string& line) {
    debug.recent.push_back(line);
    while (debug.recent.size() > kD3dDebugLastMessages)
        debug.recent.pop_front();
    // Opened and closed per write: the line is on disk even if the next call crashes the process.
    if (FILE* file = _wfopen(debug.logFile.c_str(), L"ab")) {
        fwrite(line.data(), 1, line.size(), file);
        fputc('\n', file);
        fclose(file);
    }
}

void drain_d3d(DebugState& debug) {
    UINT64 count = debug.d3dQueue->GetNumStoredMessagesAllowedByRetrievalFilter();
    for (UINT64 index = 0; index < count; index++) {
        SIZE_T length = 0;
        debug.d3dQueue->GetMessage(index, nullptr, &length);
        std::vector<char> buffer(length);
        D3D11_MESSAGE* message = (D3D11_MESSAGE*)buffer.data();
        if (FAILED(debug.d3dQueue->GetMessage(index, message, &length)))
            continue;
        append(debug, std::string("D3D11 ") + severity_name(message->Severity) + " #" + std::to_string(message->ID) +
                          ": " + std::string(message->pDescription, message->DescriptionByteLength));
    }
    debug.d3dQueue->ClearStoredMessages();
}

void drain_dxgi(DebugState& debug) {
    UINT64 count = debug.dxgiQueue->GetNumStoredMessagesAllowedByRetrievalFilters(DXGI_DEBUG_ALL);
    for (UINT64 index = 0; index < count; index++) {
        SIZE_T length = 0;
        debug.dxgiQueue->GetMessage(DXGI_DEBUG_ALL, index, nullptr, &length);
        std::vector<char> buffer(length);
        DXGI_INFO_QUEUE_MESSAGE* message = (DXGI_INFO_QUEUE_MESSAGE*)buffer.data();
        if (FAILED(debug.dxgiQueue->GetMessage(DXGI_DEBUG_ALL, index, message, &length)))
            continue;
        append(debug, std::string("DXGI ") + severity_name(message->Severity) + " #" + std::to_string(message->ID) +
                          ": " + std::string(message->pDescription, message->DescriptionByteLength));
    }
    debug.dxgiQueue->ClearStoredMessages(DXGI_DEBUG_ALL);
}

void attach_dxgi(DebugState& debug) {
    HMODULE module = LoadLibraryW(L"dxgidebug.dll");
    if (!module)
        return;
    using GetDebugInterface = HRESULT(WINAPI*)(UINT, REFIID, void**);
    auto getInterface = (GetDebugInterface)GetProcAddress(module, "DXGIGetDebugInterface1");
    if (!getInterface || FAILED(getInterface(0, IID_PPV_ARGS(&debug.dxgiQueue))))
        return;
    for (auto level : {DXGI_INFO_QUEUE_MESSAGE_SEVERITY_CORRUPTION, DXGI_INFO_QUEUE_MESSAGE_SEVERITY_ERROR,
                       DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING})
        debug.dxgiQueue->SetBreakOnSeverity(DXGI_DEBUG_ALL, level, FALSE);
}

DWORD WINAPI drain_thread(LPVOID) {
    d3d_debug_drain();
    return 0;
}

}  // namespace

void d3d_debug_start(ID3D11Device* device, const fs::path& logFile) {
    DebugState& debug = state();
    std::lock_guard<std::mutex> lock(debug.mutex);
    debug.logFile = logFile;
    if (FILE* file = _wfopen(logFile.c_str(), L"wb"))
        fclose(file);
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&debug.d3dQueue)))) {
        append(debug, "the device has no ID3D11InfoQueue: the debug layer is not active");
        return;
    }
    // Breaking would stop the editor in the middle of the frame under test: the messages only go to the log.
    for (auto level : {D3D11_MESSAGE_SEVERITY_CORRUPTION, D3D11_MESSAGE_SEVERITY_ERROR, D3D11_MESSAGE_SEVERITY_WARNING,
                       D3D11_MESSAGE_SEVERITY_INFO})
        debug.d3dQueue->SetBreakOnSeverity(level, FALSE);
    attach_dxgi(debug);
    debug.on = true;
    append(debug, "D3D11 debug layer on; messages are written after every frame");
}

void d3d_debug_unavailable(const fs::path& logFile) {
    const char* note = "--d3d-debug: the Direct3D debug layer is missing. Install the Windows optional feature "
                       "\"Graphics Tools\" (Settings > System > Optional features); using a normal device.\n";
    if (FILE* file = _wfopen(logFile.c_str(), L"wb")) {
        fputs(note, file);
        fclose(file);
    }
}

void d3d_debug_drain() {
    DebugState& debug = state();
    if (!debug.on)
        return;
    std::lock_guard<std::mutex> lock(debug.mutex);
    drain_d3d(debug);
    if (debug.dxgiQueue)
        drain_dxgi(debug);
}

std::string d3d_debug_crash_report() {
    DebugState& debug = state();
    if (!debug.on)
        return "";
    HANDLE worker = CreateThread(nullptr, 0, drain_thread, nullptr, 0, nullptr);
    if (worker) {
        WaitForSingleObject(worker, 2000);
        CloseHandle(worker);
    }
    // The worker may still hold the mutex after the time limit: read without it rather than hang in the handler.
    std::string text = "\nlast Direct3D debug messages:\n";
    for (const std::string& line : debug.recent)
        text += line + "\n";
    return text;
}
