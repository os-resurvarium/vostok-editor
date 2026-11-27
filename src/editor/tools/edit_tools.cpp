// One drag or brush stroke is one command; moving a group keeps each mesh's paired collision with it.
#include "tools/edit_tools.h"
#include "app/commands.h"
#include "app/editor.h"
#include "browser/prefab_library.h"
#include "core/nodes.h"
#include "project/editor_data.h"
#include "project/editor_groups.h"
#include "project/edits.h"
#include "project/decals.h"
#include "project/effects.h"
#include "project/sound_emitters.h"
#include "project/prefabs.h"
#include "project/project.h"
#include "project/selection.h"
#include "project/visibility.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/picking.h"
#include "tools/pivot.h"
#include "tools/viewport.h"
#include "ui/ui.h"

float random_between(EditTools& tools, float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(tools.rng);
}

// step 0: no rounding.
float snap_to_step(float value, float step) {
    return step > 0 ? roundf(value / step) * step : value;
}

std::vector<Sel> sel_list(Editor& editor) {
    sync_sel(editor);
    std::vector<Sel> out;
    if (editor.sel.valid())
        out.push_back(editor.sel);
    for (auto& selected : editor.selSet)
        if (!(selected == editor.sel))
            out.push_back(selected);
    return out;
}

// An invalid Sel clears the selection.
void select_only(Editor& editor, Sel selection) {
    editor.sel = selection;
    editor.selSet.clear();
    if (selection.valid())
        editor.selSet.push_back(selection);
    sel_changed(editor);
}

void select_uses(Editor& editor, const std::string& modelName) {
    std::vector<Sel> uses;
    for (const Inst& inst : editor.project.inst)
        if (inst.list == L_VISUAL && inst.label == modelName)
            uses.push_back({inst.list, inst.index});
    select_set(editor, uses);
    editor.log.status = std::to_string(uses.size()) + " copies of " + modelName + " selected";
}

// The last object becomes the primary one.
void select_set(Editor& editor, const std::vector<Sel>& selection) {
    editor.selSet = selection;
    editor.sel = selection.empty() ? Sel{} : selection.back();
    sel_changed(editor);
}

// The caller begins the command.
void delete_objects(Editor& editor, Renderer& renderer, std::vector<Sel> objects) {
    std::vector<int> perList[L_COUNT];
    for (auto& item : objects) {
        if (!obj(editor.project, item.list, item.index))
            continue;
        perList[item.list].push_back(item.index);
        if (item.list == L_VISUAL)
            for (int collisionIndex : paired_collision(editor, item.index))
                perList[L_COLLISION].push_back(collisionIndex);
    }

    // Erase from the back so the indices still to erase stay valid.
    for (int listIndex = 0; listIndex < L_COUNT; listIndex++) {
        auto& indices = perList[listIndex];
        std::sort(indices.rbegin(), indices.rend());
        indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
        if (bc::Node* listNode = list_node(editor.project, listIndex))
            for (int index : indices)
                listNode->kids.erase(listNode->kids.begin() + index);
    }
    select_only(editor, {});
    rebuild(editor, renderer);
}

void delete_sel(Editor& editor, Renderer& renderer) {
    auto selection = sel_list(editor);
    if (selection.empty())
        return;
    begin_command(editor.project, "Delete");
    delete_objects(editor, renderer, selection);
    editor.log.status = "deleted " + std::to_string(selection.size()) + " objects";
}

void duplicate_sel(Editor& editor, Renderer& renderer) {
    auto selection = sel_list(editor);
    if (selection.empty())
        return;
    begin_command(editor.project, "Duplicate");

    float offset = editor.tools.snapGrid ? std::max(editor.tools.gridStep, 1.f) : 2.f;
    std::vector<std::pair<int, bc::Node>> added;
    std::vector<bc::Node> collisions;
    for (auto& item : selection) {
        bc::Node* original = obj(editor.project, item.list, item.index);
        if (!original)
            continue;
        bc::Node duplicate = *original;
        fresh_guid(duplicate);
        strip_editor_fields(duplicate, true);
        float position[3];
        bool hasPosition = getv(&duplicate, "position", position);
        if (hasPosition) {
            position[0] += offset;
            setv(&duplicate, "position", position);
        }
        if (item.list == L_VISUAL)
            for (int collisionIndex : paired_collision(editor, item.index)) {
                bc::Node collision = *obj(editor.project, L_COLLISION, collisionIndex);
                strip_editor_fields(collision, true);
                if (hasPosition)
                    setv(&collision, "position", position);
                collisions.push_back(collision);
            }
        added.push_back({item.list, duplicate});
    }

    std::vector<Sel> newSelection;
    for (auto& [listIndex, node] : added) {
        list_node(editor.project, listIndex)->kids.push_back(node);
        newSelection.push_back({listIndex, (int)list_node(editor.project, listIndex)->kids.size() - 1});
    }
    for (auto& collision : collisions)
        list_node(editor.project, L_COLLISION)->kids.push_back(collision);
    rebuild(editor, renderer);
    select_set(editor, newSelection);
    editor.log.status = "duplicated " + std::to_string(newSelection.size()) + " objects";
}

static PivotPart pivot_part(Project& project, Sel selected, const bc::Node* object) {
    PivotPart part;
    getv(object, "position", part.position);
    getv(object, "rotation", part.rotation);
    getv(object, "scale", part.scale);
    const Inst* instance = inst_of(project, selected.list, selected.index);
    if (instance && instance->model && instance->model->bmin.x <= instance->model->bmax.x) {
        part.hasBounds = true;
        part.boundsMin = instance->model->bmin;
        part.boundsMax = instance->model->bmax;
    }
    return part;
}

// The paste point: the bottom middle of the models' box (pivot Centre), or the mean position at the lowest
// one (Origin).
void copy_sel(Editor& editor) {
    auto selection = sel_list(editor);
    if (selection.empty())
        return;
    editor.tools.clip.clear();
    std::vector<PivotPart> parts;
    for (auto& item : selection) {
        bc::Node* object = obj(editor.project, item.list, item.index);
        float position[3];
        if (!object || !getv(object, "position", position))
            continue;
        ClipItem clipItem{item.list, *object, {}};
        if (item.list == L_VISUAL)
            for (int collisionIndex : paired_collision(editor, item.index))
                clipItem.cols.push_back(*obj(editor.project, L_COLLISION, collisionIndex));
        editor.tools.clip.push_back(std::move(clipItem));
        parts.push_back(pivot_part(editor.project, item, object));
    }
    if (editor.tools.clip.empty())
        return;
    bool atOrigin = editor.settings.pivotAtOrigin;
    XMFLOAT3 centre = selection_pivot(parts, atOrigin), low, high;
    selection_bounds(parts, low, high);
    float bottom = low.y;
    if (atOrigin) {
        bottom = FLT_MAX;
        for (const PivotPart& part : parts)
            bottom = std::min(bottom, part.position[1]);
    }
    editor.tools.clipPivot = {centre.x, bottom, centre.z};
    editor.tools.clipFrom = editor.project.name;
    editor.log.status = "copied " + std::to_string(editor.tools.clip.size()) +
                        " objects (Ctrl+V pastes at the cursor, also in another map)";
}

