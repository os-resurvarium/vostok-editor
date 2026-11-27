#pragma once
#include "core/common.h"
#include "app/tasks.h"

struct BackgroundTasks {
    TaskTracker index, mapUses, thumbnails, waveforms, autosave;
};

void follow_background_tasks(Editor& editor, const Renderer& renderer, bool browserShown);
