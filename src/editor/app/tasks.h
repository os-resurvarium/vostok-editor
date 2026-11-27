// Long jobs as tasks, one model for all; no ImGui here: the UI draws a snapshot each frame (ui/task_widgets.cpp).
#pragma once
#include "core/common.h"
#include <optional>

enum class TaskState {
    Running,
    Done,
    Failed,
    Cancelled
};

struct Task {
    int id = 0;
    std::string kind;   // "bake", "play", "tool", "index", ...: task_latest finds by it
    std::string name;
    std::string stage;
    int stageIndex = 0, stageCount = 0;     // 1-based number of the stage; 0: no numbered stages
    std::vector<std::string> stagesDone;
    std::string step;
    int64_t done = 0, total = 0;            // steps: the one in progress (1-based) of total; total 0: indeterminate
    int64_t bytesDone = 0, bytesTotal = 0;  // bytes of the step in progress (0 of 0: none reported)
    bool cancellable = false, cancelRequested = false;
    bool quiet = false;  // shown only where it started and while it runs (thumbnails, autosave): no history entry
    TaskState state = TaskState::Running;
    std::string reason, file, fix;
    double started = 0, ended = 0;  // seconds on task_clock()
};

// Any thread may change tasks, under `mutex`; the UI reads copies.
struct Tasks {
    mutable std::mutex mutex;
    std::vector<Task> list;
    int nextId = 1;
};

// A tool's output line in the progress protocol (documented in tools/mapbuild/model.py).
enum class LineKind {
    Text,
    Step,
    Stage,
    Bytes,
    Failed,
    Cancelled
};
struct ProgressLine {
    LineKind kind = LineKind::Text;
    int64_t done = 0, total = 0;   // Step: step number and count; Stage: stage number and count; Bytes: bytes
    std::string text;              // Step: the step; Stage: the stage's name; Bytes: the label; Failed: what went wrong
    std::string stage, file, fix;  // Failed only
};

// A job the frame loop steps (not a thread); peak: the most it had waiting.
struct TaskTracker {
    int id = 0;
    int64_t peak = 0;
};

double task_clock();
float task_fraction(const Task& task);
int task_begin(Tasks& tasks, const std::string& kind, const std::string& name, const std::string& stage,
               bool cancellable, bool quiet = false);
void task_stage(Tasks& tasks, int id, const std::string& stage, int index = 0, int count = 0);
void task_step(Tasks& tasks, int id, const std::string& step, int64_t done, int64_t total);
void task_bytes(Tasks& tasks, int id, int64_t done, int64_t total);
void task_end(Tasks& tasks, int id, TaskState state, const std::string& reason = "", const std::string& file = "",
              const std::string& fix = "");
void task_request_cancel(Tasks& tasks, int id);
bool task_cancel_requested(const Tasks& tasks, int id);
std::vector<Task> task_snapshot(const Tasks& tasks);
std::optional<Task> task_find(const Tasks& tasks, int id);
std::optional<Task> task_latest(const Tasks& tasks, const std::string& kind);
bool task_running(const Tasks& tasks, const std::string& kind);
void task_dismiss(Tasks& tasks, int id);
ProgressLine parse_progress_line(const std::string& line);
bool apply_progress_line(Tasks& tasks, int id, const ProgressLine& line);
void track_task(Tasks& tasks, TaskTracker& tracker, bool active, const char* kind, const char* name,
                const std::string& stage, int64_t done, int64_t total, bool quiet);
void track_queue(Tasks& tasks, TaskTracker& tracker, int waiting, const char* kind, const char* name,
                 const char* label);
