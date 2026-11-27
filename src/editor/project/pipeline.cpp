#include "project/pipeline.h"
#include "app/tasks.h"
#include "core/log.h"
#include "core/settings.h"

// group is null when Windows refused a job object.
struct ToolProcess {
    HANDLE process = nullptr, group = nullptr, output = nullptr, input = nullptr;
};

bool ws_is047(const Workspace& workspace) {
    std::error_code ec;
    fs::path binaries = fs::u8path(workspace.game) / "binaries";
    return fs::exists(binaries / "x86" / "survarium.exe", ec) && !fs::exists(binaries / "x64", ec);
}

static std::string in_quotes(const std::string& value) {
    return "\"" + value + "\"";
}
static std::string tool_command_line(Settings& settings, const Workspace& workspace, const std::string& args,
                                     std::string& problem) {
    std::string python = fs::exists(fs::u8path(settings.python)) ? in_quotes(settings.python)
                                                                 : settings.python;  // a path, or a command: "py -3"
    std::string run = python + " -u -I -B ";
    std::string data = ws_data(settings, workspace).u8string();
    std::string overlay = (ws_data(settings, workspace) / "overlay").u8string();
    fs::path tools = settings.root / "tools";
    bool bake = args.rfind("bake ", 0) == 0, play = args.rfind("playtest ", 0) == 0;
    if (play)
        return run + in_quotes((tools / "playtest.py").u8string()) + " --install " + in_quotes(workspace.install) +
               " --checksums " + in_quotes((ws_data(settings, workspace) / "checksums_047.json").u8string()) +
               " --stdin-control --map " + args.substr(9);
    if (bake && (ws_is047(workspace) || !tools_full(settings)))
        return run + in_quotes((tools / "bake.py").u8string()) + " --game " + in_quotes(workspace.game) +
               " --overlay " + in_quotes(overlay) + " --cache " + in_quotes(data) + " --install " +
               in_quotes(workspace.install) + " --stdin-control";
    if (!tools_full(settings)) {
        problem = "this function needs the full tool set, which is not in the tools folder";
        return "";
    }
    return run + in_quotes((tools / "cli.py").u8string()) + " --game " + in_quotes(workspace.game) + " --game047 " +
           in_quotes(workspace.reference) + " --overlay " + in_quotes(overlay) + " --cache " + in_quotes(data) +
           " --checksums " + in_quotes(workspace.checksums) +
           (workspace.install.empty() ? "" : " --install " + in_quotes(workspace.install)) + " " + args;
}

// The job object ends every process in it when its last handle closes: a tool never outlives the editor.
// Null when Windows refuses one; then the watchdog can end only the tool itself (its process handle).
static HANDLE create_kill_on_close_job() {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job && !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        CloseHandle(job);
        job = nullptr;
    }
    return job;
}

// Starts the tool inside the job (Windows 10+), so it is never outside it, not even for an instant.
static bool create_in_job(std::wstring& commandLine, const fs::path& folder, STARTUPINFOEXW& startup, HANDLE job,
                          PROCESS_INFORMATION& process) {
    SIZE_T listBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &listBytes);
    std::vector<char> listStorage(listBytes);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(listStorage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &listBytes))
        return false;
    bool started = false;
    if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof job, nullptr, nullptr)) {
        startup.lpAttributeList = attributes;
        started = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, folder.c_str(),
                                 &startup.StartupInfo, &process);
        startup.lpAttributeList = nullptr;
    }
    DeleteProcThreadAttributeList(attributes);
    return started;
}

static bool start_tool(std::wstring commandLine, const fs::path& folder, ToolProcess& tool) {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE outputWrite = nullptr, inputRead = nullptr;
    CreatePipe(&tool.output, &outputWrite, &security, 0);
    CreatePipe(&inputRead, &tool.input, &security, 0);
    SetHandleInformation(tool.output, HANDLE_FLAG_INHERIT, 0);  // our ends stay ours
    SetHandleInformation(tool.input, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = inputRead;
    startup.StartupInfo.hStdOutput = outputWrite;
    startup.StartupInfo.hStdError = outputWrite;
    PROCESS_INFORMATION process{};
    tool.group = create_kill_on_close_job();
    bool started = tool.group && create_in_job(commandLine, folder, startup, tool.group, process);
    // Windows refuses the job list when the editor itself runs in a job that does not allow it (a launcher, a
    // debugger): then the tool is started plainly and put into the job at once.
    if (!started) {
        started = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                 folder.c_str(), &startup.StartupInfo, &process);
        if (started && tool.group && !AssignProcessToJobObject(tool.group, process.hProcess)) {
            CloseHandle(tool.group);
            tool.group = nullptr;
        }
    }
    CloseHandle(outputWrite);
    CloseHandle(inputRead);
    if (!started) {
        if (tool.group)
            CloseHandle(tool.group);
        tool.group = nullptr;
        return false;
    }
    CloseHandle(process.hThread);
    tool.process = process.hProcess;
    return true;
}

