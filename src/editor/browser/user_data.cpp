// The file: one tab-separated line per entry ("favorite <key>", "recent <key>", "collection <name> <key>",
// "tag <key> <tag>", "search <name> <text>"), so it stays readable and merges well.
#include "browser/user_data.h"

// A file with another first line is not read.
static const char* kUserHeader = "# Vostok Editor browser lists 1";

std::string asset_key(AssetKind kind, const std::string& name) {
    return std::string(asset_kind_word(kind)) + ":" + name;
}
// The lists are saved, and views of them update.
void user_changed(BrowserUser& user) {
    user.dirty = true;
    user.revision++;
}
// Once; the oldest drop out past kMaxRecent.
void note_recent(BrowserUser& user, const std::string& key) {
    if (!user.recent.empty() && user.recent.front() == key)
        return;
    user.recent.erase(std::remove(user.recent.begin(), user.recent.end(), key), user.recent.end());
    user.recent.insert(user.recent.begin(), key);
    if (user.recent.size() > kMaxRecent)
        user.recent.resize(kMaxRecent);
    user_changed(user);
}
void toggle_favorite(BrowserUser& user, const std::string& key) {
    if (!user.favorites.erase(key))
        user.favorites.insert(key);
    user_changed(user);
}

// Tabs and line breaks separate the file's fields and lines.
static std::string field(const std::string& text) {
    std::string clean = text;
    for (char& letter : clean)
        if (letter == '\t' || letter == '\n' || letter == '\r')
            letter = ' ';
    return clean;
}
// False (lists empty) when the file is missing or of another format.
bool load_user(BrowserUser& user, const fs::path& file) {
    unsigned revision = user.revision;
    user = BrowserUser{};
    user.revision = revision + 1;
    std::ifstream in(file);
    std::string line;
    if (!std::getline(in, line) || line != kUserHeader)
        return false;
    while (std::getline(in, line)) {
        size_t first = line.find('\t');
        size_t second = first == std::string::npos ? first : line.find('\t', first + 1);
        std::string kind = line.substr(0, first);
        std::string one = first == std::string::npos ? "" : line.substr(first + 1, second - first - 1);
        std::string two = second == std::string::npos ? "" : line.substr(second + 1);
        if (kind == "favorite")
            user.favorites.insert(one);
        else if (kind == "recent" && user.recent.size() < kMaxRecent)
            user.recent.push_back(one);
        else if (kind == "collection")
            user.collections[one].insert(two);
        else if (kind == "tag")
            user.tags[one].insert(two);
        else if (kind == "search")
            user.searches.push_back({one, two});
    }
    // A collection made empty keeps its line with no asset ("collection <name> "): it stays, without the empty key.
    for (auto& [name, keys] : user.collections)
        keys.erase("");
    return true;
}
// The browser saves it with its background writer.
std::string user_text(const BrowserUser& user) {
    std::ostringstream out;
    out << kUserHeader << "\n";
    for (const std::string& key : user.favorites)
        out << "favorite\t" << field(key) << "\n";
    for (const std::string& key : user.recent)
        out << "recent\t" << field(key) << "\n";
    for (auto& [name, keys] : user.collections) {
        if (keys.empty())
            out << "collection\t" << field(name) << "\t\n";
        for (const std::string& key : keys)
            out << "collection\t" << field(name) << "\t" << field(key) << "\n";
    }
    for (auto& [key, tags] : user.tags)
        for (const std::string& tag : tags)
            out << "tag\t" << field(key) << "\t" << field(tag) << "\n";
    for (const SavedSearch& search : user.searches)
        out << "search\t" << field(search.name) << "\t" << field(search.query) << "\n";
    return out.str();
}
