// In-game editor (vostok_live.dll): an ImGui overlay (F8) in a running test copy that edits the live environment in
// the game's memory and saves it as <copy>\vostok_tuning\<map>.json, which tools/cli.py merges into the map for Bake.
// Guard: inactive unless the game runs from a folder listed in vostok_live_allowed.txt (next to this DLL) AND with
// -server=127.0.0.1 or localhost: never in the Steam install, never against the live server.
// Field offsets come from layout.h, generated from data/env_layout_069d.json.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <atomic>
#include <map>
#include <mutex>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "layout.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
typedef HRESULT(STDMETHODCALLTYPE* PresentFn)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* ResizeFn)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

static HMODULE g_self;
static PresentFn g_present;  // the game's original Present / ResizeBuffers, called from our hooks
static ResizeFn g_resize;
static void** g_vtable;  // the swap chain's function table we patched
static HWND g_hwnd;
static WNDPROC g_origProc;
static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;
static ID3D11RenderTargetView* g_rtv;
static bool g_ready = false, g_open = false;
static float g_mouseX = 200, g_mouseY = 200;  // our own cursor: the game reads the mouse relatively (DirectInput)
static std::mutex g_inMutex;
static bool g_mouseButtons[3];
static float g_wheel;
static DWORD g_lastToggle;

// Ignores repeats within 250 ms: several input paths report the same F8 press.
static void toggle_overlay() {
    DWORD now = GetTickCount();
    if (now - g_lastToggle > 250) {
        g_open = !g_open;
        g_lastToggle = now;
    }
}
static std::wstring g_copyRoot;  // the test copy folder (holds game\)
static std::string g_status = "F8: open / close.  Looking for the environment...", g_map;
static std::vector<uintptr_t> g_envs;    // live environment structs (the game keeps several copies)
static std::vector<uint8_t> g_original;  // the first environment as found, for Revert

static std::wstring widen_utf8(const std::string& text) {
    int wideLength = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (wideLength <= 1)
        return {};
    std::wstring wide(wideLength - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), wideLength);
    return wide;
}

