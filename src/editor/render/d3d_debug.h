// The opt-in Direct3D debug layer (--d3d-debug): its messages go to d3d_debug.log, the crash report quotes the last ones.
#pragma once
#include "core/common.h"

constexpr UINT kD3dDebugLastMessages = 30;

// The debug layer needs the "Graphics Tools" Windows feature; without it device creation fails and the caller retries.
// Opens the log file (next to the exe) and attaches the info queues of the device and of DXGI.
void d3d_debug_start(ID3D11Device* device, const fs::path& logFile);
// The debug device could not be created: says so in the log file.
void d3d_debug_unavailable(const fs::path& logFile);
// Writes every queued message to the log (and keeps the last ones for the crash report); no-op when the mode is off.
void d3d_debug_drain();
// The crash handler's version: a drain with a time limit, since the driver may hold its locks; returns the recent lines.
std::string d3d_debug_crash_report();
