// The browser's search syntax: a pure parser and matcher, used by the search box, the filter chips and the sources
// tree.
//   word            the name contains the word (any case); words are ANDed
//   !word           the name does not contain it (! works before any term)
//   "two words"     a phrase, taken literally (spaces, ! and : included)
//   wall*01, ba?el  * any characters, ? one: the pattern matches a part of the name
//   key:value       t: kind (model, particle, texture, material, sound, prefab), k: shelf (group or kind), in:
//                   folder (name begins with it), tag: a tag of yours or a prefab's own, col: in a collection of
//                   yours, ver: 047 or 069 (its file is in that game version's archives), stage: a material's stage
//                   (opaque, decal, water, transparent; stage:decal = the decal materials); fav:, used:, coll: yes or
//                   no. Several values of one key are ORed (t:model t:texture), different keys ANDed.
//   key<n ...       tri (triangles), size (largest side, m), tex (largest side, px), kb (file size), len (a sound's
//                   length: 2, 2.5s, 500ms, 1:30) with <, <=, >, >=, = or : (a number with another unit letter is not
//                   a number); ANDed, so tri>100 tri<500 is a range.
// An asset whose metadata is not read yet matches no numeric term.
#pragma once
#include "browser/asset_index.h"

struct BrowserUser;

struct SearchTerm {
    enum Op {
        CONTAINS,
        PATTERN,
        IS,
        LESS,
        LESS_EQUAL,
        GREATER,
        GREATER_EQUAL,
        EQUAL
    };
    Op op = CONTAINS;
    std::string key, text;  // text in lower case
    double number = 0;
    bool negate = false;
};

// A group matches when any of its terms does, the search when every group does; error: the terms left out.
struct SearchQuery {
    std::vector<std::vector<SearchTerm>> groups;
    std::string error;
};

// vfs047, vfs069: the 0.47 reference game's and the open game's archives (null: ver: never matches).
struct AssetFacts {
    int uses = 0;
    const BrowserUser* user = nullptr;
    const Vfs* vfs047 = nullptr;
    const Vfs* vfs069 = nullptr;
};

SearchQuery parse_search(const std::string& text);
bool search_matches(const SearchQuery& query, const Asset& asset, const AssetFacts& facts);
bool pattern_matches(const char* pattern, const char* text);
bool parse_seconds(const std::string& text, double& seconds);