void paste_at(Editor& editor, Renderer& renderer, XMFLOAT3 at) {
    if (editor.tools.clip.empty() || !editor.project.loaded)
        return;
    if (editor.tools.snapGrid) {
        at.x = snap_to_step(at.x, editor.tools.gridStep);
        at.z = snap_to_step(at.z, editor.tools.gridStep);
    }
    begin_command(editor.project, "Paste");
    float offset[3] = {at.x - editor.tools.clipPivot.x, at.y - editor.tools.clipPivot.y,
                       at.z - editor.tools.clipPivot.z};
    std::vector<Sel> newSelection;
    int skipped = 0;
    for (auto& item : editor.tools.clip) {
        // This map may not have the list the object came from.
        bc::Node* targetList = list_node(editor.project, item.list);
        if (!targetList) {
            skipped++;
            continue;
        }

        bc::Node node = item.node;
        fresh_guid(node);
        strip_editor_fields(node, true);
        float position[3];
        getv(&node, "position", position);
        for (int axis = 0; axis < 3; axis++)
            position[axis] += offset[axis];
        setv(&node, "position", position);
        targetList->kids.push_back(node);
        newSelection.push_back({item.list, (int)targetList->kids.size() - 1});
        if (bc::Node* collisionList = list_node(editor.project, L_COLLISION))
            for (auto collision : item.cols) {
                strip_editor_fields(collision, true);
                setv(&collision, "position", position);
                collisionList->kids.push_back(collision);
            }
    }
    rebuild(editor, renderer);
    select_set(editor, newSelection);
    editor.log.status = "pasted " + std::to_string(newSelection.size()) + " objects" +
                        (editor.tools.clipFrom != editor.project.name ? " from " + editor.tools.clipFrom : "") +
                        (skipped ? " (" + std::to_string(skipped) + " had no list here)" : "");
}

bool hold_selection(Editor& editor) {
    editor.tools.held.clear();
    std::vector<PivotPart> parts;
    for (auto& selected : sel_list(editor)) {
        bc::Node* object = obj(editor.project, selected.list, selected.index);
        Held item{selected, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {}, 0};
        if (!object || !getv(object, "position", item.startPos))
            continue;
        getv(object, "rotation", item.startRot);
        getv(object, "scale", item.startScale);
        if (selected.list == L_VISUAL)
            item.pairs = paired_collision(editor, selected.index);
        if (Inst* instance = inst_of(editor.project, selected.list, selected.index))
            item.lift = item.startPos[1] - instance->wmin.y;
        editor.tools.held.push_back(item);
        parts.push_back(pivot_part(editor.project, selected, object));
    }
    if (editor.tools.held.empty())
        return false;
    editor.tools.pivot = selection_pivot(parts, editor.settings.pivotAtOrigin);
    return true;
}

// scaleAxis < 0: uniform scale, else along that local axis of each object; the positions spread along the
// primary object's axis (the gizmo's).
void apply_held(Editor& editor, Renderer& renderer, XMFLOAT3 move, FXMMATRIX rot, float scaleMul, int scaleAxis) {
    XMFLOAT3 axisWorld{};
    if (scaleAxis >= 0 && !editor.tools.held.empty()) {
        XMFLOAT3 local{scaleAxis == 0 ? 1.f : 0.f, scaleAxis == 1 ? 1.f : 0.f, scaleAxis == 2 ? 1.f : 0.f};
        XMStoreFloat3(&axisWorld, XMVector3Normalize(XMVector3TransformNormal(
                                      XMLoadFloat3(&local), rotation_of(editor.tools.held[0].startRot))));
    }
    for (auto& item : editor.tools.held) {
        XMFLOAT3 newPos =
            position_about_pivot({item.startPos[0], item.startPos[1], item.startPos[2]}, editor.tools.pivot, rot,
                                 scaleMul, scaleAxis < 0 ? nullptr : &axisWorld, move);
        float position[3] = {newPos.x, newPos.y, newPos.z};
        float rotation[3] = {item.startRot[0], item.startRot[1], item.startRot[2]};
        float scale[3] = {item.startScale[0], item.startScale[1], item.startScale[2]};

        // Euler angles in radians.
        if (!XMMatrixIsIdentity(rot))
            euler_upright(rotation_of(item.startRot) * rot, rotation);

        if (scaleAxis < 0)
            for (float& axisScale : scale)
                axisScale *= scaleMul;
        else
            scale[scaleAxis] *= scaleMul;

        // "Stick to ground": a moved mesh keeps its bottom on whatever is below it.
        if (editor.tools.stickGround && (move.x != 0 || move.z != 0) && item.heldSel.list == L_VISUAL) {
            Hit ground = pick(editor, XMVectorSet(position[0], position[1] + 30, position[2], 1),
                              XMVectorSet(0, -1, 0, 0), item.heldSel.list, item.heldSel.index, true);
            if (ground.inst >= 0)
                position[1] = ground.point.y + item.lift;
        }
        set_transform(editor.project, editor.vfs, renderer, item.heldSel, position, rotation, scale, item.pairs);
    }
}

// The gizmo's edit for scripts and --do; turns about the up axis through the pivot.
bool transform_sel(Editor& editor, Renderer& renderer, XMFLOAT3 move, float yaw, float scaleMul) {
    if (!hold_selection(editor))
        return false;
    begin_command(editor.project, "Transform");
    apply_held(editor, renderer, move, XMMatrixRotationY(yaw), scaleMul, -1);
    return true;
}

// False when the point is behind (or too close to) the camera.
bool to_screen(Renderer& renderer, XMFLOAT3 world, ImVec2& out) {
    XMVECTOR clip = XMVector4Transform(XMVectorSet(world.x, world.y, world.z, 1), XMLoadFloat4x4(&renderer.viewProj));
    float clipW = XMVectorGetW(clip);
    if (clipW < 0.05f)
        return false;
    out = {(XMVectorGetX(clip) / clipW * 0.5f + 0.5f) * renderer.width,
           (0.5f - XMVectorGetY(clip) / clipW * 0.5f) * renderer.height};
    return true;
}

static float seg_dist(ImVec2 point, ImVec2 start, ImVec2 end) {
    float dx = end.x - start.x;
    float dy = end.y - start.y;
    float lengthSq = dx * dx + dy * dy;
    float along =
        lengthSq > 0 ? std::clamp(((point.x - start.x) * dx + (point.y - start.y) * dy) / lengthSq, 0.f, 1.f) : 0;
    float offsetX = start.x + dx * along - point.x;
    float offsetY = start.y + dy * along - point.y;
    return sqrtf(offsetX * offsetX + offsetY * offsetY);
}
static const XMFLOAT3 kAxis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
static const ImU32 kAxisCol[3] = {IM_COL32(235, 70, 60, 255), IM_COL32(90, 220, 80, 255), IM_COL32(70, 130, 255, 255)};

// Constant size on screen.
static float gizmo_len(EditTools& tools, Renderer& renderer) {
    return std::max(0.3f, XMVectorGetX(XMVector3Length(XMLoadFloat3(&tools.pivot) - XMLoadFloat3(&renderer.cam.pos))) *
                              0.14f);
}

// In scale mode the primary object's local axis, otherwise the world axis.
static XMFLOAT3 gizmo_axis(EditTools& tools, int axis) {
    if (tools.gizmo != 2 || tools.held.empty())
        return kAxis[axis];
    XMFLOAT3 result;
    XMStoreFloat3(&result, XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&kAxis[axis]),
                                                                       rotation_of(tools.held[0].startRot))));
    return result;
}

static XMFLOAT3 add3(XMFLOAT3 base, XMFLOAT3 add, float factor = 1) {
    return {base.x + add.x * factor, base.y + add.y * factor, base.z + add.z * factor};
}

// Points behind the camera go far off screen.
static std::vector<ImVec2> ring_points(EditTools& tools, Renderer& renderer, int axis) {
    std::vector<ImVec2> points;
    float length = gizmo_len(tools, renderer);
    XMFLOAT3 sideU = kAxis[(axis + 1) % 3], sideV = kAxis[(axis + 2) % 3];
    for (int step = 0; step <= 48; step++) {
        float angle = step * XM_2PI / 48;
        ImVec2 screen;
        if (to_screen(renderer, add3(add3(tools.pivot, sideU, cosf(angle) * length), sideV, sinf(angle) * length),
                      screen))
            points.push_back(screen);
        else
            points.push_back({-1e5f, -1e5f});
    }
    return points;
}

