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
// The command that runs the Python tools, in this order: the Python setting when set (nothing else then), the
// package's own Python (python\python.exe next to the exe), the py launcher (py -3), python on PATH. Never a program
// under WindowsApps: there Windows keeps the Microsoft Store's stub, which only opens the Store. Empty: none found.
std::string python_command(const Settings& settings);
// python_command's order with the test for a program injected (the tests); bundled: the package's python.exe.
std::string pick_python(const std::string& setting, const fs::path& bundled,
                        const std::function<bool(const std::string&)>& found);
// True when the command's program exists: the command itself when it names a file, else its first word (or quoted
// part) looked up as Windows looks up a program; a program under WindowsApps does not count.
bool python_found(const std::string& command);
bool windows_apps_path(const fs::path& path);
