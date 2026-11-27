// Rough touches drawn into ImGui's draw lists; each one switchable in the theme's [look] section.
#include "ui/theme.h"
#include <imgui_internal.h>

namespace theme {

// Fixed seed: every picture shows the same grain.
static constexpr int kGrainSize = 256;
static constexpr uint32_t kGrainSeed = 0x5eed;

// MurmurHash3's finalizer.
static uint32_t noise_at(uint32_t x, uint32_t y) {
    uint32_t value = x * 73856093u ^ y * 19349663u ^ kGrainSeed;
    value ^= value >> 16;
    value *= 0x85ebca6bu;
    value ^= value >> 13;
    value *= 0xc2b2ae35u;
    value ^= value >> 16;
    return value & 255;
}
// RGBA, row by row: the website's warm tint (#ffe6bf) with the noise as its opacity; tiles without seams.
std::vector<uint32_t> grain_pixels() {
    std::vector<uint32_t> pixels(kGrainSize * kGrainSize);
    for (uint32_t y = 0; y < (uint32_t)kGrainSize; y++)
        for (uint32_t x = 0; x < (uint32_t)kGrainSize; x++) {
            uint32_t sum = noise_at(x, y) * 4 + noise_at(x / 2, y / 2) * 2 + noise_at(x / 4, y / 4);
            uint32_t alpha = sum / 7;
            pixels[y * kGrainSize + x] = alpha << 24 | 0xbfe6ff;  // ImGui's colours are ABGR: B bf, G e6, R ff
        }
    return pixels;
}
// Null without a device (headless unit tests).
ImTextureID make_grain(ID3D11Device* device) {
    if (!device)
        return 0;
    std::vector<uint32_t> pixels = grain_pixels();
    D3D11_TEXTURE2D_DESC desc{kGrainSize,
                              kGrainSize,
                              1,
                              1,
                              DXGI_FORMAT_R8G8B8A8_UNORM,
                              {1, 0},
                              D3D11_USAGE_IMMUTABLE,
                              D3D11_BIND_SHADER_RESOURCE,
                              0,
                              0};
    D3D11_SUBRESOURCE_DATA data{pixels.data(), kGrainSize * 4, 0};
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    if (SUCCEEDED(device->CreateTexture2D(&desc, &data, &texture)))
        device->CreateShaderResourceView(texture, nullptr, &view);
    release(texture);
    return (ImTextureID)(intptr_t)view;  // ImGui's DirectX 11 backend draws a texture by its view
}
void free_grain(Theme& theme) {
    ID3D11ShaderResourceView* view = (ID3D11ShaderResourceView*)(intptr_t)theme.grain;
    release(view);
    theme.grain = 0;
}

// ImGui's own way to draw behind a window (RenderDimmedBackgroundBehindWindow): commands name their own vertex
// and index ranges, so their order is free.
static void move_last_command(ImDrawList* list, int place) {
    ImDrawCmd command = list->CmdBuffer.back();
    list->CmdBuffer.pop_back();
    list->CmdBuffer.insert(list->CmdBuffer.Data + place, command);
    list->AddDrawCmd();  // what comes later starts a command of its own
}
// Docked panels are not child regions, though ImGui marks them as children too; nor are popups and tooltips.
static bool child_region(const ImGuiWindow* window) {
    ImGuiWindowFlags flags = window->Flags;
    return (flags & ImGuiWindowFlags_ChildWindow) && !window->DockIsActive &&
           !(flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip));
}
// Not child regions (their window's grain lies under them), nor windows without a background (the dock space).
static bool touched(const ImGuiWindow* window) {
    return window->Active && !window->Hidden && !child_region(window) &&
           !(window->Flags & ImGuiWindowFlags_NoBackground) && window->DrawList->CmdBuffer.Size > 1;
}
// The sampler clamps, so it draws tiles; the command goes just after the window's first (background, title, borders).
static void grain_window(ImGuiWindow* window, ImTextureID texture, float alpha) {
    ImDrawList* list = window->DrawList;
    ImRect rect = window->OuterRectClipped;
    float tile = (float)kGrainSize;
    ImU32 tint = IM_COL32(255, 255, 255, (int)(alpha * 255));
    list->PushClipRect(rect.Min, rect.Max, false);
    list->PushTextureID(texture);
    for (float top = rect.Min.y; top < rect.Max.y; top += tile)
        for (float left = rect.Min.x; left < rect.Max.x; left += tile)
            list->AddImage(texture, {left, top}, {left + tile, top + tile}, {0, 0}, {1, 1}, tint);
    move_last_command(list, 1);
    list->PopTextureID();
    list->PopClipRect();
}
// Moved to the front of its draw list: behind the window's background.
static void shadow_window(ImGuiWindow* window) {
    ImDrawList* list = window->DrawList;
    ImRect viewport = window->Viewport->GetMainRect();
    ImRect rect = window->Rect();
    float rounding = ImGui::GetStyle().WindowRounding;
    static const float kSpread[] = {2, 5, 9};
    static const float kAlpha[] = {0.18f, 0.10f, 0.05f};
    list->PushClipRect(viewport.Min, viewport.Max, false);
    for (int ring = 2; ring >= 0; ring--) {
        float spread = kSpread[ring];
        list->AddRectFilled({rect.Min.x - spread, rect.Min.y - spread + spread / 2},
                            {rect.Max.x + spread, rect.Max.y + spread + spread / 2},
                            col(LINE_SHADOW, kAlpha[ring] / 0.55f), rounding + spread);
    }
    move_last_command(list, 0);
    list->PopClipRect();
}
static void brackets_window(ImGuiWindow* window) {
    ImDrawList* list = window->DrawList;
    ImRect rect = window->Rect();
    float size = roundf(ImGui::GetFontSize() * 0.85f);
    list->PushClipRect(rect.Min, rect.Max, false);
    list->AddRectFilled(rect.Min, {rect.Min.x + size, rect.Min.y + 2}, col(ACCENT));
    list->AddRectFilled(rect.Min, {rect.Min.x + 2, rect.Min.y + size}, col(ACCENT));
    list->AddRectFilled({rect.Max.x - size, rect.Max.y - 2}, rect.Max, col(LINE_EDGE));
    list->AddRectFilled({rect.Max.x - 2, rect.Max.y - size}, rect.Max, col(LINE_EDGE));
    list->PopClipRect();
}

