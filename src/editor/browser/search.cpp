#include "browser/search.h"
#include "browser/user_data.h"

static const char* const kTextKeys[] = {"t", "k", "in", "tag", "col", "ver", "stage"};
static const char* const kFlagKeys[] = {"fav", "used", "coll"};
static const char* const kNumberKeys[] = {"tri", "size", "tex", "kb", "len"};

template <size_t count> static bool is_one_of(const std::string& word, const char* const (&keys)[count]) {
    return std::find(std::begin(keys), std::end(keys), word) != std::end(keys);
}

// * = any characters, ? = one; the pattern must match the whole text.
bool pattern_matches(const char* pattern, const char* text) {
    const char* starAt = nullptr;  // the last * seen, and where in the text it is matched up to
    const char* starText = nullptr;
    while (*text) {
        if (*pattern == '*') {
            starAt = pattern++;
            starText = text;
        } else if (*pattern == '?' || *pattern == *text) {
            pattern++;
            text++;
        } else if (starAt) {
            pattern = starAt + 1;
            text = ++starText;
        } else
            return false;
    }
    while (*pattern == '*')
        pattern++;
    return !*pattern;
}

// "2", "2.5", "2.5s", "500ms" or "1:30" (minutes and seconds); false for anything else.
bool parse_seconds(const std::string& text, double& seconds) {
    size_t colon = text.find(':');
    if (colon != std::string::npos) {
        double minutes = 0, rest = 0;
        if (colon == 0 || !parse_seconds(text.substr(0, colon), minutes) ||
            !parse_seconds(text.substr(colon + 1), rest))
            return false;
        seconds = minutes * 60 + rest;
        return true;
    }
    char* end = nullptr;
    double number = strtod(text.c_str(), &end);
    if (text.empty() || end == text.c_str())
        return false;
    std::string unit = end;
    if (unit != "" && unit != "s" && unit != "ms")
        return false;
    seconds = unit == "ms" ? number / 1000 : number;
    return true;
}

// Up to a space outside quotes; quotes are taken out. quotedAll: the whole term was one quoted phrase.
static std::string next_token(const std::string& text, size_t& at, bool& quotedAll) {
    std::string token;
    bool quoted = false;
    quotedAll = text[at] == '"';
    for (; at < text.size() && (quoted || !isspace((unsigned char)text[at])); at++)
        if (text[at] == '"')
            quoted = !quoted;
        else
            token += text[at];
    return token;
}
// From "key<op>value"; false with an error when it is not a filter.
static bool parse_filter(const std::string& key, const std::string& op, const std::string& value, SearchTerm& term,
                         std::string& error) {
    term.key = key;
    term.text = value;
    bool equal = op == ":" || op == "=";
    if (is_one_of(key, kTextKeys) && equal && !value.empty()) {
        term.op = SearchTerm::IS;
        return true;
    }
    if (is_one_of(key, kFlagKeys) && equal) {
        bool yes = value == "yes" || value == "true" || value == "1";
        bool no = value == "no" || value == "false" || value == "0";
        term.op = SearchTerm::IS;
        term.number = yes ? 1 : 0;
        if (yes || no)
            return true;
        error = key + ": takes yes or no";
        return false;
    }
    if (is_one_of(key, kNumberKeys)) {
        char* end = nullptr;
        term.number = strtod(value.c_str(), &end);
        bool parsed = key == "len" ? parse_seconds(value, term.number) : !value.empty() && end && !*end;
        term.op = equal        ? SearchTerm::EQUAL
                  : op == "<"  ? SearchTerm::LESS
                  : op == "<=" ? SearchTerm::LESS_EQUAL
                  : op == ">"  ? SearchTerm::GREATER
                               : SearchTerm::GREATER_EQUAL;
        if (parsed)
            return true;
        error = key + op + value + (key == "len" ? ": not a length (2, 2.5s, 500ms, 1:30)" : ": not a number");
        return false;
    }
    error = is_one_of(key, kTextKeys) ? key + ": needs a value after the colon" : "unknown filter " + key + op;
    return false;
}
// A filter when it begins with letters and a comparison, else a word or a pattern.
static bool parse_term(const std::string& token, bool phrase, SearchTerm& term, std::string& error) {
    size_t keyEnd = 0;
    while (!phrase && keyEnd < token.size() && isalpha((unsigned char)token[keyEnd]))
        keyEnd++;
    size_t opEnd = keyEnd;
    while (keyEnd > 0 && opEnd < token.size() && opEnd < keyEnd + 2 && strchr(":<>=", token[opEnd]))
        opEnd++;
    if (opEnd > keyEnd)
        return parse_filter(token.substr(0, keyEnd), token.substr(keyEnd, opEnd - keyEnd), token.substr(opEnd), term,
                            error);
    term.text = token;
    term.op = !phrase && token.find_first_of("*?") != std::string::npos ? SearchTerm::PATTERN : SearchTerm::CONTAINS;
    if (term.op == SearchTerm::PATTERN)
        term.text = "*" + token + "*";  // a part of the name
    return !token.empty();
}