static int gizmo_pick(EditTools& tools, Renderer& renderer, ImVec2 mouse) {
    float length = gizmo_len(tools, renderer);
    ImVec2 centre;
    if (!to_screen(renderer, tools.pivot, centre))
        return -1;

    if (tools.gizmo == 1) {
        int best = -1;
        float bestDist = 8;
        for (int axis = 0; axis < 3; axis++) {
            auto points = ring_points(tools, renderer, axis);
            for (size_t segment = 0; segment + 1 < points.size(); segment++) {
                float dist = seg_dist(mouse, points[segment], points[segment + 1]);
                if (dist < bestDist) {
                    bestDist = dist;
                    best = axis;
                }
            }
        }
        return best;
    }

    // The XZ plane square is tested first: it sits between the axes.
    if (tools.gizmo == 0) {
        ImVec2 corners[4];
        float inner = length * 0.22f;
        float outer = length * 0.45f;
        bool ok = to_screen(renderer, add3(tools.pivot, {inner, 0, inner}), corners[0]) &&
                  to_screen(renderer, add3(tools.pivot, {outer, 0, inner}), corners[1]) &&
                  to_screen(renderer, add3(tools.pivot, {outer, 0, outer}), corners[2]) &&
                  to_screen(renderer, add3(tools.pivot, {inner, 0, outer}), corners[3]);
        if (ok) {
            // Either sign counts: seen from below the plane, the square's corners run the other way round.
            bool sameSide = true;
            float firstCross = 0;
            for (int corner = 0; corner < 4; corner++) {
                ImVec2 edge{corners[(corner + 1) % 4].x - corners[corner].x,
                            corners[(corner + 1) % 4].y - corners[corner].y};
                float cross = edge.x * (mouse.y - corners[corner].y) - edge.y * (mouse.x - corners[corner].x);
                if (corner == 0)
                    firstCross = cross;
                else if (cross * firstCross < 0)
                    sameSide = false;
            }
            if (sameSide)
                return 3;
        }
    }

    if (tools.gizmo == 2 && fabsf(mouse.x - centre.x) < 9 && fabsf(mouse.y - centre.y) < 9)
        return 3;

    int best = -1;
    float bestDist = 9;
    for (int axis = 0; axis < 3; axis++) {
        ImVec2 tip;
        if (!to_screen(renderer, add3(tools.pivot, gizmo_axis(tools, axis), length), tip))
            continue;
        float dist = seg_dist(mouse, centre, tip);
        if (dist < bestDist) {
            bestDist = dist;
            best = axis;
        }
    }
    return best;
}

static void gizmo_draw(EditTools& tools, Renderer& renderer, ImDrawList* drawList) {
    XMFLOAT3 keep = tools.pivot;
    tools.pivot = add3(tools.pivot, tools.gizmoDrawOffset);
    gizmo_draw_at(tools, renderer, drawList);
    tools.pivot = keep;
}

void gizmo_draw_at(EditTools& tools, Renderer& renderer, ImDrawList* drawList) {
    float length = gizmo_len(tools, renderer);
    ImVec2 centre;
    if (!to_screen(renderer, tools.pivot, centre))
        return;
    auto hot = [&tools](int handle) {
        return tools.gizmoDrag == handle || (tools.gizmoDrag < 0 && tools.gizmoHover == handle);
    };

    if (tools.gizmo == 1) {
        for (int axis = 0; axis < 3; axis++) {
            auto points = ring_points(tools, renderer, axis);
            drawList->AddPolyline(points.data(), (int)points.size(),
                                  hot(axis) ? IM_COL32(255, 230, 60, 255) : kAxisCol[axis], 0, hot(axis) ? 3.5f : 2.f);
        }
        return;
    }

    for (int axis = 0; axis < 3; axis++) {
        ImVec2 tip;
        if (!to_screen(renderer, add3(tools.pivot, gizmo_axis(tools, axis), length), tip))
            continue;
        ImU32 color = hot(axis) ? IM_COL32(255, 230, 60, 255) : kAxisCol[axis];
        drawList->AddLine(centre, tip, color, hot(axis) ? 4.f : 2.5f);
        if (tools.gizmo == 0) {
            float dx = tip.x - centre.x;
            float dy = tip.y - centre.y;
            float lineLength = std::max(1.f, sqrtf(dx * dx + dy * dy));
            dx /= lineLength;
            dy /= lineLength;
            drawList->AddTriangleFilled({tip.x + dx * 12, tip.y + dy * 12}, {tip.x - dy * 6, tip.y + dx * 6},
                                        {tip.x + dy * 6, tip.y - dx * 6}, color);
        } else
            drawList->AddRectFilled({tip.x - 6, tip.y - 6}, {tip.x + 6, tip.y + 6}, color);
    }

    if (tools.gizmo == 0) {
        ImVec2 corners[4];
        float inner = length * 0.22f;
        float outer = length * 0.45f;
        if (to_screen(renderer, add3(tools.pivot, {inner, 0, inner}), corners[0]) &&
            to_screen(renderer, add3(tools.pivot, {outer, 0, inner}), corners[1]) &&
            to_screen(renderer, add3(tools.pivot, {outer, 0, outer}), corners[2]) &&
            to_screen(renderer, add3(tools.pivot, {inner, 0, outer}), corners[3]))
            drawList->AddQuadFilled(corners[0], corners[1], corners[2], corners[3],
                                    hot(3) ? IM_COL32(255, 230, 60, 150) : IM_COL32(230, 200, 60, 80));
    }
    if (tools.gizmo == 2)
        drawList->AddRectFilled({centre.x - 7, centre.y - 7}, {centre.x + 7, centre.y + 7},
                                hot(3) ? IM_COL32(255, 230, 60, 255) : IM_COL32(230, 230, 230, 230));
}

static float axis_param(EditTools& tools, XMFLOAT3 axis, FXMVECTOR rayOrigin, FXMVECTOR rayDir, bool& ok) {
    return closest_on_axis(XMLoadFloat3(&tools.pivot), XMLoadFloat3(&axis), rayOrigin, rayDir, ok);
}
// axisDir must have unit length; ok is false when the ray runs parallel to it.
float closest_on_axis(FXMVECTOR point, FXMVECTOR axisDir, FXMVECTOR rayOrigin, GXMVECTOR rayDir, bool& ok) {
    XMVECTOR toPivot = point - rayOrigin;
    float axisDotRay = XMVectorGetX(XMVector3Dot(axisDir, rayDir));
    float axisDotPivot = XMVectorGetX(XMVector3Dot(axisDir, toPivot));
    float rayDotPivot = XMVectorGetX(XMVector3Dot(rayDir, toPivot));
    float denominator = 1 - axisDotRay * axisDotRay;
    ok = denominator > 1e-4f;
    return ok ? (axisDotRay * rayDotPivot - axisDotPivot) / denominator : 0;
}

static bool plane_hit(const EditTools& tools, XMFLOAT3 normal, FXMVECTOR rayOrigin, FXMVECTOR rayDir, XMFLOAT3& out) {
    XMVECTOR normalDir = XMLoadFloat3(&normal);
    float normalDotRay = XMVectorGetX(XMVector3Dot(normalDir, rayDir));
    if (fabsf(normalDotRay) < 1e-4f)
        return false;
    float distance = XMVectorGetX(XMVector3Dot(normalDir, XMLoadFloat3(&tools.pivot) - rayOrigin)) / normalDotRay;
    if (distance < 0 || distance > 5000)
        return false;
    XMStoreFloat3(&out, rayOrigin + rayDir * distance);
    return true;
}

static const char* const kGizmoName[3] = {"Move", "Rotate", "Scale"};