// Call once the frame's windows are drawn (draw_ui's end).
void draw_touches() {
    const Theme& theme = current();
    ImGuiContext& context = *ImGui::GetCurrentContext();
    ImGuiWindow* focused = context.NavWindow;  // the panel holding the focus, out of any child region
    while (focused && child_region(focused))
        focused = focused->ParentWindow;
    for (ImGuiWindow* window : context.Windows) {
        if (!touched(window))
            continue;
        bool floating = !window->DockIsActive && !(window->Flags & ImGuiWindowFlags_NoTitleBar);
        bool popup = (window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) != 0;
        if (theme.look.grain > 0 && theme.grain)
            grain_window(window, theme.grain, theme.look.grain);
        if (theme.look.shadows && (floating || popup))
            shadow_window(window);
        if (theme.look.brackets && window == focused && !popup)
            brackets_window(window);
    }
}

void hazard_bar() {
    if (!current().look.hazard)
        return;
    ImVec2 low = ImGui::GetCursorScreenPos();
    float height = 4;
    float stripe = 8;
    ImVec2 high{low.x + ImGui::GetContentRegionAvail().x, low.y + height};
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->PushClipRect(low, high, true);
    list->AddRectFilled(low, high, col(ACCENT_INK));
    for (float left = low.x - height; left < high.x; left += 2 * stripe)
        list->AddQuadFilled({left + height, low.y}, {left + height + stripe, low.y}, {left + stripe, high.y},
                            {left, high.y}, col(WARN));
    list->PopClipRect();
    ImGui::Dummy({high.x - low.x, height});
}

void torn_edge(ImDrawList* list, float left, float right, float y, ImU32 colour) {
    if (!current().look.torn)
        return;
    static const float kDepth[] = {3, 9, 5, 12, 2, 7, 10, 4, 8, 1, 11, 6};  // a fixed ragged pattern
    float step = 12;
    int count = (int)std::size(kDepth);
    for (int index = 0; left + index * step < right; index++) {
        float x0 = left + index * step;
        float x1 = std::min(x0 + step, right);
        list->AddQuadFilled({x0, y}, {x1, y}, {x1, y + kDepth[(index + 1) % count]}, {x0, y + kDepth[index % count]},
                            colour);
    }
}

}  // namespace theme
