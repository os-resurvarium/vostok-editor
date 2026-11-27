#include "app/tasks.h"
#include "test.h"

TEST(task_runs_then_ends_done_with_its_stages_checked_off) {
    Tasks tasks;
    int id = task_begin(tasks, "bake", "Bake test/map", "starting Python", true);
    std::optional<Task> task = task_find(tasks, id);
    CHECK(task && task->state == TaskState::Running);
    CHECK_EQ(task->stage, std::string("starting Python"));
    CHECK_EQ(task_fraction(*task), -1.f);  // no steps yet: indeterminate
    task_stage(tasks, id, "collect", 2, 8);
    task_step(tasks, id, "packing a", 1, 4);
    task_stage(tasks, id, "write", 7, 8);
    task_step(tasks, id, "generating resources.01.db", 3, 4);
    task_bytes(tasks, id, 50, 100);
    task = task_find(tasks, id);
    CHECK_NEAR(task_fraction(*task), (2 + 0.5) / 4, 1e-6);
    CHECK_EQ(task->stagesDone.size(), 1u);
    task_end(tasks, id, TaskState::Done);
    task = task_find(tasks, id);
    CHECK(task->state == TaskState::Done);
    CHECK_EQ(task_fraction(*task), 1.f);
    CHECK_EQ(task->stagesDone.size(), 2u);
    CHECK(task->ended >= task->started);
    // An ended task takes no more reports.
    task_step(tasks, id, "late", 4, 4);
    CHECK_EQ(task_find(tasks, id)->step, std::string("generating resources.01.db"));
}

TEST(task_failure_keeps_the_reason_file_and_fix_of_the_failed_line) {
    Tasks tasks;
    int id = task_begin(tasks, "bake", "Bake", "starting", true);
    apply_progress_line(tasks, id,
                        parse_progress_line("[failed] validate | projects/a/client_project | damaged | Save"));
    task_end(tasks, id, TaskState::Failed, "", "", "");
    Task task = *task_find(tasks, id);
    CHECK(task.state == TaskState::Failed);
    CHECK_EQ(task.reason, std::string("damaged"));
    CHECK_EQ(task.file, std::string("projects/a/client_project"));
    CHECK_EQ(task.fix, std::string("Save"));
    // A reason given at the end replaces it.
    int other = task_begin(tasks, "tool", "Tool", "starting", false);
    task_end(tasks, other, TaskState::Failed, "cannot start python");
    CHECK_EQ(task_find(tasks, other)->reason, std::string("cannot start python"));
}

TEST(task_cancel_only_for_cancellable_running_tasks) {
    Tasks tasks;
    int fixed = task_begin(tasks, "index", "Index", "listing", false);
    int bake = task_begin(tasks, "bake", "Bake", "starting", true);
    task_request_cancel(tasks, fixed);
    task_request_cancel(tasks, bake);
    CHECK(!task_cancel_requested(tasks, fixed));
    CHECK(task_cancel_requested(tasks, bake));
    task_end(tasks, bake, TaskState::Cancelled);
    CHECK(task_find(tasks, bake)->state == TaskState::Cancelled);
    CHECK(!task_running(tasks, "bake"));
    CHECK(task_running(tasks, "index"));
}

TEST(task_list_keeps_failures_of_quiet_tasks_and_the_last_results) {
    Tasks tasks;
    int quiet = task_begin(tasks, "thumbnails", "Thumbnails", "making", false, true);
    task_end(tasks, quiet, TaskState::Done);
    CHECK(!task_find(tasks, quiet));  // a quiet task that succeeded leaves no result
    int failedQuiet = task_begin(tasks, "autosave", "Autosave", "writing", false, true);
    task_end(tasks, failedQuiet, TaskState::Failed, "disk full");
    CHECK(task_find(tasks, failedQuiet));
    for (int index = 0; index < 20; index++)
        task_end(tasks, task_begin(tasks, "tool", "Tool", "x", false), TaskState::Done);
    int running = task_begin(tasks, "bake", "Bake", "x", true);
    std::vector<Task> list = task_snapshot(tasks);
    CHECK_EQ(list.size(), 9u);  // the 8 newest results and the running task
    CHECK_EQ(list.back().id, running);
    CHECK_EQ(task_latest(tasks, "tool")->id, running - 1);
    task_dismiss(tasks, running - 1);
    task_dismiss(tasks, running);  // a running task stays
    CHECK(!task_find(tasks, running - 1));
    CHECK(task_find(tasks, running));
}

