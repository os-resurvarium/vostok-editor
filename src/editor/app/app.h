// The editor window: its start (startup.cpp) and its frame loop (editor_loop.cpp).
#pragma once
#include "core/common.h"

// Passed to CreateWindowW; WndProc keeps it in the window's user data.
struct WindowContext {
    Editor* editor;
    Renderer* renderer;
    UiState* ui;
};

int run_editor(Editor& editor, Renderer& renderer, UiState& ui);
LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void find_settings_file(Settings& settings, const fs::path& exeDir);
LONG WINAPI on_crash(EXCEPTION_POINTERS* exceptionPointers);
void watch_crashes(const Settings& settings);