// The last plain line is kept: the failure reason when the tool printed no [failed] line.
static void tool_line(Log& log, Tasks& tasks, int task, const std::string& line, std::string& lastText) {
    ProgressLine parsed = parse_progress_line(line);
    if (parsed.kind == LineKind::Text && !line.empty())
        lastText = line;
    if (apply_progress_line(tasks, task, parsed))
        logln(log, line);
}
static void read_tool_output(Log& log, Tasks& tasks, int task, HANDLE output, std::string& lastText) {
    char buffer[4096];
    DWORD bytesRead = 0;
    std::string pending;
    while (ReadFile(output, buffer, sizeof buffer, &bytesRead, nullptr) && bytesRead) {
        pending.append(buffer, bytesRead);
        size_t newline;
        while ((newline = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, newline);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            tool_line(log, tasks, task, line, lastText);
            pending.erase(0, newline + 1);
        }
    }
    if (!pending.empty())
        tool_line(log, tasks, task, pending, lastText);
}
static void end_tool_task(Tasks& tasks, int task, int code, const std::string& lastText) {
    if (code == 0)
        task_end(tasks, task, TaskState::Done);
    else if (code == kExitCancelled || task_cancel_requested(tasks, task))
        task_end(tasks, task, TaskState::Cancelled);
    else {
        std::optional<Task> found = task_find(tasks, task);
        bool hasReason = found && !found->reason.empty();
        std::string fallback = lastText.empty() ? "the tool stopped with exit code " + std::to_string(code) : lastText;
        task_end(tasks, task, TaskState::Failed, hasReason ? "" : fallback, "",
                 found && !found->fix.empty() ? "" : "Read the log (View > Log) for the tool's output");
    }
}

void run_cli(Settings& settings, Log& log, Jobs& jobs, Tasks& tasks, const std::string& args, const char* kind,
             const std::string& name, std::function<void(int)> then) {
    if (jobs.running) {
        log.status = "a job is still running";
        return;
    }
    if (settings.wsOpen < 0) {
        log.status = "no game folder open";
        return;
    }
    std::string problem;
    std::string commandLine = tool_command_line(settings, settings.workspaces[settings.wsOpen], args, problem);
    if (commandLine.empty()) {
        log.status = problem;
        return;
    }
    bool stoppable = strcmp(kind, "bake") == 0 || strcmp(kind, "play") == 0;
    int task = task_begin(tasks, kind, name, "starting Python", stoppable);
    jobs.running = true;
    jobs.done = false;
    jobs.then = then;
    jobs.task = task;
    jobs.stopSent = {};
    logln(log, "> " + args);
    logln(log, "  (" + commandLine + ")");
    ToolProcess tool;
    if (!start_tool(fs::u8path(commandLine).wstring(), settings.root, tool)) {
        logln(log, "cannot start python (is it on PATH?)");
        task_end(tasks, task, TaskState::Failed, "cannot start Python: " + settings.python, "",
                 "Install Python 3.10 or newer, or set its command in the settings file (python=)");
        jobs.code = -1;
        jobs.done = true;
        jobs.running = false;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(jobs.mutex);
        jobs.group = tool.group;
        jobs.input = tool.input;
        jobs.process = tool.process;
    }
    std::thread([tool, task, &log, &jobs, &tasks]() {
        std::string lastText;
        read_tool_output(log, tasks, task, tool.output, lastText);
        WaitForSingleObject(tool.process, INFINITE);
        DWORD exitCode = 0;
        GetExitCodeProcess(tool.process, &exitCode);
        end_tool_task(tasks, task, (int)exitCode, lastText);
        {
            std::lock_guard<std::mutex> lock(jobs.mutex);
            for (HANDLE* handle : {&jobs.group, &jobs.input, &jobs.process})
                if (*handle) {
                    CloseHandle(*handle);
                    *handle = nullptr;
                }
        }
        CloseHandle(tool.output);
        jobs.code = (int)exitCode;
        jobs.done = true;
        jobs.running = false;
    }).detach();
}

void stop_job(Jobs& jobs, Tasks& tasks, const char* word) {
    if (!jobs.running)
        return;
    task_request_cancel(tasks, jobs.task);
    std::lock_guard<std::mutex> lock(jobs.mutex);
    if (jobs.input) {
        std::string line = std::string(word) + "\n";
        DWORD written = 0;
        WriteFile(jobs.input, line.data(), (DWORD)line.size(), &written, nullptr);
    }
    jobs.stopSent = std::chrono::steady_clock::now();
}
// Ends the job object, else the tool's own process; never anything by name.
void job_watchdog(Jobs& jobs) {
    std::lock_guard<std::mutex> lock(jobs.mutex);
    if (!jobs.running || jobs.stopSent == std::chrono::steady_clock::time_point{})
        return;
    if (std::chrono::steady_clock::now() - jobs.stopSent < std::chrono::duration<double>(kStopGraceSeconds))
        return;
    if (jobs.group)
        TerminateJobObject(jobs.group, kExitCancelled);
    else if (jobs.process)
        TerminateProcess(jobs.process, kExitCancelled);
    jobs.stopSent = {};
}
