#include "tools/measure.h"
#include "app/editor.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"

static const ImU32 kPathColor = IM_COL32(255, 210, 60, 255);
static const ImU32 kHoverColor = IM_COL32(255, 210, 60, 130);
static const ImU32 kPointColor = IM_COL32(255, 255, 255, 255);

static float length_between(XMFLOAT3 from, XMFLOAT3 to) {
    return XMVectorGetX(XMVector3Length(XMLoadFloat3(&to) - XMLoadFloat3(&from)));
}
Measurement measure_points(const std::vector<XMFLOAT3>& points) {
    Measurement measurement;
    if (points.size() < 2)
        return measurement;
    XMFLOAT3 first = points.front();
    XMFLOAT3 last = points.back();
    measurement.distance = length_between(first, last);
    measurement.horizontal = length_between(first, {last.x, first.y, last.z});
    measurement.height = last.y - first.y;
    for (size_t index = 1; index < points.size(); index++)
        measurement.path += length_between(points[index - 1], points[index]);
    return measurement;
}
std::string measurement_text(const Measurement& measurement, size_t points) {
    if (points < 2)
        return points ? "click the next point" : "click a point in the 3D view";
    char text[200];
    snprintf(text, sizeof text, "distance %.2f m (horizontal %.2f m), height %+.2f m, path %.2f m (%d points)",
             measurement.distance, measurement.horizontal, measurement.height, measurement.path, (int)points);
    return text;
}

void measure_input(Editor& editor, Renderer& renderer, MeasureTool& tool) {
    ImGuiIO& io = ImGui::GetIO();
    tool.hovering = false;
    if (io.WantCaptureMouse)
        return;
    XMVECTOR rayOrigin, rayDir;
    ray_from_mouse(renderer, io.MousePos.x, io.MousePos.y, rayOrigin, rayDir);
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, true);
    if (hit.inst < 0)
        return;
    tool.hover = hit.point;
    tool.hovering = true;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        tool.points.push_back(hit.point);
}
static void label_segment(Renderer& renderer, ImDrawList* drawList, XMFLOAT3 from, XMFLOAT3 to, ImU32 color) {
    ImVec2 middle;
    XMFLOAT3 centre{(from.x + to.x) / 2, (from.y + to.y) / 2, (from.z + to.z) / 2};
    if (!to_screen(renderer, centre, middle))
        return;
    char text[32];
    snprintf(text, sizeof text, "%.2f m", length_between(from, to));
    drawList->AddText({middle.x + 4, middle.y - 14}, color, text);
}
void measure_draw(Renderer& renderer, const MeasureTool& tool, ImDrawList* drawList) {
    ImVec2 previous;
    bool previousShown = false;
    for (size_t index = 0; index < tool.points.size(); index++) {
        ImVec2 at;
        bool shown = to_screen(renderer, tool.points[index], at);
        if (shown)
            drawList->AddCircleFilled(at, 4, kPointColor);
        if (shown && previousShown) {
            drawList->AddLine(previous, at, kPathColor, 2);
            label_segment(renderer, drawList, tool.points[index - 1], tool.points[index], kPathColor);
        }
        previous = at;
        previousShown = shown;
    }
    ImVec2 hover;
    if (!tool.points.empty() && tool.hovering && previousShown && to_screen(renderer, tool.hover, hover)) {
        drawList->AddLine(previous, hover, kHoverColor, 1);
        label_segment(renderer, drawList, tool.points.back(), tool.hover, kHoverColor);
    }
}
