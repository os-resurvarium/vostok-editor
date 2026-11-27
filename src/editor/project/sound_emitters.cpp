#include "project/sound_emitters.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/sounds.h"
#include "project/edits.h"
#include "project/editor_data.h"
#include "project/project.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"

// Field order as the shipped maps have it.
static bc::Node new_emitter() {
    bc::Node object;
    object.type = bc::TABLE;
    object.kids = {new_text_field("game_object_type", "object_sound"),
                   new_text_field("full_name", ""),
                   new_vector_field("pivot", 0, 0, 0),
                   new_bool_field("is_important", false),
                   new_vector_field("rotation", 0, 0, 0),
                   new_vector_field("scale", 1, 1, 1),
                   new_text_field("tool_name", "sound"),
                   new_bool_field("is_enabled", true),
                   new_text_field("name", ""),
                   new_text_field("sound_name", ""),
                   new_text_field("lib_name", "base:sound"),
                   new_bool_field("is_scripted", false),
                   new_vector_field("position", 0, 0, 0),
                   new_int_field("sound_type", 0),
                   new_int_field("fade_in_time", 0),
                   new_int_field("resource_id", 256),
                   new_text_field("guid_path", kNewGuidPath)};
    return object;
}
// A new emitter copies the map's first one, so it keeps the map's field set.
static const bc::Node* emitter_template(Project& project) {
    if (const bc::Node* clients = list_node(project, L_CLIENT))
        for (const bc::Node& object : clients->kids)
            if (gets(&object, "game_object_type") == "object_sound")
                return &object;
    return nullptr;
}

// resource_id: 256 single, 257 composite, 258 collection.
void set_emitter_sound(Project& project, bc::Node& emitter, const std::string& sound, int resourceId) {
    begin_command(project, "Set sound " + sound);
    if (bc::Node* nameNode = emitter.child("sound_name"))
        nameNode->set_text(sound);
    if (bc::Node* idNode = emitter.child("resource_id"))
        idNode->val = (uint32_t)resourceId;
    project.dirty = true;
}

int place_emitter(Editor& editor, Renderer& renderer, const std::string& sound, const float position[3],
                  const std::string& commandName) {
    bc::Node* clients = list_node(editor.project, L_CLIENT);
    if (!clients)
        return -1;
    const bc::Node* found = emitter_template(editor.project);
    bc::Node object = found ? *found : new_emitter();
    begin_command(editor.project, commandName);
    fresh_guid(object);
    strip_editor_fields(object);
    std::string shortName = sound.substr(sound.rfind('/') + 1);
    const float zero[3] = {0, 0, 0}, one[3] = {1, 1, 1};
    if (bc::Node* field = object.child("sound_name"))
        field->set_text(sound);
    if (bc::Node* field = object.child("resource_id"))
        field->val = (uint32_t)std::max(snd_id(editor.vfs, sound), 256);
    if (bc::Node* field = object.child("name"))
        field->set_text(shortName);
    if (bc::Node* field = object.child("full_name"))
        field->set_text("sounds/" + shortName);
    setv(&object, "position", position);
    setv(&object, "rotation", zero);
    setv(&object, "scale", one);
    clients->kids.push_back(std::move(object));
    int index = (int)clients->kids.size() - 1;
    rebuild(editor, renderer);
    select_only(editor, {L_CLIENT, index});
    editor.project.dirty = true;
    editor.log.status = "placed an emitter of " + sound;
    return index;
}

SoundDrop drop_sound(Editor& editor, Renderer& renderer, const std::string& sound, FXMVECTOR rayOrigin,
                     FXMVECTOR rayDir) {
    Hit marker = pick(editor, rayOrigin, rayDir);
    const Inst* hitInst = marker.inst >= 0 ? &editor.project.inst[marker.inst] : nullptr;
    if (hitInst && hitInst->list == L_CLIENT && hitInst->type == "object_sound") {
        bc::Node* emitter = obj(editor.project, L_CLIENT, hitInst->index);
        set_emitter_sound(editor.project, *emitter, sound, std::max(snd_id(editor.vfs, sound), 256));
        select_only(editor, {L_CLIENT, hitInst->index});
        editor.log.status = "emitter's sound set: " + sound;
        return SOUND_DROP_REPLACED;
    }
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, true);
    if (hit.inst < 0) {
        editor.log.status = "no surface there";
        return SOUND_DROP_NONE;
    }
    float position[3] = {hit.point.x, hit.point.y + kEmitterLift, hit.point.z};
    return place_emitter(editor, renderer, sound, position, "Drag in " + sound) >= 0 ? SOUND_DROP_PLACED
                                                                                     : SOUND_DROP_NONE;
}