// Terms it does not understand are left out and named in `error`.
SearchQuery parse_search(const std::string& text) {
    SearchQuery query;
    std::string lower = lower_text(text);
    size_t at = 0;
    while (at < lower.size()) {
        if (isspace((unsigned char)lower[at])) {
            at++;
            continue;
        }
        SearchTerm term;
        term.negate = lower[at] == '!';
        at += term.negate;
        bool phrase = false;
        std::string token = at < lower.size() ? next_token(lower, at, phrase) : "";
        std::string error;
        if (!parse_term(token, phrase, term, error)) {
            if (!error.empty())
                query.error += (query.error.empty() ? "" : "; ") + error;
            continue;
        }
        // Values of one text key are alternatives (one group); every other term is a group of its own.
        auto group = std::find_if(query.groups.begin(), query.groups.end(), [&](const std::vector<SearchTerm>& terms) {
            return term.op == SearchTerm::IS && !term.negate && terms[0].op == SearchTerm::IS && !terms[0].negate &&
                   terms[0].key == term.key && is_one_of(term.key, kTextKeys);
        });
        if (group != query.groups.end())
            group->push_back(term);
        else
            query.groups.push_back({term});
    }
    return query;
}

// Any case.
static bool in_named_list(const std::map<std::string, std::set<std::string>>& lists, const std::string& name,
                          const std::string& key) {
    for (auto& [listName, members] : lists)
        if (lower_text(listName) == name && members.count(key))
            return true;
    return false;
}
// Text keys (t:, k:, in:, tag:, col:, ver:, stage:) and yes / no keys (fav:, used:, coll:).
static bool has_value(const SearchTerm& term, const Asset& asset, const AssetFacts& facts) {
    const std::string& value = term.text;
    if (term.key == "stage")
        return asset.metaKnown && lower_text(asset.stage).compare(0, value.size(), value) == 0;
    if (term.key == "t") {
        std::string word = asset_kind_word(asset.kind);
        return word.compare(0, value.size(), value) == 0 || value.compare(0, word.size(), word) == 0;
    }
    if (term.key == "k")
        return asset.lowerShelf.find(value) != std::string::npos;
    if (term.key == "in") {
        bool prefix = asset.lowerName.compare(0, value.size(), value) == 0;
        return prefix &&
               (value.back() == '/' || asset.lowerName.size() == value.size() || asset.lowerName[value.size()] == '/');
    }
    if (term.key == "ver") {
        const Vfs* game = value == "047" || value == "0.47"   ? facts.vfs047
                          : value == "069" || value == "0.69" ? facts.vfs069
                                                              : nullptr;
        return game && game->files.count(asset.file) > 0;
    }
    bool flag = term.number != 0;
    if (term.key == "used")
        return (facts.uses > 0) == flag;
    if (term.key == "coll")
        return (asset.metaKnown && asset.collision) == flag;
    if (!facts.user)
        return term.key == "fav" && !flag;
    std::string key = asset_key(asset.kind, asset.name);
    if (term.key == "fav")
        return (facts.user->favorites.count(key) > 0) == flag;
    if (term.key == "col")
        return in_named_list(facts.user->collections, value, key);
    // tag: the asset's own tags (a prefab's) and the user's, compared in lower case
    for (const std::string& tag : asset.tags)
        if (lower_text(tag) == value)
            return true;
    auto tags = facts.user->tags.find(key);
    if (tags != facts.user->tags.end())
        for (const std::string& tag : tags->second)
            if (lower_text(tag) == value)
                return true;
    return false;
}
// False when not known (metadata not read, another kind of asset).
static bool number_of(const std::string& key, const Asset& asset, double& number) {
    if (key == "kb") {
        number = asset.bytes / 1024.0;
        return true;
    }
    if (!asset.metaKnown)
        return false;
    if (key == "tex") {
        number = std::max(asset.width, asset.height);
        return asset.kind == A_TEXTURE && number > 0;
    }
    if (key == "len") {
        number = asset.seconds;
        return asset.kind == A_SOUND && asset.channels > 0;
    }
    number = key == "tri" ? asset.triangles : std::max({asset.extent[0], asset.extent[1], asset.extent[2]});
    return asset.kind == A_MODEL && number >= 0;
}
// A numeric term with an unknown number never matches, negated or not.
static bool term_matches(const SearchTerm& term, const Asset& asset, const AssetFacts& facts) {
    bool result = false;
    double number = 0;
    switch (term.op) {
        case SearchTerm::CONTAINS:
            result = asset.lowerName.find(term.text) != std::string::npos;
            break;
        case SearchTerm::PATTERN:
            result = pattern_matches(term.text.c_str(), asset.lowerName.c_str());
            break;
        case SearchTerm::IS:
            result = has_value(term, asset, facts);
            break;
        default:
            if (!number_of(term.key, asset, number))
                return false;
            result = term.op == SearchTerm::LESS            ? number < term.number
                     : term.op == SearchTerm::LESS_EQUAL    ? number <= term.number
                     : term.op == SearchTerm::GREATER       ? number > term.number
                     : term.op == SearchTerm::GREATER_EQUAL ? number >= term.number
                                                            : number == term.number;
    }
    return result != term.negate;
}

// Every group must have a term that matches.
bool search_matches(const SearchQuery& query, const Asset& asset, const AssetFacts& facts) {
    for (const std::vector<SearchTerm>& group : query.groups)
        if (std::none_of(group.begin(), group.end(),
                         [&](const SearchTerm& term) { return term_matches(term, asset, facts); }))
            return false;
    return true;
}
