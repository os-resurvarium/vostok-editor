#include "app/background_tasks.h"
#include "app/editor.h"
#include "render/renderer.h"

static std::string index_stage(const AssetIndex& index, bool browserShown, int64_t& done, int64_t& total) {
    done = total = 0;
    if (!browserShown)
        return "paused while the asset browser is closed";
    if (index.stage < IX_METADATA)
        return "listing the game files";
    if (index.stage == IX_METADATA && index.metaKind < A_KIND_COUNT) {
        done = index.metaNext;
        total = (int64_t)index.assets[index.metaKind].size();
        return std::string("reading sizes: ") + asset_kind_word((AssetKind)index.metaKind);
    }
    return "saving the index";
}
// The autosave thread fills report when it has finished.
static bool autosave_writing(Autosaver& autosaver) {
    std::lock_guard<std::mutex> lock(autosaver.mutex);
    return autosaver.writer.joinable() && autosaver.report.empty();
}

void follow_background_tasks(Editor& editor, const Renderer& renderer, bool browserShown) {
    BackgroundTasks& background = editor.background;
    const AssetIndex& index = editor.assets;
    int64_t done = 0, total = 0;
    bool indexing = index.stage != IX_START && index.stage != IX_DONE;
    std::string stage = indexing ? index_stage(index, browserShown, done, total) : "";
    track_task(editor.tasks, background.index, indexing, "index", "Asset index", stage, done, total, false);
    const MapUseIndex& mapUses = editor.mapUses;
    bool mapping = mapUses.started_for(editor.vfs.generation) && !mapUses.ready();
    track_task(editor.tasks, background.mapUses, mapping, "map uses", "Cross-map index", "reading the game's maps",
               mapUses.maps_read(), mapUses.map_count(), false);
    track_queue(editor.tasks, background.thumbnails, renderer.thumbs.waiting, "thumbnails", "Thumbnails",
                "making thumbnails");
    track_queue(editor.tasks, background.waveforms, editor.waves.waiting, "waveforms", "Waveforms", "making waveforms");
    track_task(editor.tasks, background.autosave, autosave_writing(editor.autosaver), "autosave", "Autosave",
               "writing the autosave", 0, 0, true);
}
