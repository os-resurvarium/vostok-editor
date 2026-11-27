// The Import asset window and the small importers: textures, skies, sounds.
#pragma once
#include "core/common.h"

void sky_apply(Project& project, Log& log, const std::string& name, bool clouds, float strength, float rotation,
               bool replaceSky, bool hideClouds);
std::string sky_import(Settings& settings, Vfs& vfs, Renderer& renderer, const std::string& file,
                       const std::string& name, bool clouds, bool panorama, bool mirror, bool& ok);
std::string sound_import(const Settings& settings, const Vfs& vfs, Sounds& sounds, const std::string& file,
                         const std::string& name, float volume, bool& ok);
void sound_place(Editor& editor, Renderer& renderer, const std::string& name, bool ambient);
std::string texture_import(Settings& settings, Vfs& vfs, Renderer& renderer, const std::string& file,
                           const std::string& target, bool replace, int kind, int maxSize, bool flipGreen, bool& ok);
void ui_import(Editor& editor, Renderer& renderer, UiState& ui, float screenWidth, float top);
void ui_probe_bake_run(Editor& editor, Renderer& renderer, UiState& ui);
