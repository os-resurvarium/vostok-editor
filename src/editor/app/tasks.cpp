#include "app/tasks.h"

static constexpr size_t kKeepFinished = 8;

// Call under the mutex.
static Task* find_locked(Tasks& tasks, int id) {
    for (Task& task : tasks.list)
        if (task.id == id)
            return &task;
    return nullptr;
}
// Call under the mutex.
static void trim_locked(Tasks& tasks) {
    size_t finished = 0;
    for (const Task& task : tasks.list)
        finished += task.state != TaskState::Running;
    for (auto at = tasks.list.begin(); at != tasks.list.end() && finished > kKeepFinished;)
        if (at->state != TaskState::Running) {
            at = tasks.list.erase(at);
            finished--;
        } else
            ++at;
}

double task_clock() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// 0 to 1, or -1 when indeterminate.
float task_fraction(const Task& task) {
    if (task.state == TaskState::Done)
        return 1;
    if (task.total <= 0)
        return -1;
    double inStep = task.bytesTotal > 0 ? (double)task.bytesDone / task.bytesTotal : 0;
    double fraction = (std::max<int64_t>(task.done - 1, 0) + std::clamp(inStep, 0.0, 1.0)) / task.total;
    return (float)std::clamp(fraction, 0.0, 1.0);
}

int task_begin(Tasks& tasks, const std::string& kind, const std::string& name, const std::string& stage,
               bool cancellable, bool quiet) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    Task task;
    task.id = tasks.nextId++;
    task.kind = kind;
    task.name = name;
    task.stage = stage;
    task.cancellable = cancellable;
    task.quiet = quiet;
    task.started = task_clock();
    tasks.list.push_back(std::move(task));
    trim_locked(tasks);
    return tasks.list.back().id;
}
void task_stage(Tasks& tasks, int id, const std::string& stage, int index, int count) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    Task* task = find_locked(tasks, id);
    if (!task || task->state != TaskState::Running)
        return;
    if (task->stageIndex > 0 && task->stage != stage)
        task->stagesDone.push_back(task->stage);
    task->stage = stage;
    task->stageIndex = index;
    task->stageCount = count;
}
void task_step(Tasks& tasks, int id, const std::string& step, int64_t done, int64_t total) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    Task* task = find_locked(tasks, id);
    if (!task || task->state != TaskState::Running)
        return;
    task->step = step;
    task->done = done;
    task->total = total;
    task->bytesDone = task->bytesTotal = 0;
}
void task_bytes(Tasks& tasks, int id, int64_t done, int64_t total) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    Task* task = find_locked(tasks, id);
    if (!task || task->state != TaskState::Running)
        return;
    task->bytesDone = done;
    task->bytesTotal = total;
}
// An empty reason, file or fix keeps the one a [failed] line left; a quiet task leaves the list unless it failed.
void task_end(Tasks& tasks, int id, TaskState state, const std::string& reason, const std::string& file,
              const std::string& fix) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    Task* task = find_locked(tasks, id);
    if (!task || task->state != TaskState::Running)
        return;
    if (state == TaskState::Done && task->stageIndex > 0)
        task->stagesDone.push_back(task->stage);
    task->state = state;
    task->ended = task_clock();
    task->reason = reason.empty() ? task->reason : reason;
    task->file = file.empty() ? task->file : file;
    task->fix = fix.empty() ? task->fix : fix;
    if (task->quiet && state != TaskState::Failed)
        tasks.list.erase(tasks.list.begin() + (task - tasks.list.data()));
    trim_locked(tasks);
}
// The job sees the request and ends the task itself.
void task_request_cancel(Tasks& tasks, int id) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    Task* task = find_locked(tasks, id);
    if (task && task->state == TaskState::Running && task->cancellable)
        task->cancelRequested = true;
}
bool task_cancel_requested(const Tasks& tasks, int id) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    for (const Task& task : tasks.list)
        if (task.id == id)
            return task.cancelRequested;
    return false;
}
std::vector<Task> task_snapshot(const Tasks& tasks) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    return tasks.list;
}
std::optional<Task> task_find(const Tasks& tasks, int id) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    for (const Task& task : tasks.list)
        if (task.id == id)
            return task;
    return std::nullopt;
}
std::optional<Task> task_latest(const Tasks& tasks, const std::string& kind) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    for (auto at = tasks.list.rbegin(); at != tasks.list.rend(); ++at)
        if (at->kind == kind)
            return *at;
    return std::nullopt;
}
bool task_running(const Tasks& tasks, const std::string& kind) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    for (const Task& task : tasks.list)
        if (task.kind == kind && task.state == TaskState::Running)
            return true;
    return false;
}
void task_dismiss(Tasks& tasks, int id) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    Task* task = find_locked(tasks, id);
    if (task && task->state != TaskState::Running)
        tasks.list.erase(tasks.list.begin() + (task - tasks.list.data()));
}