static void gizmo_begin(Project& project, EditTools& tools, Renderer& renderer, int handle, FXMVECTOR rayOrigin,
                        FXMVECTOR rayDir, ImVec2 mouse) {
    begin_command(project, kGizmoName[tools.gizmo]);
    tools.gizmoDrag = handle;
    tools.gizmoMouseStart = mouse;
    tools.gizmoDrawOffset = {0, 0, 0};
    bool ok = true;
    if (tools.gizmo == 0 && handle < 3)
        tools.gizmoAxisStart = axis_param(tools, kAxis[handle], rayOrigin, rayDir, ok);
    if (tools.gizmo == 0 && handle == 3)
        ok = plane_hit(tools, {0, 1, 0}, rayOrigin, rayDir, tools.gizmoPlaneHit);
    if (tools.gizmo == 1) {
        tools.gizmoAxisWorld = kAxis[handle];
        ok = plane_hit(tools, tools.gizmoAxisWorld, rayOrigin, rayDir, tools.gizmoPlaneHit);
    }
    if (tools.gizmo == 2 && handle < 3) {
        ImVec2 centre, tip;
        tools.gizmoAxisWorld = gizmo_axis(tools, handle);
        if (to_screen(renderer, tools.pivot, centre) &&
            to_screen(renderer, add3(tools.pivot, tools.gizmoAxisWorld, gizmo_len(tools, renderer)), tip)) {
            float dx = tip.x - centre.x;
            float dy = tip.y - centre.y;
            float lineLength = std::max(1.f, sqrtf(dx * dx + dy * dy));
            tools.gizmoAxisScreen = {dx / lineLength, dy / lineLength};
        }
    }
    if (!ok)
        tools.gizmoDrag = -1;
}

static void gizmo_update(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir, ImVec2 mouse) {
    const Held& primary = editor.tools.held[0];
    XMFLOAT3 move{0, 0, 0};
    if (editor.tools.gizmo == 0) {
        // Snapping puts the primary object on the grid.
        if (editor.tools.gizmoDrag < 3) {
            bool ok;
            float along = axis_param(editor.tools, kAxis[editor.tools.gizmoDrag], rayOrigin, rayDir, ok);
            if (!ok)
                return;
            float delta = along - editor.tools.gizmoAxisStart;
            if (editor.tools.snapGrid)
                delta = snap_to_step(primary.startPos[editor.tools.gizmoDrag] + delta, editor.tools.gridStep) -
                        primary.startPos[editor.tools.gizmoDrag];
            (&move.x)[editor.tools.gizmoDrag] = delta;
        } else {
            XMFLOAT3 planeHit;
            if (!plane_hit(editor.tools, {0, 1, 0}, rayOrigin, rayDir, planeHit))
                return;
            move = {planeHit.x - editor.tools.gizmoPlaneHit.x, 0, planeHit.z - editor.tools.gizmoPlaneHit.z};
            if (editor.tools.snapGrid) {
                move.x = snap_to_step(primary.startPos[0] + move.x, editor.tools.gridStep) - primary.startPos[0];
                move.z = snap_to_step(primary.startPos[2] + move.z, editor.tools.gridStep) - primary.startPos[2];
            }
        }
        apply_held(editor, renderer, move, XMMatrixIdentity(), 1, -1);
        editor.tools.gizmoDrawOffset = move;
        editor.log.status = "move " + std::to_string(move.x).substr(0, 6) + " " + std::to_string(move.y).substr(0, 6) +
                            " " + std::to_string(move.z).substr(0, 6) + " m";
    } else if (editor.tools.gizmo == 1) {
        XMFLOAT3 planeHit;
        if (!plane_hit(editor.tools, editor.tools.gizmoAxisWorld, rayOrigin, rayDir, planeHit))
            return;
        XMVECTOR fromDir =
            XMVector3Normalize(XMLoadFloat3(&editor.tools.gizmoPlaneHit) - XMLoadFloat3(&editor.tools.pivot));
        XMVECTOR toDir = XMVector3Normalize(XMLoadFloat3(&planeHit) - XMLoadFloat3(&editor.tools.pivot));
        XMVECTOR axisDir = XMLoadFloat3(&editor.tools.gizmoAxisWorld);
        float angle = atan2f(XMVectorGetX(XMVector3Dot(XMVector3Cross(fromDir, toDir), axisDir)),
                             XMVectorGetX(XMVector3Dot(fromDir, toDir)));
        if (editor.tools.snapAngle)
            angle = XMConvertToRadians(snap_to_step(XMConvertToDegrees(angle), editor.tools.angleStep));
        // Whichever way DirectXMath turns: take the direction that carries fromDir to toDir.
        XMMATRIX turn = XMMatrixRotationAxis(axisDir, angle);
        if (XMVectorGetX(XMVector3Dot(XMVector3Transform(fromDir, turn), toDir)) <
            XMVectorGetX(XMVector3Dot(XMVector3Transform(fromDir, XMMatrixRotationAxis(axisDir, -angle)), toDir)))
            turn = XMMatrixRotationAxis(axisDir, -angle);
        apply_held(editor, renderer, {0, 0, 0}, turn, 1, -1);
        editor.tools.gizmoAngle = XMConvertToDegrees(angle);
        editor.log.status = "rotate " + std::to_string((int)roundf(editor.tools.gizmoAngle)) + " deg";
    } else {
        // Centre box: the mouse distance right / up sets the factor.
        float pixels = editor.tools.gizmoDrag == 3
                           ? (mouse.x - editor.tools.gizmoMouseStart.x) - (mouse.y - editor.tools.gizmoMouseStart.y)
                           : (mouse.x - editor.tools.gizmoMouseStart.x) * editor.tools.gizmoAxisScreen.x +
                                 (mouse.y - editor.tools.gizmoMouseStart.y) * editor.tools.gizmoAxisScreen.y;
        float factor = std::max(0.02f, 1 + pixels * 0.008f);
        int axis = editor.tools.gizmoDrag == 3 ? 0 : editor.tools.gizmoDrag;
        float primaryScale = primary.startScale[axis];
        if (editor.tools.snapScale && fabsf(primaryScale) > 1e-4f)
            factor = std::max(editor.tools.scaleStep, snap_to_step(primaryScale * factor, editor.tools.scaleStep)) /
                     primaryScale;
        apply_held(editor, renderer, {0, 0, 0}, XMMatrixIdentity(), factor,
                   editor.tools.gizmoDrag == 3 ? -1 : editor.tools.gizmoDrag);
        editor.log.status = "scale x" + std::to_string(factor).substr(0, 5);
    }
}

// Turned by yaw about the up axis, optionally tilted to the surface normal, its lowest point on the surface.
void stand_on(const Model& modelData, XMFLOAT3 at, XMFLOAT3 normal, float yaw, float scale, bool align,
              float position[3], float rotation[3]) {
    XMMATRIX turn = rotation_of(std::array<float, 3>{0, yaw, 0}.data());
    XMVECTOR up = XMVectorSet(0, 1, 0, 0);
    XMVECTOR normalDir = XMVector3Normalize(XMLoadFloat3(&normal));
    if (align && XMVectorGetY(normalDir) < 0.9999f) {
        XMVECTOR tiltAxis = XMVector3Normalize(XMVector3Cross(up, normalDir));
        float tiltAngle = acosf(std::clamp(XMVectorGetY(normalDir), -1.f, 1.f));
        XMMATRIX tilt = XMMatrixRotationAxis(tiltAxis, tiltAngle);
        if (XMVectorGetX(XMVector3Dot(XMVector3TransformNormal(up, tilt), normalDir)) < 0.99f)
            tilt = XMMatrixRotationAxis(tiltAxis, -tiltAngle);
        turn = turn * tilt;
    }
    euler_of(turn, rotation);

    // The model's up direction after the rotation: sink its lowest point onto the surface along it.
    XMVECTOR modelUp = XMVector3TransformNormal(up, rotation_of(rotation));
    XMVECTOR pos = XMLoadFloat3(&at) - modelUp * (modelData.bmin.y * scale);
    position[0] = XMVectorGetX(pos);
    position[1] = XMVectorGetY(pos);
    position[2] = XMVectorGetZ(pos);
}

