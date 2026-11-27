#include "tools/decal_handles.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/decals.h"
#include "project/decals.h"
#include "project/project.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/edit_tools.h"

// Pixels.
static const float kHandleReach = 9;
static const float kHandleHalf = 5;

// The centre at half the depth is about where the surface lies.
static void decal_axes(const Decal& decal, XMVECTOR& centre, XMVECTOR axes[2]) {
    XMMATRIX turn = rotation_of(&decal.rotation.x);
    axes[0] = turn.r[0];
    axes[1] = turn.r[1];
    centre = XMLoadFloat3(&decal.position) + turn.r[2] * (decal.depth * 0.5f);
}
// 0 / 1 the -x / +x side, 2 / 3 the -y / +y side.
static XMFLOAT3 handle_point(const Decal& decal, int handle) {
    XMVECTOR centre, axes[2];
    decal_axes(decal, centre, axes);
    float half = (handle < 2 ? decal.width : decal.height) * 0.5f;
    XMFLOAT3 point;
    XMStoreFloat3(&point, centre + axes[handle / 2] * (handle % 2 ? half : -half));
    return point;
}
static int handle_at(Renderer& renderer, const Decal& decal, ImVec2 mouse) {
    for (int handle = 0; handle < 4; handle++) {
        ImVec2 screen;
        if (to_screen(renderer, handle_point(decal, handle), screen) && fabsf(screen.x - mouse.x) < kHandleReach &&
            fabsf(screen.y - mouse.y) < kHandleReach)
            return handle;
    }
    return -1;
}
static void draw_handles(Renderer& renderer, const DecalHandles& handles, const Decal& decal, ImDrawList* drawList) {
    for (int handle = 0; handle < 4; handle++) {
        ImVec2 screen;
        if (!to_screen(renderer, handle_point(decal, handle), screen))
            continue;
        bool hot = handles.drag == handle || (handles.drag < 0 && handles.hover == handle);
        drawList->AddRectFilled({screen.x - kHandleHalf, screen.y - kHandleHalf},
                                {screen.x + kHandleHalf, screen.y + kHandleHalf},
                                hot ? IM_COL32(255, 230, 60, 255) : IM_COL32(205, 105, 255, 255));
        drawList->AddRect({screen.x - kHandleHalf, screen.y - kHandleHalf},
                          {screen.x + kHandleHalf, screen.y + kHandleHalf}, IM_COL32(20, 20, 20, 255));
    }
}
// The opposite side mirrors the dragged one, so the decal keeps its centre.
static void drag_handle(Editor& editor, Renderer& renderer, const DecalHandles& handles, bc::Node& object,
                        FXMVECTOR rayOrigin, FXMVECTOR rayDir) {
    Decal decal = read_decal(object);
    XMVECTOR centre, axes[2];
    decal_axes(decal, centre, axes);
    bool ok = false;
    float along = closest_on_axis(centre, axes[handles.drag / 2], rayOrigin, rayDir, ok);
    if (!ok)
        return;
    const char* field = handles.drag < 2 ? "decal_width" : "decal_height";
    set_decal_size(editor.project, object, field, fabsf(along) * 2);
    refresh(editor.project, editor.vfs, renderer, handles.decal.list, handles.decal.index);
    editor.log.status = std::string(handles.drag < 2 ? "width " : "height ") + std::to_string(getf(&object, field, 0));
}

// True while a handle is hovered or dragged: the select tool then takes no input.
bool decal_handles_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir,
                         ImDrawList* drawList) {
    DecalHandles& handles = editor.tools.decalHandles;
    std::vector<Sel> decals = selected_decals(editor);
    bc::Node* object = decals.size() == 1 && editor.selSet.size() == 1
                           ? obj(editor.project, decals[0].list, decals[0].index)
                           : nullptr;
    if (!object || !renderer.view.decals) {
        handles.hover = handles.drag = -1;
        return false;
    }
    ImVec2 mouse = ImGui::GetIO().MousePos;
    if (handles.drag >= 0) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
            drag_handle(editor, renderer, handles, *object, rayOrigin, rayDir);
        else
            handles.drag = -1;
    } else {
        handles.hover = ImGui::GetIO().WantCaptureMouse ? -1 : handle_at(renderer, read_decal(*object), mouse);
        if (handles.hover >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            begin_command(editor.project, "Resize decal");
            handles.drag = handles.hover;
            handles.decal = decals[0];
        }
    }
    draw_handles(renderer, handles, read_decal(*object), drawList);
    return handles.drag >= 0 || handles.hover >= 0;
}

void decal_box_lines(Editor& editor, Renderer& renderer, const Sel& decal, uint32_t color) {
    if (const bc::Node* object = obj(editor.project, decal.list, decal.index))
        box_lines(renderer, decal_box_to_world(read_decal(*object)), {-1, -1, -1}, {1, 1, 1}, color);
}