static bool read_pair(const std::string& line, const char* tag, int64_t& first, int64_t& second, std::string& rest) {
    std::string format = std::string("[") + tag + "%lld/%lld]%n";
    long long firstValue = 0, secondValue = 0;
    int used = 0;
    if (sscanf(line.c_str(), format.c_str(), &firstValue, &secondValue, &used) != 2 || used <= 0)
        return false;
    first = firstValue;
    second = secondValue;
    rest = line.substr(used);
    if (!rest.empty() && rest[0] == ' ')
        rest.erase(0, 1);
    return true;
}
// "stage | file | message | fix"; the fix may hold the separator.
static void read_failure(const std::string& text, ProgressLine& parsed) {
    std::string* fields[] = {&parsed.stage, &parsed.file, &parsed.text, &parsed.fix};
    size_t start = 0;
    for (int index = 0; index < 4; index++) {
        size_t end = index < 3 ? text.find(" | ", start) : std::string::npos;
        *fields[index] = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (end == std::string::npos)
            break;
        start = end + 3;
    }
}
ProgressLine parse_progress_line(const std::string& line) {
    ProgressLine parsed;
    if (line.empty() || line[0] != '[')
        parsed.text = line;
    else if (read_pair(line, "", parsed.done, parsed.total, parsed.text) && parsed.total > 0)
        parsed.kind = LineKind::Step;
    else if (read_pair(line, "stage ", parsed.done, parsed.total, parsed.text))
        parsed.kind = LineKind::Stage;
    else if (read_pair(line, "bytes ", parsed.done, parsed.total, parsed.text) && parsed.total > 0)
        parsed.kind = LineKind::Bytes;
    else if (line.rfind("[failed] ", 0) == 0) {
        parsed.kind = LineKind::Failed;
        read_failure(line.substr(9), parsed);
    } else if (line == "[cancelled]")
        parsed.kind = LineKind::Cancelled;
    if (parsed.kind == LineKind::Text) {
        parsed = ProgressLine();
        parsed.text = line;
    }
    return parsed;
}
// True when the line belongs in the log (bytes lines are too many).
bool apply_progress_line(Tasks& tasks, int id, const ProgressLine& line) {
    switch (line.kind) {
        case LineKind::Step:
            task_step(tasks, id, line.text, line.done, line.total);
            return true;
        case LineKind::Stage:
            task_stage(tasks, id, line.text, (int)line.done, (int)line.total);
            return true;
        case LineKind::Bytes:
            task_bytes(tasks, id, line.done, line.total);
            return false;
        case LineKind::Failed: {
            std::lock_guard<std::mutex> lock(tasks.mutex);
            if (Task* task = find_locked(tasks, id)) {
                task->reason = line.text;
                task->file = line.file;
                task->fix = line.fix;
            }
            return true;
        }
        default:
            return true;
    }
}

void track_task(Tasks& tasks, TaskTracker& tracker, bool active, const char* kind, const char* name,
                const std::string& stage, int64_t done, int64_t total, bool quiet) {
    if (!active) {
        if (tracker.id)
            task_end(tasks, tracker.id, TaskState::Done);
        tracker = TaskTracker();
        return;
    }
    if (!tracker.id)
        tracker.id = task_begin(tasks, kind, name, stage, false, quiet);
    task_stage(tasks, tracker.id, stage);
    task_step(tasks, tracker.id, "", total > 0 ? done + 1 : 0, total);
}
// The bar fills as the queue empties, from the most it held since it was last empty.
void track_queue(Tasks& tasks, TaskTracker& tracker, int waiting, const char* kind, const char* name,
                 const char* label) {
    tracker.peak = std::max<int64_t>(tracker.peak, waiting);
    int64_t peak = tracker.peak;
    char stage[160];
    snprintf(stage, sizeof stage, "%s: %d waiting", label, waiting);
    track_task(tasks, tracker, waiting > 0, kind, name, stage, peak - waiting, peak, true);
    if (waiting == 0)
        tracker.peak = 0;
}