XMFLOAT3 view_centre_point(Editor& editor, const Renderer& renderer) {
    XMVECTOR cameraPos = XMLoadFloat3(&renderer.cam.pos),
             fwd = XMVectorSet(cosf(renderer.cam.pitch) * sinf(renderer.cam.yaw), sinf(renderer.cam.pitch),
                               cosf(renderer.cam.pitch) * cosf(renderer.cam.yaw), 0);
    Hit hit = pick(editor, cameraPos, fwd, -1, -1, true);
    XMFLOAT3 hitPoint;
    if (hit.inst >= 0)
        hitPoint = hit.point;
    else
        XMStoreFloat3(&hitPoint, cameraPos + fwd * 10);
    return hitPoint;
}

void start_place_tool(EditTools& tools, const std::string& modelName) {
    tools.placeModel = modelName;
    tools.placePrefab.clear();
    tools.tool = T_PLACE;
    tools.placeYaw = tools.placeRandomYaw ? random_between(tools, 0, XM_2PI) : 0;
}
void start_place_prefab(EditTools& tools, const std::string& id, bool linked) {
    tools.placePrefab = id;
    tools.placeModel.clear();
    tools.placeLinked = linked;
    tools.tool = T_PLACE;
    tools.placeYaw = tools.placeRandomYaw ? random_between(tools, 0, XM_2PI) : 0;
}
void add_to_brush(EditTools& tools, const std::string& modelName) {
    if (std::find(tools.brushModels.begin(), tools.brushModels.end(), modelName) == tools.brushModels.end())
        tools.brushModels.push_back(modelName);
    tools.tool = T_BRUSH;
}
void place_at_view_centre(Editor& editor, Renderer& renderer, const std::string& modelName) {
    XMFLOAT3 hitPoint = view_centre_point(editor, renderer);
    float position[3] = {hitPoint.x, hitPoint.y, hitPoint.z};
    int visualIndex = place_model(editor, renderer, modelName, position, editor.tools.withCollision);
    if (visualIndex >= 0)
        select_only(editor, {L_VISUAL, visualIndex});
}

Hit ground_below(Editor& editor, float posX, float posZ, float fromY) {
    return pick(editor, XMVectorSet(posX, fromY, posZ, 1), XMVectorSet(0, -1, 0, 0), -1, -1, true);
}

static int probe_at(const Project& project, XMFLOAT3 point) {
    int best = -1;
    float bestScore = 1e30f;
    for (int index = 0; index < (int)project.probes.size(); index++) {
        auto& probe = project.probes[index];
        // The distance in units of the probe's half size, along the worst axis (below 1 = inside).
        float score = std::max({fabsf(point.x - probe.pos.x) / std::max(probe.ext.x, 0.5f),
                                fabsf(point.y - probe.pos.y) / std::max(probe.ext.y, 0.5f),
                                fabsf(point.z - probe.pos.z) / std::max(probe.ext.z, 0.5f)});
        if (score < bestScore) {
            bestScore = score;
            best = index;
        }
    }
    return best;
}

// render_scene calls it after the opaque pass.
void draw_ghost(const Project& project, Vfs& vfs, const EditTools& tools, Renderer& renderer) {
    bool dragging = !tools.dropModel.empty() || !tools.dropPrefab.empty();
    bool prefab = dragging ? !tools.dropPrefab.empty() : !tools.placePrefab.empty();
    const std::string& shown = !tools.dropModel.empty() ? tools.dropModel : tools.placeModel;
    if ((tools.tool != T_PLACE && !dragging) || !tools.ghostOk || (!prefab && shown.empty()))
        return;
    bind_mesh_pipeline(renderer, false);
    // Without a probe: flat ambient light only.
    XMFLOAT4 flat[9] = {};
    float ambient = avg_ambient(project) / 0.282095f;
    flat[0] = {ambient, ambient, ambient, 0};
    int probeIndex = probe_at(project, {tools.ghostPosition[0], tools.ghostPosition[1], tools.ghostPosition[2]});
    const XMFLOAT4* light = probeIndex >= 0 ? project.probes[probeIndex].sh : flat;
    XMMATRIX ghostWorld = XMLoadFloat4x4(&tools.ghostWorld);
    std::vector<ModelPlacement> single{{shown, {}}};
    XMStoreFloat4x4(&single[0].world, XMMatrixIdentity());
    for (const ModelPlacement& part : prefab ? tools.ghostParts : single) {
        Model* ghostModel = model(vfs, renderer, part.model);
        if (!ghostModel->surfaces.empty())
            draw_model(renderer, *ghostModel, XMLoadFloat4x4(&part.world) * ghostWorld, light, {0.2f, 1.f, 0.4f, 0.35f},
                       false, 0, false);
    }
}

void tool_lines(Editor& editor, Renderer& renderer) {
    if (editor.tools.tool != T_BRUSH || !editor.tools.brushHitOk)
        return;
    uint32_t color = editor.tools.brushErase ? rgba({1, 0.3f, 0.25f}) : rgba({0.3f, 0.9f, 1});
    XMFLOAT3 prev{};
    bool have = false;
    for (int step = 0; step <= 32; step++) {
        float angle = step * XM_2PI / 32;
        float pointX = editor.tools.brushHit.x + cosf(angle) * editor.tools.brushRadius;
        float pointZ = editor.tools.brushHit.z + sinf(angle) * editor.tools.brushRadius;
        Hit ground = ground_below(editor, pointX, pointZ, editor.tools.brushHit.y + 40);
        XMFLOAT3 point{pointX, (ground.inst >= 0 ? ground.point.y : editor.tools.brushHit.y) + 0.15f, pointZ};
        if (have)
            line(renderer, prev, point, color);
        prev = point;
        have = true;
    }
}

void dab(Editor& editor, Renderer& renderer, XMFLOAT3 centre) {
    if (editor.tools.brushModels.empty()) {
        editor.log.status = "brush: add models in the asset browser (Add to brush)";
        return;
    }
    std::set<std::string> brushSet(editor.tools.brushModels.begin(), editor.tools.brushModels.end());

    if (editor.tools.brushErase) {
        std::vector<Sel> gone;
        for (auto& instance : editor.project.inst)
            if (instance.list == L_VISUAL && brushSet.count(instance.label) &&
                hypotf(instance.pos.x - centre.x, instance.pos.z - centre.z) < editor.tools.brushRadius)
                gone.push_back({instance.list, instance.index});
        if (!gone.empty()) {
            delete_objects(editor, renderer, gone);
            editor.log.status = "brush erased " + std::to_string(gone.size());
        }
        return;
    }

    int placed = 0;
    float minNy = cosf(XMConvertToRadians(editor.tools.brushMaxSlope));
    for (int modelIndex = 0; modelIndex < editor.tools.brushCount; modelIndex++) {
        for (int attempt = 0; attempt < 6; attempt++) {
            // Evenly spread over the circle's area.
            float radius = editor.tools.brushRadius * sqrtf(random_between(editor.tools, 0, 1));
            float angle = random_between(editor.tools, 0, XM_2PI);
            float spotX = centre.x + cosf(angle) * radius;
            float spotZ = centre.z + sinf(angle) * radius;
            Hit ground = ground_below(editor, spotX, spotZ, centre.y + 60);
            if (ground.inst < 0)
                continue;
            if (brushSet.count(editor.project.inst[ground.inst].label))
                continue;  // not on top of what the brush placed
            if (ground.normal.y < minNy)
                continue;  // too steep

            bool close = false;
            for (auto& instance : editor.project.inst)
                if (instance.list == L_VISUAL && brushSet.count(instance.label) &&
                    hypotf(instance.pos.x - spotX, instance.pos.z - spotZ) < editor.tools.brushSpacing) {
                    close = true;
                    break;
                }
            if (close)
                continue;

            const std::string& name = editor.tools.brushModels[(size_t)random_between(
                editor.tools, 0, (float)editor.tools.brushModels.size() - 0.001f)];
            Model* brushModel = model(editor.vfs, renderer, name);
            if (brushModel->surfaces.empty())
                break;
            float randomScale = random_between(editor.tools, editor.tools.brushScaleMin,
                                               std::max(editor.tools.brushScaleMin, editor.tools.brushScaleMax));
            float position[3], rotation[3];
            float scale[3] = {randomScale, randomScale, randomScale};
            stand_on(*brushModel, ground.point, ground.normal, random_between(editor.tools, 0, XM_2PI), randomScale,
                     editor.tools.brushAlign, position, rotation);
            if (place_model(editor, renderer, name, position, editor.tools.brushCollision, rotation, scale, false) >= 0)
                placed++;
            break;
        }
    }
    if (placed)
        editor.log.status = "brush placed " + std::to_string(placed);
}

