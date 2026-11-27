#include "project/bookmarks.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "tools/viewport.h"

static const char* const kBookmarksField = "editor_bookmarks";

static bc::Node& child_of(bc::Node& owner, const std::string& name, uint8_t type) {
    if (bc::Node* existing = owner.child(name))
        return *existing;
    bc::Node added;
    added.name = name;
    added.hash = bc::name_hash(name);
    added.type = type;
    owner.kids.push_back(added);
    return owner.kids.back();
}

void write_bookmark(bc::Node& root, int slot, const Camera& camera) {
    bc::Node& slots = child_of(root, kBookmarksField, bc::TABLE);
    bc::Node& entry = child_of(slots, std::to_string(slot), bc::TABLE);
    bc::Node& position = child_of(entry, "position", bc::F3);
    position.type = bc::F3;
    position.data.resize(12);
    position.count = 12;
    memcpy(position.floats(), &camera.pos, 12);
    child_of(entry, "yaw", bc::FLOAT).set_float(camera.yaw);
    child_of(entry, "pitch", bc::FLOAT).set_float(camera.pitch);
}
bool read_bookmark(const bc::Node& root, int slot, Camera& camera) {
    const bc::Node* slots = root.child(kBookmarksField);
    const bc::Node* entry = slots ? slots->child(std::to_string(slot)) : nullptr;
    float position[3];
    if (!getv(entry, "position", position))
        return false;
    camera.pos = {position[0], position[1], position[2]};
    camera.yaw = getf(entry, "yaw", camera.yaw);
    camera.pitch = getf(entry, "pitch", camera.pitch);
    return true;
}
void store_bookmark(Editor& editor, const Camera& camera, int slot) {
    if (!editor.project.loaded || slot < 1 || slot > kBookmarkSlots)
        return;
    begin_command(editor.project, "Store bookmark " + std::to_string(slot));
    write_bookmark(editor.project.root, slot, camera);
    editor.log.status = "bookmark " + std::to_string(slot) + " stored (Save keeps it with the map)";
}
bool recall_bookmark(Editor& editor, Camera& camera, int slot) {
    bool found = editor.project.loaded && read_bookmark(editor.project.root, slot, camera);
    editor.log.status =
        found ? "bookmark " + std::to_string(slot)
              : "bookmark " + std::to_string(slot) + " is empty (Ctrl+" + std::to_string(slot) + " stores the view)";
    return found;
}