TEST(task_reports_from_many_threads_while_the_ui_reads) {
    Tasks tasks;
    int id = task_begin(tasks, "bake", "Bake", "x", true);
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        while (!stop) {
            std::vector<Task> copy = task_snapshot(tasks);
            if (!copy.empty())
                task_fraction(copy[0]);
        }
    });
    std::vector<std::thread> writers;
    for (int thread = 0; thread < 4; thread++)
        writers.emplace_back([&tasks, id, thread] {
            for (int step = 1; step <= 2000; step++) {
                task_step(tasks, id, "step " + std::to_string(thread), step, 2000);
                task_bytes(tasks, id, step, 2000);
                int quiet = task_begin(tasks, "thumbnails", "T", "x", false, true);
                task_end(tasks, quiet, TaskState::Done);
            }
        });
    for (std::thread& writer : writers)
        writer.join();
    stop = true;
    reader.join();
    Task task = *task_find(tasks, id);
    CHECK_EQ(task.done, 2000);
    CHECK_EQ(task_snapshot(tasks).size(), 1u);
}

TEST(progress_lines_of_both_protocol_versions) {
    ProgressLine step = parse_progress_line("[187/320] packing textures/a.dds");  // version 1
    CHECK(step.kind == LineKind::Step);
    CHECK_EQ(step.done, 187);
    CHECK_EQ(step.total, 320);
    CHECK_EQ(step.text, std::string("packing textures/a.dds"));
    ProgressLine stage = parse_progress_line("[stage 4/9] validate");
    CHECK(stage.kind == LineKind::Stage);
    CHECK_EQ(stage.done, 4);
    CHECK_EQ(stage.text, std::string("validate"));
    ProgressLine bytes = parse_progress_line("[bytes 8388608/1468006400] resources.42.db");
    CHECK(bytes.kind == LineKind::Bytes);
    CHECK_EQ(bytes.total, 1468006400LL);
    CHECK_EQ(bytes.text, std::string("resources.42.db"));
    ProgressLine failed = parse_progress_line("[failed] write | resources.42.db | does not read back | Free space");
    CHECK(failed.kind == LineKind::Failed);
    CHECK_EQ(failed.stage, std::string("write"));
    CHECK_EQ(failed.file, std::string("resources.42.db"));
    CHECK_EQ(failed.text, std::string("does not read back"));
    CHECK_EQ(failed.fix, std::string("Free space"));
    ProgressLine noFile = parse_progress_line("[failed] check |  | not a game folder | ");
    CHECK_EQ(noFile.file, std::string(""));
    CHECK_EQ(noFile.text, std::string("not a game folder"));
    CHECK(parse_progress_line("[cancelled]").kind == LineKind::Cancelled);
    for (const char* text : {"", "OK", "[1/0] no total yet", "[stage]", "[x/y] text", "warning: [3/4] inside"}) {
        ProgressLine plain = parse_progress_line(text);
        CHECK(plain.kind == LineKind::Text);
        CHECK_EQ(plain.text, std::string(text));
    }
}

TEST(progress_lines_drive_a_task_and_bytes_stay_out_of_the_log) {
    Tasks tasks;
    int id = task_begin(tasks, "bake", "Bake", "starting", true);
    CHECK(apply_progress_line(tasks, id, parse_progress_line("[stage 7/8] write")));
    CHECK(apply_progress_line(tasks, id, parse_progress_line("[5/6] generating resources.01.db")));
    CHECK(!apply_progress_line(tasks, id, parse_progress_line("[bytes 30/60] resources.01.db")));
    CHECK(apply_progress_line(tasks, id, parse_progress_line("a plain line")));
    Task task = *task_find(tasks, id);
    CHECK_EQ(task.stage, std::string("write"));
    CHECK_EQ(task.stageIndex, 7);
    CHECK_EQ(task.step, std::string("generating resources.01.db"));
    CHECK_NEAR(task_fraction(task), (4 + 0.5) / 6, 1e-6);
}

TEST(trackers_follow_stepped_jobs_and_queues) {
    Tasks tasks;
    TaskTracker index;
    track_task(tasks, index, true, "index", "Asset index", "listing the game files", 0, 0, false);
    int id = index.id;
    CHECK(id != 0);
    track_task(tasks, index, true, "index", "Asset index", "reading sizes: models", 30, 120, false);
    CHECK_NEAR(task_fraction(*task_find(tasks, id)), 0.25, 1e-6);
    track_task(tasks, index, false, "index", "Asset index", "", 0, 0, false);
    CHECK(task_find(tasks, id)->state == TaskState::Done);
    CHECK_EQ(index.id, 0);
    TaskTracker queue;
    track_queue(tasks, queue, 10, "thumbnails", "Thumbnails", "making thumbnails");
    track_queue(tasks, queue, 4, "thumbnails", "Thumbnails", "making thumbnails");
    Task thumbnails = *task_find(tasks, queue.id);
    CHECK(thumbnails.quiet);
    CHECK_NEAR(task_fraction(thumbnails), 0.6, 1e-6);
    CHECK_EQ(thumbnails.stage, std::string("making thumbnails: 4 waiting"));
    int queueId = queue.id;
    track_queue(tasks, queue, 0, "thumbnails", "Thumbnails", "making thumbnails");
    CHECK(!task_find(tasks, queueId));  // quiet and done: gone
}