// The guard; sets g_copyRoot.
static bool allowed() {
    wchar_t exe[MAX_PATH], dll[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    GetModuleFileNameW(g_self, dll, MAX_PATH);
    std::wstring exePath = exe, dllPath = dll;
    for (auto& ch : exePath)
        ch = towlower(ch);
    std::wstring cmd = GetCommandLineW();
    for (auto& ch : cmd)
        ch = towlower(ch);
    if (cmd.find(L"-server=127.0.0.1") == std::wstring::npos && cmd.find(L"-server=localhost") == std::wstring::npos)
        return false;

    std::wstring list = dllPath.substr(0, dllPath.find_last_of(L"\\/") + 1) + L"vostok_live_allowed.txt";
    FILE* listFile = _wfopen(list.c_str(), L"rb");
    if (!listFile)
        return false;
    char line[1024];
    bool ok = false;
    while (fgets(line, sizeof line, listFile)) {
        std::string entry = line;
        while (!entry.empty() && (entry.back() == '\n' || entry.back() == '\r' || entry.back() == ' '))
            entry.pop_back();
        if (entry.empty() || entry[0] == '#')
            continue;

        std::wstring folder = widen_utf8(entry);
        if (folder.empty())
            continue;
        for (auto& ch : folder)
            ch = towlower(ch);
        if (!folder.empty() && folder.back() != L'\\')
            folder += L'\\';

        if (exePath.rfind(folder, 0) == 0) {
            ok = true;
            g_copyRoot = folder;
        }
    }
    fclose(listFile);
    return ok;
}

// Every access to game memory goes through Read/WriteProcessMemory on our own process: a page freed by another
// thread makes the call fail instead of crashing the game (matches allocate and free a lot while loading).

static bool read_memory(uintptr_t address, void* out, size_t size) {
    SIZE_T bytesDone = 0;
    return ReadProcessMemory(GetCurrentProcess(), (LPCVOID)address, out, size, &bytesDone) && bytesDone == size;
}
static bool write_memory(uintptr_t address, const void* in, size_t size) {
    SIZE_T bytesDone = 0;
    return WriteProcessMemory(GetCurrentProcess(), (LPVOID)address, in, size, &bytesDone) && bytesDone == size;
}
static int g_span = 0;  // bytes from the start of an environment struct to the end of its last known field

static const EnvField* find_field(const char* name) {
    for (auto& envField : kEnv)
        if (!strcmp(envField.name, name))
            return &envField;
    return nullptr;
}
static bool looks_like_env_at(const uint8_t* candidate) {
    auto f32 = [&](int offset) {
        float value;
        memcpy(&value, candidate + offset, 4);
        return value;
    };
    auto u8 = [&](int offset) {
        return candidate[offset];
    };

    // Switches are one byte; a value field has a set-flag byte 4 bytes before it.
    for (int fieldIndex = 0; fieldIndex < kEnvCount; fieldIndex++) {
        const EnvField& envField = kEnv[fieldIndex];
        if (envField.kind == 2) {
            if (u8(envField.offset) > 1)
                return false;
            continue;
        }
        if (envField.offset >= 4 && u8(envField.offset - 4) > 1)
            return false;
        int floatCount = envField.kind == 1 ? 4 : 1;
        for (int component = 0; component < floatCount; component++) {
            float value = f32(envField.offset + 4 * component);
            if (!std::isfinite(value) || fabsf(value) > 1e6f)
                return false;
        }
    }

    static const EnvField *minExposureField = find_field("min_auto_exposure_value"),
                          *maxExposureField = find_field("max_auto_exposure_value"),
                          *whiteBalanceField = find_field("white_balance_temperature"),
                          *sunElevationField = find_field("sun_elevation");
    if (!minExposureField || !maxExposureField || !whiteBalanceField || !sunElevationField)
        return false;  // a layout without these fields cannot be checked
    float minExposure = f32(minExposureField->offset), maxExposure = f32(maxExposureField->offset),
          temperature = f32(whiteBalanceField->offset), elevation = f32(sunElevationField->offset);
    return minExposure > -10 && minExposure < 30 && maxExposure > -10 && maxExposure < 30 && temperature >= 1000 &&
           temperature <= 40000 && elevation >= -90 && elevation <= 90;
}
static void find_envs() {
    g_envs.clear();
    if (!g_span)
        for (auto& envField : kEnv)
            g_span = std::max(g_span, envField.offset + (envField.kind == 1 ? 16 : 4));
    static const EnvField* minExposureField = find_field("min_auto_exposure_value");
    static const EnvField* maxExposureField = find_field("max_auto_exposure_value");
    if (!minExposureField || !maxExposureField || minExposureField->offset < 4) {
        g_status = "the field layout has no exposure fields: cannot find the environment";
        return;
    }

    // Private read-write regions in 4 MB chunks; each read overlaps the next by g_span.
    MEMORY_BASIC_INFORMATION memoryInfo;
    uintptr_t address = 0x10000;
    const size_t kChunkSize = 4 << 20;
    std::vector<uint8_t> buf(kChunkSize + g_span);
    while (VirtualQuery((void*)address, &memoryInfo, sizeof memoryInfo)) {
        uintptr_t base = (uintptr_t)memoryInfo.BaseAddress, end = base + memoryInfo.RegionSize;
        address = end;
        if (memoryInfo.State != MEM_COMMIT || memoryInfo.Type != MEM_PRIVATE ||
            !(memoryInfo.Protect & PAGE_READWRITE) || (memoryInfo.Protect & PAGE_GUARD))
            continue;
        for (uintptr_t chunkStart = base; chunkStart < end; chunkStart += kChunkSize) {
            size_t readSize = (size_t)std::min<uintptr_t>(kChunkSize + g_span, end - chunkStart);
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), (LPCVOID)chunkStart, buf.data(), readSize, &got) ||
                got < (size_t)g_span)
                continue;

            for (size_t byteOffset = 0; byteOffset + g_span <= got && byteOffset < kChunkSize; byteOffset += 8) {
                const uint8_t* candidate = buf.data() + byteOffset;
                float value;
                memcpy(&value, candidate + minExposureField->offset, 4);
                if (!(value > -10 && value < 30) || candidate[minExposureField->offset - 4] != 1)
                    continue;
                memcpy(&value, candidate + maxExposureField->offset, 4);
                if (!(value > -10 && value < 30))
                    continue;
                if (looks_like_env_at(candidate))
                    g_envs.push_back(chunkStart + byteOffset);
            }
        }
        if (address >= 0x7fffffffffffULL)
            break;
    }

    g_original.assign(g_span, 0);
    if (!g_envs.empty())
        read_memory(g_envs[0], g_original.data(), g_span);
    char statusText[160];
    snprintf(statusText, sizeof statusText, "%d environment copies found", (int)g_envs.size());
    g_status = statusText;
}
// Writes into every environment copy and sets the field's set-flag byte (4 bytes before it).
template <class T> static void write_all(int offset, const T* values, int count) {
    uint8_t one = 1;
    for (uintptr_t envAddress : g_envs) {
        if (offset >= 4)
            write_memory(envAddress + offset - 4, &one, 1);
        write_memory(envAddress + offset, values, sizeof(T) * count);
    }
}
// From game_log.txt, which the launcher writes next to game\, else the user types the map name in.
static void guess_map() {
    std::wstring log = g_copyRoot + L"game_log.txt";
    FILE* logFile = _wfopen(log.c_str(), L"rb");
    if (!logFile)
        return;
    fseek(logFile, 0, SEEK_END);
    long fileSize = ftell(logFile);
    long from = std::max(0L, fileSize - 4 * 1024 * 1024);
    fseek(logFile, from, SEEK_SET);
    std::string tail(fileSize - from, 0);
    fread(tail.data(), 1, tail.size(), logFile);
    fclose(logFile);

    // The map name is the two path parts after the last "projects/".
    size_t at = tail.rfind("projects/");
    if (at == std::string::npos)
        return;
    size_t nameEnd = tail.find_first_of("/\"' \r\n", at + 9);
    if (nameEnd == std::string::npos)
        return;
    nameEnd = tail.find_first_of("/\"' \r\n", nameEnd + 1);
    if (nameEnd != std::string::npos)
        g_map = tail.substr(at + 9, nameEnd - at - 9);
}
static void save_tuning() {
    if (g_envs.empty() || g_map.empty()) {
        g_status = "nothing to save (no environment found or no map name)";
        return;
    }

    std::wstring dir = g_copyRoot + L"vostok_tuning\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::string file = g_map;
    for (auto& ch : file)
        if (ch == '/')
            ch = '~';
    std::wstring path = dir + widen_utf8(file) + L".json";
    FILE* out = _wfopen(path.c_str(), L"wb");
    if (!out) {
        g_status = "cannot write the tuning file";
        return;
    }

    std::vector<uint8_t> envCopy(g_span);
    if (!read_memory(g_envs[0], envCopy.data(), g_span)) {
        fclose(out);
        g_status = "the environment is gone (map changed?)";
        return;
    }
    uintptr_t copyBase = (uintptr_t)envCopy.data();
    fprintf(out, "{\"map\": \"%s\", \"source\": \"Vostok Editor live link\", \"environment\": {\n", g_map.c_str());
    for (int fieldIndex = 0; fieldIndex < kEnvCount; fieldIndex++) {
        const EnvField& envField = kEnv[fieldIndex];
        if (envField.kind == 2)
            fprintf(out, "  \"%s\": %s", envField.name, *(uint8_t*)(copyBase + envField.offset) ? "true" : "false");
        else if (envField.kind == 1) {
            float* values = (float*)(copyBase + envField.offset);
            fprintf(out, "  \"%s\": [%.7g, %.7g, %.7g, %.7g]", envField.name, values[0], values[1], values[2],
                    values[3]);
        } else
            fprintf(out, "  \"%s\": %.7g", envField.name, *(float*)(copyBase + envField.offset));
        fputs(fieldIndex + 1 < kEnvCount ? ",\n" : "\n", out);
    }
    fputs("}}\n", out);
    fclose(out);
    g_status = "saved vostok_tuning\\" + file + ".json: apply it with cli.py apply-tuning, then Bake";
}

