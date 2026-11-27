// The browser's per-user lists, kept in a file of the game folder's data folder, never in a map.
#pragma once
#include "browser/asset_index.h"

// A filter chip under the search box.
struct SavedSearch {
    std::string name, query;
};

// Assets are named by asset_key ("model:props/garbage/prop_tin_can"); recent: newest first; collections: name ->
// assets; tags: asset -> its tags. dirty: changed since loaded or saved; revision: counts the changes, so views of
// the lists know when to update.
struct BrowserUser {
    std::set<std::string> favorites;
    std::vector<std::string> recent;
    std::map<std::string, std::set<std::string>> collections;
    std::map<std::string, std::set<std::string>> tags;
    std::vector<SavedSearch> searches;
    bool dirty = false;
    unsigned revision = 0;
};

static const size_t kMaxRecent = 30;

std::string asset_key(AssetKind kind, const std::string& name);
void user_changed(BrowserUser& user);
void note_recent(BrowserUser& user, const std::string& key);
void toggle_favorite(BrowserUser& user, const std::string& key);
bool load_user(BrowserUser& user, const fs::path& file);
std::string user_text(const BrowserUser& user);
