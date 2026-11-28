// The part after "###" is the window's id, which the layout file, the default layout and the tests use, so the
// shown title can change without losing a saved layout.
#pragma once
#include "IconsLucide.h"

inline constexpr const char* kOutlinerTitle = ICON_LC_LIST_TREE "  Outliner###Outliner";
inline constexpr const char* kInspectorTitle = ICON_LC_SLIDERS_HORIZONTAL "  Inspector###Inspector";
inline constexpr const char* kLightingTitle = ICON_LC_SUN "  Lighting###Lighting";
inline constexpr const char* kBrowserTitle = ICON_LC_LIBRARY "  Asset browser###Asset browser";
inline constexpr const char* kLogTitle = ICON_LC_SCROLL_TEXT "  Log###Log";
inline constexpr const char* kHistoryTitle = ICON_LC_HISTORY "  Undo history###Undo history";
inline constexpr const char* kAnomaliesTitle = ICON_LC_ATOM "  Anomalies###Anomalies";
inline constexpr const char* kSoundsTitle = ICON_LC_AUDIO_LINES "  Sounds###Sounds";
inline constexpr const char* kGroundTitle = ICON_LC_MOUNTAIN "  Ground###Ground";
inline constexpr const char* kGameViewTitle = ICON_LC_MONITOR "  Game view###Game view";
inline constexpr const char* kImportTitle = ICON_LC_IMPORT "  Import asset###Import asset";
// Floating windows; a title without "###" is its id as older layout files saved it.
inline constexpr const char* kBakeTitle = "Bake###bake";
inline constexpr const char* kPlayIntroTitle = "Bake and play###playintro";
inline constexpr const char* kWorkspacesTitle = "Game folders";
inline constexpr const char* kOpenProjectTitle = "Open project";
inline constexpr const char* kPortTitle = "Port map from 0.47";
inline constexpr const char* kMeshes047Title = "Meshes from 0.47";
inline constexpr const char* kPreferencesTitle = "Preferences";
inline constexpr const char* kKeysTitle = "Keyboard shortcuts";
inline constexpr const char* kCheatSheetTitle = "Shortcut cheat sheet";
inline constexpr const char* kRecoveryTitle = "Recover unsaved work";
inline constexpr const char* kAboutTitle = "About Vostok Editor";
inline constexpr const char* kPaletteTitle = "Command palette";
inline constexpr const char* kPrefabWindowId = "###prefab";