// One command until the stroke ends (editor.tools.stroke = false).
void brush_begin(Editor& editor, Renderer& renderer, XMFLOAT3 at) {
    begin_command(editor.project, editor.tools.brushErase ? "Erase with the brush" : "Paint with the brush");
    editor.tools.stroke = true;
    dab(editor, renderer, at);
    editor.tools.lastDab = at;
}

void ray_from_mouse(const Renderer& renderer, float mouseX, float mouseY, XMVECTOR& rayOrigin, XMVECTOR& rayDir) {
    XMMATRIX inverse = XMMatrixInverse(nullptr, XMLoadFloat4x4(&renderer.viewProj));
    float ndcX = mouseX / renderer.width * 2 - 1;
    float ndcY = 1 - mouseY / renderer.height * 2;
    XMVECTOR nearPoint = XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 0, 1), inverse);
    XMVECTOR farPoint = XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 1, 1), inverse);
    rayOrigin = nearPoint;
    rayDir = XMVector3Normalize(farPoint - nearPoint);
}

// As the ghost shows it; with grid snapping, on the surface below the snapped point.
bool place_spot(Editor& editor, const Model& placed, FXMVECTOR rayOrigin, FXMVECTOR rayDir, bool align) {
    EditTools& tools = editor.tools;
    tools.ghostOk = false;
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, true);
    if (hit.inst < 0)
        return false;
    XMFLOAT3 at = hit.point, normal = hit.normal;
    if (tools.snapGrid) {
        Hit ground =
            ground_below(editor, snap_to_step(at.x, tools.gridStep), snap_to_step(at.z, tools.gridStep), at.y + 30);
        if (ground.inst >= 0) {
            at = ground.point;
            normal = ground.normal;
        }
    }
    float yaw = tools.snapAngle ? XMConvertToRadians(snap_to_step(XMConvertToDegrees(tools.placeYaw), tools.angleStep))
                                : tools.placeYaw;
    stand_on(placed, at, normal, yaw, tools.placeScale, align, tools.ghostPosition, tools.ghostRotation);
    tools.ghostScale = tools.placeScale;
    XMStoreFloat4x4(&tools.ghostWorld,
                    XMMatrixScaling(tools.ghostScale, tools.ghostScale, tools.ghostScale) *
                        rotation_of(tools.ghostRotation) *
                        XMMatrixTranslation(tools.ghostPosition[0], tools.ghostPosition[1], tools.ghostPosition[2]));
    tools.ghostOk = true;
    return true;
}
static void roll_next_placement(EditTools& tools) {
    if (tools.placeRandomYaw)
        tools.placeYaw = random_between(tools, 0, XM_2PI);
    if (tools.placeJitter > 0)
        tools.placeScale = std::max(0.05f, 1 + random_between(tools, -tools.placeJitter, tools.placeJitter));
}
// Inside the caller's command.
static int place_at_ghost(Editor& editor, Renderer& renderer, const std::string& name) {
    EditTools& tools = editor.tools;
    float scale[3] = {tools.ghostScale, tools.ghostScale, tools.ghostScale};
    int placedIndex = place_model(editor, renderer, name, tools.ghostPosition, tools.withCollision, tools.ghostRotation,
                                  scale, false);
    if (placedIndex >= 0)
        select_only(editor, {L_VISUAL, placedIndex});
    roll_next_placement(tools);
    return placedIndex;
}
static int place_prefab_at_ghost(Editor& editor, Renderer& renderer, const std::string& id,
                                 const std::string& commandName) {
    EditTools& tools = editor.tools;
    XMFLOAT3 at{tools.ghostPosition[0], tools.ghostPosition[1], tools.ghostPosition[2]};
    PrefabFrame frame = frame_at(at, tools.ghostRotation, tools.ghostScale);
    int placed = place_prefab(editor, renderer, id, frame, tools.placeLinked, commandName);
    roll_next_placement(tools);
    return placed;
}
// Re-reads the library only when the prefab or the library changed. A prefab's pivot is its lowest point, so
// the stand-in's bounds start there.
static bool ready_prefab_ghost(Editor& editor, const std::string& id, Model& standIn) {
    standIn.bmin = {0, 0, 0};
    standIn.bmax = {0, 0, 0};
    EditTools& tools = editor.tools;
    PrefabLibrary* library = open_library(editor);
    const PrefabEntry* entry = library ? find_prefab(*library, id) : nullptr;
    if (!entry)
        return false;
    std::string ghostFor = id + "@" + std::to_string(library->revision);
    if (tools.ghostPartsFor != ghostFor) {
        prefab_ghost(entry->prefab, tools.ghostParts);
        tools.ghostPartsFor = ghostFor;
    }
    return true;
}