static void ui() {
    ImGui::SetNextWindowPos({30, 80}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({460, 640}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Vostok in-game editor (F8)");

    static bool scanned = false;
    if (!scanned) {
        scanned = true;
        find_envs();
    }

    ImGui::TextWrapped("%s", g_status.c_str());
    if (ImGui::Button("Find environment"))
        find_envs();
    ImGui::SameLine();
    if (ImGui::Button("Revert") && !g_original.empty())
        for (uintptr_t envAddress : g_envs)
            write_memory(envAddress, g_original.data(), g_original.size());
    static char mapName[128] = "";
    if (!g_map.empty() && !mapName[0])
        snprintf(mapName, sizeof mapName, "%s", g_map.c_str());
    ImGui::SetNextItemWidth(220);
    if (ImGui::InputText("map", mapName, sizeof mapName))
        g_map = mapName;
    ImGui::SameLine();
    if (ImGui::Button("Save tuning"))
        save_tuning();
    ImGui::Separator();

    static std::vector<uint8_t> envCopy;
    envCopy.resize(g_span);
    while (!g_envs.empty() && !(read_memory(g_envs[0], envCopy.data(), g_span) && looks_like_env_at(envCopy.data())))
        g_envs.erase(g_envs.begin());  // freed / reused
    if (g_envs.empty()) {
        ImGui::TextDisabled("No environment (map changed?): load a map or stay in the lobby, then Find environment.");
        ImGui::End();
        return;
    }

    uintptr_t copyBase = (uintptr_t)envCopy.data();  // read from the copy, write through write_memory()
    for (int group = 0; group < kGroupCount; group++) {
        if (!ImGui::CollapsingHeader(kGroups[group], group == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
            continue;
        for (int fieldIndex = 0; fieldIndex < kEnvCount; fieldIndex++) {
            const EnvField& envField = kEnv[fieldIndex];
            if (envField.group != group)
                continue;
            ImGui::PushID(fieldIndex);
            if (envField.kind == 2) {
                bool checked = *(uint8_t*)(copyBase + envField.offset) != 0;
                if (ImGui::Checkbox(envField.name, &checked)) {
                    uint8_t byteValue = checked;
                    for (uintptr_t envAddress : g_envs)
                        write_memory(envAddress + envField.offset, &byteValue, 1);
                }
            } else if (envField.kind == 1) {
                float values[4];
                memcpy(values, (void*)(copyBase + envField.offset), 16);
                bool color = strstr(envField.name, "tint") || strstr(envField.name, "color");
                if (color
                        ? ImGui::ColorEdit4(envField.name, values, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)
                        : ImGui::DragFloat4(envField.name, values, 0.005f))
                    write_all(envField.offset, values, 4);
            } else {
                float value = *(float*)(copyBase + envField.offset), speed = std::max(0.001f, fabsf(value) * 0.01f);
                if (ImGui::DragFloat(envField.name, &value, speed, 0, 0, "%.4g"))
                    write_all(envField.offset, &value, 1);
            }
            ImGui::PopID();
        }
    }
    ImGui::End();
}

static LRESULT CALLBACK hook_wndproc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_KEYDOWN && wParam == VK_F8) {
        toggle_overlay();
        return 0;
    }
    if (g_ready && g_open) {
        ImGuiIO& io = ImGui::GetIO();

        if (message == WM_INPUT) {  // the game reads the mouse raw: move our cursor with it
            RAWINPUT rawInput;
            UINT size = sizeof rawInput;
            if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, &rawInput, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
                rawInput.header.dwType == RIM_TYPEMOUSE) {
                auto& mouse = rawInput.data.mouse;
                if (!(mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                    g_mouseX += mouse.lLastX;
                    g_mouseY += mouse.lLastY;
                }
                RECT rc;
                GetClientRect(window, &rc);
                g_mouseX = std::clamp(g_mouseX, 0.f, (float)rc.right);
                g_mouseY = std::clamp(g_mouseY, 0.f, (float)rc.bottom);
                io.AddMousePosEvent(g_mouseX, g_mouseY);
                USHORT buttonFlags = mouse.usButtonFlags;
                if (buttonFlags & RI_MOUSE_LEFT_BUTTON_DOWN)
                    io.AddMouseButtonEvent(0, true);
                if (buttonFlags & RI_MOUSE_LEFT_BUTTON_UP)
                    io.AddMouseButtonEvent(0, false);
                if (buttonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN)
                    io.AddMouseButtonEvent(1, true);
                if (buttonFlags & RI_MOUSE_RIGHT_BUTTON_UP)
                    io.AddMouseButtonEvent(1, false);
                if (buttonFlags & RI_MOUSE_WHEEL)
                    io.AddMouseWheelEvent(0, (short)mouse.usButtonData / 120.f);
            }
            return DefWindowProcW(window, message, wParam, lParam);  // the game does not see it
        }

        if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST))
            return 0;  // positions come from raw input above
        if ((message >= WM_KEYFIRST && message <= WM_KEYLAST) || message == WM_CHAR) {
            ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam);
            return 0;
        }
    }
    return CallWindowProcW(g_origProc, window, message, wParam, lParam);
}

