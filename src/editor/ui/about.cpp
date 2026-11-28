#include "ui/ui.h"
#include "ui/panel_titles.h"

static const char* const kCredits[] = {
    "A map editor for Survarium 0.69 (Steam), the online FPS by Vostok Games.",
    "Unofficial community tool, not affiliated with VG Entertainment in any way.",
    "You need your own copy of the game.",
    "",
    "By Dunnyel and his friend Claude.",
    "",
    "Fonts (fonts\\, unmodified, each with its licence file): Play by Jonas Hecksher, Russo One by",
    "Jovanny Lemonad, PT Mono by ParaType (SIL Open Font Licence 1.1); Lucide icons (ISC licence).",
    "Compiled in: Dear ImGui (MIT), stb_vorbis (public domain / MIT), IconFontCppHeaders (zlib).",
    "The release package's python\\ folder: Python by the Python Software Foundation (PSF licence).",
};

void ui_about(UiState& ui) {
    if (!ui.showAbout)
        return;
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin(kAboutTitle, &ui.showAbout, flags)) {
        ImVec2 top = ImGui::GetCursorScreenPos();
        float left = ImGui::GetWindowPos().x;
        float right = left + ImGui::GetWindowWidth();
        ImDrawList* list = ImGui::GetWindowDrawList();
        ImGui::PushFont(theme::font(theme::FONT_HEAD));
        float bandBottom = top.y + ImGui::GetTextLineHeight() * 2 + ImGui::GetStyle().ItemSpacing.y * 2;
        list->AddRectFilled({left, top.y - ImGui::GetStyle().WindowPadding.y}, {right, bandBottom},
                            theme::col(theme::BG_BASE));
        theme::torn_edge(list, left, right, bandBottom, theme::col(theme::BG_BASE));
        ImGui::TextUnformatted("VOSTOK EDITOR");
        ImGui::PopFont();
        ImGui::PushFont(theme::font(theme::FONT_MONO));
        ImGui::TextColored(theme::vec(theme::ACCENT), "version %s", VOSTOK_VERSION);
        ImGui::PopFont();
        ImGui::SetCursorScreenPos({top.x, bandBottom + 16});  // below the torn edge
        for (const char* line : kCredits)
            ImGui::TextColored(theme::vec(theme::TEXT_2), "%s", line);
    }
    ImGui::End();
}