static void place_tool_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir) {
    ImGuiIO& io = ImGui::GetIO();
    editor.tools.ghostOk = false;
    if (io.WantCaptureMouse || (editor.tools.placeModel.empty() && editor.tools.placePrefab.empty()))
        return;
    if (!editor.tools.placePrefab.empty()) {
        Model standIn;
        if (ready_prefab_ghost(editor, editor.tools.placePrefab, standIn) &&
            place_spot(editor, standIn, rayOrigin, rayDir, editor.tools.placeAlign) &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            place_prefab_at_ghost(editor, renderer, editor.tools.placePrefab, "Place prefab");
        return;
    }
    Model* placeModel = model(editor.vfs, renderer, editor.tools.placeModel);
    if (placeModel->surfaces.empty())
        return;
    if (io.KeyCtrl && io.MouseWheel != 0)
        editor.tools.placeYaw +=
            XMConvertToRadians(io.MouseWheel > 0 ? editor.tools.angleStep : -editor.tools.angleStep);
    if (place_spot(editor, *placeModel, rayOrigin, rayDir, editor.tools.placeAlign) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        begin_command(editor.project, "Place " + editor.tools.placeModel);
        place_at_ghost(editor, renderer, editor.tools.placeModel);
    }
}

int drop_model(Editor& editor, Renderer& renderer, const std::string& name, FXMVECTOR rayOrigin, FXMVECTOR rayDir,
               bool align) {
    Model* dropped = model(editor.vfs, renderer, name);
    if (dropped->surfaces.empty() || !place_spot(editor, *dropped, rayOrigin, rayDir, align)) {
        editor.log.status = dropped->surfaces.empty() ? "model has no static mesh: " + name : "no surface there";
        return -1;
    }
    begin_command(editor.project, "Drag in " + name);
    return place_at_ghost(editor, renderer, name);
}
int drop_prefab(Editor& editor, Renderer& renderer, const std::string& id, FXMVECTOR rayOrigin, FXMVECTOR rayDir,
                bool align) {
    Model standIn;
    if (!ready_prefab_ghost(editor, id, standIn) || !place_spot(editor, standIn, rayOrigin, rayDir, align)) {
        editor.log.status = "no surface there";
        return 0;
    }
    return place_prefab_at_ghost(editor, renderer, id, "Drag in");
}
// True while an asset is dragged over the 3D view: the tools take no other input then.
static bool drop_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir) {
    const ImGuiPayload* payload = ImGui::GetDragDropPayload();
    EditTools& tools = editor.tools;
    bool effect = payload && payload->IsDataType(kParticlePayload);
    bool decal = payload && payload->IsDataType(kMaterialPayload);
    if (effect || decal || (payload && payload->IsDataType(kSoundPayload))) {
        bool overPanel =
            ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        bool released = !overPanel && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
        if (released && effect)
            drop_effect(editor, renderer, (const char*)payload->Data, rayOrigin, rayDir);
        else if (released && decal)
            drop_decal(editor, renderer, (const char*)payload->Data, rayOrigin, rayDir);
        else if (released)
            drop_sound(editor, renderer, (const char*)payload->Data, rayOrigin, rayDir);
        return true;
    }
    bool prefab = payload && payload->IsDataType(kPrefabPayload);
    tools.dropModel.clear();
    tools.dropPrefab.clear();
    if (!payload || !(prefab || payload->IsDataType(kModelPayload)))
        return false;
    std::string& dropped = prefab ? tools.dropPrefab : tools.dropModel;
    dropped = (const char*)payload->Data;
    tools.ghostOk = false;
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
        return true;  // over a panel: nothing to place
    bool align = ImGui::GetIO().KeyAlt || tools.placeAlign;
    bool release = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    if (prefab) {
        Model standIn;
        if (release)
            drop_prefab(editor, renderer, dropped, rayOrigin, rayDir, align);
        else if (ready_prefab_ghost(editor, dropped, standIn))
            place_spot(editor, standIn, rayOrigin, rayDir, align);
    } else if (release)
        drop_model(editor, renderer, dropped, rayOrigin, rayDir, align);
    else if (Model* droppedModel = model(editor.vfs, renderer, dropped); !droppedModel->surfaces.empty())
        place_spot(editor, *droppedModel, rayOrigin, rayDir, align);
    return true;
}

static void brush_tool_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir) {
    ImGuiIO& io = ImGui::GetIO();
    bool overUi = io.WantCaptureMouse;
    editor.tools.brushHitOk = false;
    if (overUi && !editor.tools.stroke)
        return;
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, true);
    if (hit.inst >= 0) {
        editor.tools.brushHit = hit.point;
        editor.tools.brushHitOk = true;
    }
    editor.tools.brushErase = io.KeyShift;
    if (io.KeyCtrl && io.MouseWheel != 0)
        editor.tools.brushRadius =
            std::clamp(editor.tools.brushRadius * (io.MouseWheel > 0 ? 1.15f : 0.87f), 0.5f, 80.f);
    if (!overUi && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && editor.tools.brushHitOk)
        brush_begin(editor, renderer, editor.tools.brushHit);
    else if (editor.tools.stroke && ImGui::IsMouseDown(ImGuiMouseButton_Left) && editor.tools.brushHitOk &&
             hypotf(editor.tools.brushHit.x - editor.tools.lastDab.x,
                    editor.tools.brushHit.z - editor.tools.lastDab.z) >
                 std::max(editor.tools.brushRadius * 0.6f, editor.tools.brushSpacing)) {
        dab(editor, renderer, editor.tools.brushHit);
        editor.tools.lastDab = editor.tools.brushHit;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        editor.tools.stroke = false;
}

static void drag_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir, ImVec2 mouse) {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        editor.tools.dragging = false;
        return;
    }
    if (editor.tools.dragMode == 0) {  // on the horizontal plane through the grab point
        float rayDirY = XMVectorGetY(rayDir);
        if (fabsf(rayDirY) < 1e-4f)
            return;
        float distance = (editor.tools.dragPlaneY - XMVectorGetY(rayOrigin)) / rayDirY;
        if (distance < 0 || distance > 3000)
            return;
        XMFLOAT3 planeHit;
        XMStoreFloat3(&planeHit, rayOrigin + rayDir * distance);
        XMFLOAT3 move{planeHit.x - editor.tools.dragHit0.x, 0, planeHit.z - editor.tools.dragHit0.z};
        if (editor.tools.snapGrid) {
            move.x = snap_to_step(editor.tools.held[0].startPos[0] + move.x, editor.tools.gridStep) -
                     editor.tools.held[0].startPos[0];
            move.z = snap_to_step(editor.tools.held[0].startPos[2] + move.z, editor.tools.gridStep) -
                     editor.tools.held[0].startPos[2];
        }
        apply_held(editor, renderer, move, XMMatrixIdentity(), 1, -1);
    } else if (editor.tools.dragMode == 1) {  // height: screen y
        float dist = XMVectorGetX(XMVector3Length(XMLoadFloat3(&editor.tools.pivot) - XMLoadFloat3(&renderer.cam.pos)));
        float rise = -(mouse.y - editor.tools.dragMouseY0) * dist * 0.0015f;
        if (editor.tools.snapGrid)
            rise = snap_to_step(editor.tools.held[0].startPos[1] + rise, editor.tools.gridStep * 0.25f) -
                   editor.tools.held[0].startPos[1];
        apply_held(editor, renderer, {0, rise, 0}, XMMatrixIdentity(), 1, -1);
    } else {  // yaw about the pivot
        float yaw = (mouse.x - editor.tools.dragMouseX0) * 0.01f;
        if (editor.tools.snapAngle)
            yaw = XMConvertToRadians(snap_to_step(XMConvertToDegrees(yaw), editor.tools.angleStep));
        apply_held(editor, renderer, {0, 0, 0}, XMMatrixRotationY(yaw), 1, -1);
    }
}

static void click_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir, ImVec2 mouse,
                        bool haveSel) {
    ImGuiIO& io = ImGui::GetIO();
    if (editor.tools.gizmoHover >= 0 && haveSel) {
        gizmo_begin(editor.project, editor.tools, renderer, editor.tools.gizmoHover, rayOrigin, rayDir, mouse);
        return;
    }
    if (io.KeyCtrl) {
        editor.tools.marqueePending = true;
        editor.tools.marquee = false;
        editor.tools.marqueeStart = mouse;
        return;
    }
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, false, true);
    Sel clicked = hit.inst >= 0 ? Sel{editor.project.inst[hit.inst].list, editor.project.inst[hit.inst].index} : Sel{};
    if (clicked.valid() && is_selected(editor, clicked.list, clicked.index) && hold_selection(editor)) {
        begin_command(editor.project, io.KeyAlt ? "Turn" : io.KeyShift ? "Raise / lower" : "Move");
        editor.tools.dragging = true;
        editor.tools.dragMode = io.KeyAlt ? 2 : io.KeyShift ? 1 : 0;
        editor.tools.dragPlaneY = hit.point.y;
        editor.tools.dragHit0 = hit.point;
        editor.tools.dragMouseX0 = mouse.x;
        editor.tools.dragMouseY0 = mouse.y;
    } else
        select_clicked(editor, clicked, false);
}

