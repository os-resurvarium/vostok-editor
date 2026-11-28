#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <dbghelp.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <commdlg.h>
#include <wincodec.h>
#include <mmsystem.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include <DirectXCollision.h>
#include <algorithm>
#include <array>
#include <random>
#include <atomic>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <chrono>
#include <mutex>
#include <set>
#include <thread>
#include <climits>
#include <sstream>
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_stdlib.h"
#include "core/binconfig.h"
#include "core/version.h"
// VOSTOK_RELEASE (the Release configuration): no development-PC defaults, no live link, no in-game editor.
// kDeveloperFeatures is the one switch for the developer-only interface (the 0.47 port tools, timing figures,
// renderer debugging): shown in a developer build, never in the release package.
#ifdef VOSTOK_RELEASE
#define DEV_DEFAULT(...)
inline constexpr bool kDeveloperFeatures = false;
#else
#define DEV_DEFAULT(...) __VA_ARGS__
inline constexpr bool kDeveloperFeatures = true;
#endif
#if __has_include("embedded_shaders.h")
#include "embedded_shaders.h"  // written by package.py: the package has no shader files
#else
static const char* kEmbeddedToneMapping = "";
#endif
#include "core/vfs.h"

using namespace DirectX;
namespace fs = std::filesystem;
struct Editor;
struct Renderer;
struct UiState;
struct Settings;
struct Log;
struct Project;
struct Jobs;
struct LiveLink;
struct EditTools;
struct Terrain;
struct Sounds;
struct Anomalies;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
template <class T> static void release(T*& object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}
#ifdef WITH_VORBIS
extern "C" int stb_vorbis_decode_memory(const unsigned char* mem, int len, int* channels, int* sample_rate,
                                        short** output);
static const bool kSndCanPlay = true;
#else
static int stb_vorbis_decode_memory(const unsigned char*, int, int*, int*, short**) {
    return 0;
}
static const bool kSndCanPlay = false;
#endif