static HRESULT STDMETHODCALLTYPE hook_present(IDXGISwapChain* swapChain, UINT sync, UINT flags) {
    if (!g_ready) {
        DXGI_SWAP_CHAIN_DESC desc;
        swapChain->GetDesc(&desc);
        if (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D11Device), (void**)&g_dev))) {
            g_dev->GetImmediateContext(&g_ctx);
            g_hwnd = desc.OutputWindow;
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.MouseDrawCursor = true;
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            ImGui::StyleColorsDark();
            ImGui::GetStyle().Alpha = 0.95f;
            {
                RECT clientRect;
                GetClientRect(g_hwnd, &clientRect);
                float scale = std::max(1.f, clientRect.bottom / 900.f);  // readable at 1440p / 4K
                ImFontConfig fontConfig;
                fontConfig.SizePixels = 13.f * scale;
                io.Fonts->AddFontDefault(&fontConfig);
                ImGui::GetStyle().ScaleAllSizes(scale);
            }
            ImGui_ImplWin32_Init(g_hwnd);
            ImGui_ImplDX11_Init(g_dev, g_ctx);
            g_origProc = (WNDPROC)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)hook_wndproc);
            RECT rc;
            GetClientRect(g_hwnd, &rc);
            g_mouseX = rc.right * 0.5f;
            g_mouseY = rc.bottom * 0.5f;
            guess_map();
            g_ready = true;
        }
    }

    if (g_ready && g_open) {
        if (!g_rtv) {
            ID3D11Texture2D* backBuffer = nullptr;
            if (SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) {
                g_dev->CreateRenderTargetView(backBuffer, nullptr, &g_rtv);
                backBuffer->Release();
            }
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        {
            ImGuiIO& io = ImGui::GetIO();
            std::lock_guard<std::mutex> lock(g_inMutex);
            static bool prevButtons[3];
            io.AddMousePosEvent(g_mouseX, g_mouseY);  // after the backend's GetCursorPos: ours wins
            for (int button = 0; button < 3; button++)
                if (g_mouseButtons[button] != prevButtons[button]) {
                    io.AddMouseButtonEvent(button, g_mouseButtons[button]);
                    prevButtons[button] = g_mouseButtons[button];
                }
            if (g_wheel != 0) {
                io.AddMouseWheelEvent(0, g_wheel);
                g_wheel = 0;
            }
        }
        ImGui::NewFrame();
        ui();
        ImGui::Render();
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    return g_present(swapChain, sync, flags);
}
// Our render target holds the old back buffer: drop it before the resize.
static HRESULT STDMETHODCALLTYPE hook_resize(IDXGISwapChain* swapChain, UINT bufferCount, UINT width, UINT height,
                                             DXGI_FORMAT format, UINT swapChainFlags) {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    return g_resize(swapChain, bufferCount, width, height, format, swapChainFlags);
}

// The game reads input with DirectInput 8; while the overlay is open it gets empty input. The device vtables are
// shared by every device. Index 0 of the arrays below is the wide (W) interface, 1 the ANSI (A) one.
typedef HRESULT(STDMETHODCALLTYPE* GetStateFn)(void*, DWORD, LPVOID);
typedef HRESULT(STDMETHODCALLTYPE* GetDataFn)(void*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
static GetStateFn g_getState[2];
static GetDataFn g_getData[2];
static std::map<void*, int> g_devType;  // DI8DEVTYPE_MOUSE / KEYBOARD per device
static std::mutex g_devTypeLock;        // the game may read input devices from more than one thread

static int dev_type(void* dev, int ansi) {
    std::lock_guard<std::mutex> guard(g_devTypeLock);
    auto it = g_devType.find(dev);
    if (it != g_devType.end())
        return it->second;
    int type = 0;
    if (ansi) {
        DIDEVICEINSTANCEA info{sizeof info};
        if (SUCCEEDED(((IDirectInputDevice8A*)dev)->GetDeviceInfo(&info)))
            type = GET_DIDEVICE_TYPE(info.dwDevType);
    } else {
        DIDEVICEINSTANCEW info{sizeof info};
        if (SUCCEEDED(((IDirectInputDevice8W*)dev)->GetDeviceInfo(&info)))
            type = GET_DIDEVICE_TYPE(info.dwDevType);
    }
    return g_devType[dev] = type;
}
// dz in 1/120 wheel steps; the cursor stays inside the window.
static void mouse_move(long dx, long dy, long dz) {
    std::lock_guard<std::mutex> lock(g_inMutex);
    g_mouseX += dx;
    g_mouseY += dy;
    g_wheel += dz / 120.f;
    RECT rc;
    if (g_hwnd && GetClientRect(g_hwnd, &rc)) {
        g_mouseX = std::clamp(g_mouseX, 0.f, (float)rc.right);
        g_mouseY = std::clamp(g_mouseY, 0.f, (float)rc.bottom);
    }
}
template <int IsAnsi> static HRESULT STDMETHODCALLTYPE hook_get_state(void* dev, DWORD dataSize, LPVOID data) {
    HRESULT result = g_getState[IsAnsi](dev, dataSize, data);
    if (FAILED(result) || !data)
        return result;
    if (dataSize == 256) {  // keyboard
        static bool f8WasDown = false;
        bool f8Down = ((BYTE*)data)[DIK_F8] & 0x80;
        if (f8Down && !f8WasDown)
            toggle_overlay();
        f8WasDown = f8Down;
        if (g_open)
            memset(data, 0, dataSize);
    } else if (dataSize == sizeof(DIMOUSESTATE) || dataSize == sizeof(DIMOUSESTATE2)) {  // mouse
        if (g_open) {
            auto* mouseState = (DIMOUSESTATE*)data;
            mouse_move(mouseState->lX, mouseState->lY, mouseState->lZ);
            {
                std::lock_guard<std::mutex> lock(g_inMutex);
                for (int button = 0; button < 3; button++)
                    g_mouseButtons[button] = (mouseState->rgbButtons[button] & 0x80) != 0;
            }
            memset(data, 0, dataSize);
        }
    }
    return result;
}
template <int IsAnsi>
static HRESULT STDMETHODCALLTYPE hook_get_data(void* dev, DWORD cbObj, LPDIDEVICEOBJECTDATA objects, LPDWORD count,
                                               DWORD flags) {
    HRESULT result = g_getData[IsAnsi](dev, cbObj, objects, count, flags);
    if (FAILED(result) || !objects || !count || (flags & DIGDD_PEEK))
        return result;
    int type = dev_type(dev, IsAnsi);
    for (DWORD index = 0; index < *count; index++) {
        auto* object = (LPDIDEVICEOBJECTDATA)((BYTE*)objects + index * cbObj);
        if (type == DI8DEVTYPE_KEYBOARD && object->dwOfs == DIK_F8 && (object->dwData & 0x80))
            toggle_overlay();
        if (type == DI8DEVTYPE_MOUSE && g_open) {
            if (object->dwOfs == DIMOFS_X)
                mouse_move((long)object->dwData, 0, 0);
            else if (object->dwOfs == DIMOFS_Y)
                mouse_move(0, (long)object->dwData, 0);
            else if (object->dwOfs == DIMOFS_Z)
                mouse_move(0, 0, (long)object->dwData);
            else if (object->dwOfs >= DIMOFS_BUTTON0 && object->dwOfs <= DIMOFS_BUTTON2) {
                std::lock_guard<std::mutex> lock(g_inMutex);
                g_mouseButtons[object->dwOfs - DIMOFS_BUTTON0] = (object->dwData & 0x80) != 0;
            }
        }
    }
    if (g_open && (type == DI8DEVTYPE_MOUSE || type == DI8DEVTYPE_KEYBOARD))
        *count = 0;  // the game sees nothing
    return result;
}
// The vtables are shared by every device, so a throwaway mouse finds them.
static void hook_dinput() {
    HMODULE dinputModule = LoadLibraryW(L"dinput8.dll");
    if (!dinputModule)
        return;
    auto create = (HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN))GetProcAddress(dinputModule,
                                                                                                 "DirectInput8Create");
    if (!create)
        return;
    for (int ansi = 0; ansi < 2; ansi++) {
        void* directInput = nullptr;
        void* dev = nullptr;
        if (FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION,
                          ansi ? IID_IDirectInput8A : IID_IDirectInput8W, &directInput, nullptr)))
            continue;
        HRESULT hr =
            ansi ? ((IDirectInput8A*)directInput)->CreateDevice(GUID_SysMouse, (LPDIRECTINPUTDEVICE8A*)&dev, nullptr)
                 : ((IDirectInput8W*)directInput)->CreateDevice(GUID_SysMouse, (LPDIRECTINPUTDEVICE8W*)&dev, nullptr);

        // Patch vtable slots 9 (GetDeviceState) and 10 (GetDeviceData), keeping the originals.
        if (SUCCEEDED(hr)) {
            void** vtable = *(void***)dev;
            DWORD old;
            VirtualProtect(vtable, 16 * sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
            g_getState[ansi] = (GetStateFn)vtable[9];
            g_getData[ansi] = (GetDataFn)vtable[10];
            vtable[9] = ansi ? (void*)hook_get_state<1> : (void*)hook_get_state<0>;
            vtable[10] = ansi ? (void*)hook_get_data<1> : (void*)hook_get_data<0>;
            VirtualProtect(vtable, 16 * sizeof(void*), old, &old);
            ((IUnknown*)dev)->Release();
        }
        ((IUnknown*)directInput)->Release();
    }
}

