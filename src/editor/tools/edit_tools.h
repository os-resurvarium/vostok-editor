// Editing tools of the 3D view: selection, gizmo, copy / paste, placing, brush.
#pragma once
#include "core/common.h"
#include "project/selection.h"
#include "project/value_clipboard.h"
#include "render/models.h"
#include "tools/decal_handles.h"
#include "tools/measure.h"

struct Hit;
struct Model;

// Drag and drop payloads from the asset browser; the data is the NUL-ended name.
static const char* const kModelPayload = "VOSTOK_MODEL";
static const char* const kParticlePayload = "VOSTOK_PARTICLE";
static const char* const kPrefabPayload = "VOSTOK_PREFAB";
static const char* const kSoundPayload = "VOSTOK_SOUND";
static const char* const kMaterialPayload = "VOSTOK_MATERIAL";

enum Tool {
    T_SELECT,
    T_PLACE,
    T_BRUSH,
    T_MEASURE
};

struct ClipItem {
    int list;
    bc::Node node;
    std::vector<bc::Node> cols;
};

// One object of a group transform in progress; start*: its transform when the drag started.
struct Held {
    Sel heldSel;
    float startPos[3], startRot[3], startScale[3];
    std::vector<int> pairs;
    float lift;  // height of the position above the model's lowest point
};

struct EditTools {
    // gizmo: 0 move, 1 rotate, 2 scale.
    int tool = T_SELECT;
    int gizmo = 0;
    bool withCollision = true;
    bool snapGrid = true, snapAngle = true, snapScale = true, stickGround = false;
    float gridStep = 1.f, angleStep = 15.f, scaleStep = 0.1f;
    // A fixed seed: placing and the brush give the same results every run.
    std::mt19937 rng{20261112};
    // clipPivot: the point of the copied objects that lands where they are pasted.
    std::vector<ClipItem> clip;
    XMFLOAT3 clipPivot{};
    std::string clipFrom;
    std::vector<CopiedValue> copiedValues;
    std::vector<Held> held;
    XMFLOAT3 pivot{};
    // Handles: 0-2 the axes or rings, 3 the XZ plane square (move) or the centre (scale), -1 none.
    // gizmoAngle in degrees; gizmoAxisScreen has unit length; gizmoDrawOffset: the gizmo follows a move in progress.
    int gizmoHover = -1, gizmoDrag = -1;
    float gizmoAxisStart = 0;
    float gizmoAngle = 0;
    XMFLOAT3 gizmoPlaneHit{};
    XMFLOAT3 gizmoAxisWorld{};
    ImVec2 gizmoMouseStart{};
    ImVec2 gizmoAxisScreen{};
    XMFLOAT3 gizmoDrawOffset{0, 0, 0};
    std::string placeModel;
    float placeYaw = 0, placeScale = 1;
    bool placeRandomYaw = true, placeAlign = false;
    float placeJitter = 0;
    // placePrefab empty: place placeModel.
    std::string placePrefab;
    bool placeLinked = true;
    // ghostParts are relative to the prefab's pivot; ghostPartsFor: the prefab and library revision they were read for.
    bool ghostOk = false;
    std::string dropModel, dropPrefab;
    std::vector<ModelPlacement> ghostParts;
    std::string ghostPartsFor;
    XMFLOAT4X4 ghostWorld{};
    float ghostPosition[3] = {}, ghostRotation[3] = {}, ghostScale = 0;
    std::vector<std::string> brushModels;
    float brushRadius = 6, brushSpacing = 2.5f, brushScaleMin = 0.85f, brushScaleMax = 1.15f, brushMaxSlope = 35;
    int brushCount = 3;
    bool brushAlign = false, brushCollision = true, brushErase = false;
    bool stroke = false, brushHitOk = false;
    XMFLOAT3 brushHit{}, lastDab{};
    // Box selection: pending after a Ctrl+click, a box once the mouse moved more than 5 pixels.
    bool marqueePending = false, marquee = false;
    ImVec2 marqueeStart{};
    // dragMode: 0 on the ground plane, 1 height (Shift), 2 yaw (Alt).
    bool dragging = false;
    int dragMode = 0;
    float dragPlaneY = 0;
    XMFLOAT3 dragHit0{};
    float dragMouseX0 = 0, dragMouseY0 = 0;
    MeasureTool measure;
    DecalHandles decalHandles;
};

void copy_sel(Editor& editor);
void delete_objects(Editor& editor, Renderer& renderer, std::vector<Sel> objects);
void delete_sel(Editor& editor, Renderer& renderer);
void duplicate_sel(Editor& editor, Renderer& renderer);
Hit ground_below(Editor& editor, float posX, float posZ, float fromY);
void paste_at(Editor& editor, Renderer& renderer, XMFLOAT3 at);
float random_between(EditTools& tools, float low, float high);
void ray_from_mouse(const Renderer& renderer, float mouseX, float mouseY, XMVECTOR& rayOrigin, XMVECTOR& rayDir);
void select_only(Editor& editor, Sel selection);
void brush_begin(Editor& editor, Renderer& renderer, XMFLOAT3 at);
void apply_held(Editor& editor, Renderer& renderer, XMFLOAT3 move, FXMMATRIX rot, float scaleMul, int scaleAxis);
void dab(Editor& editor, Renderer& renderer, XMFLOAT3 centre);
bool hold_selection(Editor& editor);
void select_set(Editor& editor, const std::vector<Sel>& selection);
float snap_to_step(float value, float step);
bool transform_sel(Editor& editor, Renderer& renderer, XMFLOAT3 move, float yaw, float scaleMul);
void stand_on(const Model& modelData, XMFLOAT3 at, XMFLOAT3 normal, float yaw, float scale, bool align,
              float position[3], float rotation[3]);
void draw_ghost(const Project& project, Vfs& vfs, const EditTools& tools, Renderer& renderer);
bool place_spot(Editor& editor, const Model& placed, FXMVECTOR rayOrigin, FXMVECTOR rayDir, bool align);
int drop_model(Editor& editor, Renderer& renderer, const std::string& name, FXMVECTOR rayOrigin, FXMVECTOR rayDir,
               bool align);
int drop_prefab(Editor& editor, Renderer& renderer, const std::string& id, FXMVECTOR rayOrigin, FXMVECTOR rayDir,
                bool align);
void start_place_tool(EditTools& tools, const std::string& modelName);
void start_place_prefab(EditTools& tools, const std::string& id, bool linked);
void add_to_brush(EditTools& tools, const std::string& modelName);
void place_at_view_centre(Editor& editor, Renderer& renderer, const std::string& modelName);
XMFLOAT3 view_centre_point(Editor& editor, const Renderer& renderer);
void select_uses(Editor& editor, const std::string& modelName);
void gizmo_draw_at(EditTools& tools, Renderer& renderer, ImDrawList* drawList);
std::vector<Sel> sel_list(Editor& editor);
void tool_lines(Editor& editor, Renderer& renderer);
void tools_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir);
void ui_tool_options(Editor& editor);
const char* tool_hint(const EditTools& tools);
bool to_screen(Renderer& renderer, XMFLOAT3 world, ImVec2& out);
float closest_on_axis(FXMVECTOR point, FXMVECTOR axisDir, FXMVECTOR rayOrigin, GXMVECTOR rayDir, bool& ok);
