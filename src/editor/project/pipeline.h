#pragma once
#include "core/common.h"

struct Tasks;
struct Workspace;

// One Python tool at a time, on a thread. It and every process it starts share one Windows job object, so Cancel
// and Stop reach only them. `then` runs on the main thread with the exit code.
struct Jobs {
    std::atomic<bool> running{false}, done{false};
    std::atomic<int> code{0};
    std::function<void(int)> then;
    std::atomic<int> task{0};  // the task of the running (or the last) tool
    // Under `mutex`; null when no tool runs.
    std::mutex mutex;
    HANDLE group = nullptr, input = nullptr, process = nullptr;
    std::chrono::steady_clock::time_point stopSent{};
};

// Must match EXIT_CANCELLED in tools/mapbuild/model.py; the job object ends a tool with it too.
constexpr int kExitCancelled = 3;
constexpr double kStopGraceSeconds = 10;

// False when the tool did not start (the status line, or a failed task, says why).
bool run_cli(Settings& settings, Log& log, Jobs& jobs, Tasks& tasks, const std::string& args, const char* kind,
             const std::string& name, std::function<void(int)> then);
void stop_job(Jobs& jobs, Tasks& tasks, const char* word);
void job_watchdog(Jobs& jobs);
bool ws_is047(const Workspace& workspace);