static void marquee_select(Editor& editor, Renderer& renderer, ImVec2 mouse) {
    ImVec2 boxMin{std::min(mouse.x, editor.tools.marqueeStart.x), std::min(mouse.y, editor.tools.marqueeStart.y)};
    ImVec2 boxMax{std::max(mouse.x, editor.tools.marqueeStart.x), std::max(mouse.y, editor.tools.marqueeStart.y)};
    std::vector<Sel> selection = editor.selSet;
    XMVECTOR camPos = XMLoadFloat3(&renderer.cam.pos);
    int added = 0;
    for (auto& instance : editor.project.inst) {
        // Skip what a click could not select and markers too far away to be drawn.
        if (!inst_selectable(editor, instance))
            continue;
        XMFLOAT3 centre{(instance.wmin.x + instance.wmax.x) / 2, (instance.wmin.y + instance.wmax.y) / 2,
                        (instance.wmin.z + instance.wmax.z) / 2};
        if (instance.list != L_VISUAL && XMVectorGetX(XMVector3Length(XMLoadFloat3(&centre) - camPos)) > kMarkerDist)
            continue;
        ImVec2 screen;
        if (!to_screen(renderer, centre, screen) || screen.x < boxMin.x || screen.x > boxMax.x || screen.y < boxMin.y ||
            screen.y > boxMax.y)
            continue;
        if (!is_selected(editor, instance.list, instance.index)) {
            selection.push_back({instance.list, instance.index});
            added++;
        }
    }
    selection = with_groups(editor.project, editor.openGroup, selection);
    select_set(editor, selection);
    editor.log.status = "box: +" + std::to_string(added) + ", " + std::to_string(selection.size()) + " selected";
}

static void marquee_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir, ImVec2 mouse,
                          ImDrawList* drawList) {
    if (fabsf(mouse.x - editor.tools.marqueeStart.x) + fabsf(mouse.y - editor.tools.marqueeStart.y) > 5)
        editor.tools.marquee = true;
    if (editor.tools.marquee) {
        ImVec2 boxMin{std::min(mouse.x, editor.tools.marqueeStart.x), std::min(mouse.y, editor.tools.marqueeStart.y)};
        ImVec2 boxMax{std::max(mouse.x, editor.tools.marqueeStart.x), std::max(mouse.y, editor.tools.marqueeStart.y)};
        drawList->AddRectFilled(boxMin, boxMax, IM_COL32(90, 160, 255, 40));
        drawList->AddRect(boxMin, boxMax, IM_COL32(120, 180, 255, 220));
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (editor.tools.marquee)
            marquee_select(editor, renderer, mouse);
        else {
            Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, false, true);
            if (hit.inst >= 0)
                select_clicked(editor, {editor.project.inst[hit.inst].list, editor.project.inst[hit.inst].index}, true);
        }
        editor.tools.marqueePending = editor.tools.marquee = false;
    }
}

static void select_tool_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir,
                              ImDrawList* drawList) {
    if (editor.tools.gizmoDrag < 0 && !editor.tools.dragging &&
        decal_handles_input(editor, renderer, rayOrigin, rayDir, drawList))
        return;
    ImVec2 mouse = ImGui::GetIO().MousePos;
    bool overUi = ImGui::GetIO().WantCaptureMouse;
    bool haveSel =
        !editor.selSet.empty() && (editor.tools.gizmoDrag >= 0 || editor.tools.dragging || hold_selection(editor));
    if (haveSel && !editor.tools.dragging) {
        if (editor.tools.gizmoDrag < 0)
            editor.tools.gizmoHover = overUi ? -1 : gizmo_pick(editor.tools, renderer, mouse);
        gizmo_draw(editor.tools, renderer, drawList);
    } else
        editor.tools.gizmoHover = -1;

    if (editor.tools.gizmoDrag >= 0) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            editor.tools.gizmoDrag = -1;
            editor.tools.gizmoDrawOffset = {0, 0, 0};
            return;
        }
        gizmo_update(editor, renderer, rayOrigin, rayDir, mouse);
        return;
    }
    if (editor.tools.dragging) {
        drag_input(editor, renderer, rayOrigin, rayDir, mouse);
        return;
    }
    if (overUi) {
        editor.tools.marqueePending = editor.tools.marquee = false;
        return;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        click_input(editor, renderer, rayOrigin, rayDir, mouse, haveSel);
        return;
    }
    if (editor.tools.marqueePending)
        marquee_input(editor, renderer, rayOrigin, rayDir, mouse, drawList);
}

void tools_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir) {
    ImDrawList* drawList = ImGui::GetBackgroundDrawList();
    if (drop_input(editor, renderer, rayOrigin, rayDir))
        return;
    if (editor.tools.tool == T_PLACE)
        place_tool_input(editor, renderer, rayOrigin, rayDir);
    else if (editor.tools.tool == T_BRUSH)
        brush_tool_input(editor, renderer, rayOrigin, rayDir);
    else if (editor.tools.tool == T_MEASURE) {
        measure_input(editor, renderer, editor.tools.measure);
        measure_draw(renderer, editor.tools.measure, drawList);
    } else
        select_tool_input(editor, renderer, rayOrigin, rayDir, drawList);
}

static void ui_tools_ground(Editor& editor) {
    theme::toggle("stick to ground", &editor.tools.stickGround);
    ImGui::SameLine();
    theme::toggle("lock ground", &editor.lockGround);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("terrain and background meshes cannot be clicked or box-selected");
}

static void ui_tools_place(EditTools& tools) {
    ImGui::Text("model: %s",
                tools.placeModel.empty() ? "(double-click one in the asset browser)" : tools.placeModel.c_str());
    ImGui::Checkbox("random turn", &tools.placeRandomYaw);
    ImGui::SameLine();
    ImGui::Checkbox("align to slope", &tools.placeAlign);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(80));
    ImGui::DragFloat("scale", &tools.placeScale, 0.01f, 0.05f, 20, "%.2f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(80));
    ImGui::DragFloat("random scale +-", &tools.placeJitter, 0.01f, 0, 0.9f, "%.2f");
    ImGui::SameLine();
    ImGui::Checkbox("with collision", &tools.withCollision);
}

static void ui_tools_brush(EditTools& tools) {
    if (tools.brushModels.empty())
        ImGui::TextDisabled("no models: select one in the asset browser, then 'Add to brush'");
    for (size_t index = 0; index < tools.brushModels.size(); index++) {
        ImGui::PushID((int)index);
        if (ImGui::SmallButton("x")) {
            tools.brushModels.erase(tools.brushModels.begin() + index);
            ImGui::PopID();
            break;
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(tools.brushModels[index].c_str());
        ImGui::PopID();
    }
    ImGui::SetNextItemWidth(theme::px(90));
    ImGui::DragFloat("radius", &tools.brushRadius, 0.1f, 0.5f, 80, "%.1f m");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(70));
    ImGui::DragInt("per dab", &tools.brushCount, 0.1f, 1, 30);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(90));
    ImGui::DragFloat("spacing", &tools.brushSpacing, 0.05f, 0.2f, 30, "%.1f m");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(90));
    ImGui::DragFloat("max slope", &tools.brushMaxSlope, 0.5f, 0, 90, "%.0f deg");
    ImGui::SetNextItemWidth(theme::px(130));
    ImGui::DragFloatRange2("scale range", &tools.brushScaleMin, &tools.brushScaleMax, 0.01f, 0.05f, 10, "%.2f", "%.2f");
    ImGui::SameLine();
    ImGui::Checkbox("align to slope##b", &tools.brushAlign);
    ImGui::SameLine();
    ImGui::Checkbox("with collision##b", &tools.brushCollision);
}

void ui_tool_options(Editor& editor) {
    ui_tools_ground(editor);
    if (editor.tools.tool == T_PLACE)
        ui_tools_place(editor.tools);
    if (editor.tools.tool == T_BRUSH)
        ui_tools_brush(editor.tools);
}
// Null for the select tool: the status bar then shows the camera's and the selection's keys.
const char* tool_hint(const EditTools& tools) {
    switch (tools.tool) {
        case T_PLACE:
            return "click places, Ctrl+wheel turns, Esc stops";
        case T_BRUSH:
            return "LMB paints, Shift+LMB erases, Ctrl+wheel radius, Esc stops";
        case T_MEASURE:
            return "click points on the surface; the toolbar shows the result, Esc stops";
        default:
            return nullptr;
    }
}
