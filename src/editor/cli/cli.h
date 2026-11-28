// The headless modes (one source file each in cli/) and their command line.
#pragma once
#include "core/common.h"
#include "project/selection.h"

// Options that only set an editor setting go straight to their global, not here.
struct CliArgs {
    std::string mode, project;
    fs::path out;
    std::vector<float> camArgs;
    Sel shotSel;
    float heightCell = 0;
    fs::path contactList;
    int contactCols = 8, contactTile = 192;
    fs::path impFile;
    std::vector<std::string> shotDo;
    bool shotUi = false, shotAnom = false, shotFrame = false, shotGame = false;
    UINT shotWidth = 1280, shotHeight = 720;
    int shotGizmo = -1;  // 0 move, 1 rotate, 2 scale, -1 unchanged
    // --mouse / --click steps, applied in order before the picture (open menus, hovers).
    struct MouseStep {
        float x = 0, y = 0;
        bool click = false;
    };
    std::vector<MouseStep> shotMouse;
    float uiScale = 1;  // 0: auto for the picture's height
    std::string shotPreview;
    float shotTime = 0;
    bool vfsOk = false;  // the game archives are open
    std::string err;     // why vfsOk is false
};

struct FrameTimes {
    std::vector<double> milliseconds;
    std::string line(const char* what) const {
        std::vector<double> sorted = milliseconds;
        std::sort(sorted.begin(), sorted.end());
        double total = 0;
        for (double value : sorted)
            total += value;
        char text[200];
        snprintf(text, sizeof text, "%s: %d frames, worst %.2f ms, 95%% under %.2f ms, mean %.2f ms\n", what,
                 (int)sorted.size(), sorted.empty() ? 0 : sorted.back(),
                 sorted.empty() ? 0 : sorted[sorted.size() * 95 / 100], sorted.empty() ? 0 : total / sorted.size());
        return text;
    }
};

static constexpr UINT kBenchTargetWidth = 1600;
static constexpr UINT kBenchTargetHeight = 900;

struct BenchTarget {
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Query* done = nullptr;
};

struct ThumbCache;

BenchTarget make_bench_target(Renderer& renderer);
double bench_frame(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target);
FrameTimes scroll_through(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target);
std::string thumb_lines(const ThumbCache& thumbs);
void start_offscreen_ui(Editor& editor, const Renderer& renderer, UiState& ui, float scale = 1);
// viewport: also run the 3D view's per-frame input pass, which draws the gizmo.
void draw_ui_frames(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height, int frames = 3,
                    bool viewport = false);
void draw_ui_input_frame(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height, ImVec2 position,
                         bool buttonDown, bool viewport = false, ImGuiKey key = ImGuiKey_None);
std::vector<uint8_t> project_bytes(Editor& editor);
bool ground_point(Editor& editor, XMFLOAT3& out);
void ground_stroke(Editor& editor, Renderer& renderer, XMFLOAT3 at, int tool);
void parse_command_line(Editor& editor, Renderer& renderer, UiState& ui, int argc, LPWSTR* argv, CliArgs& args);
void write_ui_picture(Renderer& renderer, const fs::path& out, UINT width, UINT height);
std::vector<uint8_t> read_ui_picture(Renderer& renderer, UINT width, UINT height);
int cli_bake_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_window_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_media_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_media_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_particle_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_particle_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_particle_shots(Editor& editor, Renderer& renderer, const CliArgs& args);
int cli_decal_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_decal_shots(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_decal_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_view_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_outliner_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_prefab_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_prefab_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_outliner_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_browser_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_browser_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_command_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_workflow_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_workflow_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_autosave_test(Editor& editor, const CliArgs& args);
int cli_autosave_crash(Editor& editor, Renderer& renderer, const CliArgs& args);
int cli_autosave_recover(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_contact(Vfs& vfs, Renderer& renderer, const CliArgs& args);
int cli_import(Editor& editor, Renderer& renderer, const UiState& ui, const CliArgs& args);
int cli_inject(const Settings& settings, const CliArgs& args);
int cli_live_test(Editor& editor, Renderer& renderer, const CliArgs& args);
int cli_selftest(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_shot(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
int cli_shot_prompt(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args);