// The swap chain vtable is shared by every DXGI swap chain of the process, so a throwaway one finds it.
static void install_hooks() {
    WNDCLASSEXW wc{sizeof wc, CS_CLASSDC, DefWindowProcW,       0,      0, GetModuleHandleW(nullptr), nullptr, nullptr,
                   nullptr,   nullptr,    L"vostok_live_dummy", nullptr};
    RegisterClassExW(&wc);
    HWND dummyWindow = CreateWindowW(L"vostok_live_dummy", L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
                                     wc.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC swapDesc{};
    swapDesc.BufferCount = 1;
    swapDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.OutputWindow = dummyWindow;
    swapDesc.SampleDesc.Count = 1;
    swapDesc.Windowed = TRUE;
    IDXGISwapChain* swapChain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;

    // Patch vtable slots 8 (Present) and 13 (ResizeBuffers), keeping the originals.
    if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                D3D11_SDK_VERSION, &swapDesc, &swapChain, &device, nullptr, &ctx))) {
        g_vtable = *(void***)swapChain;
        DWORD old;
        VirtualProtect(g_vtable, 16 * sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
        g_present = (PresentFn)g_vtable[8];
        g_resize = (ResizeFn)g_vtable[13];
        g_vtable[8] = (void*)hook_present;
        g_vtable[13] = (void*)hook_resize;
        VirtualProtect(g_vtable, 16 * sizeof(void*), old, &old);
        swapChain->Release();
        device->Release();
        ctx->Release();
    }
    DestroyWindow(dummyWindow);
    UnregisterClassW(L"vostok_live_dummy", wc.hInstance);
}

// DllMain itself must not do this work.
static DWORD WINAPI start(LPVOID) {
    if (allowed()) {
        install_hooks();
        hook_dinput();
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE selfModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = selfModule;
        DisableThreadLibraryCalls(selfModule);
        CloseHandle(CreateThread(nullptr, 0, start, nullptr, 0, nullptr));
    }
    return TRUE;
}
