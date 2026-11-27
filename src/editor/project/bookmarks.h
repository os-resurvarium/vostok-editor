// Bookmarks live in the project's editor_bookmarks table (editor-only, the bake strips it); storing one is a command.
#pragma once
#include "core/common.h"

struct Camera;

constexpr int kBookmarkSlots = 9;

void write_bookmark(bc::Node& root, int slot, const Camera& camera);
bool read_bookmark(const bc::Node& root, int slot, Camera& camera);
void store_bookmark(Editor& editor, const Camera& camera, int slot);
bool recall_bookmark(Editor& editor, Camera& camera, int slot);
