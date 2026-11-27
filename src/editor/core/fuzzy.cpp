#include "core/fuzzy.h"
#include <algorithm>
#include <cctype>

// kLastPartPoints: a letter in a path's last part (the asset's own name, not its folder).
static const int kLetterPoints = 1;
static const int kWordStartPoints = 6;
static const int kInARowPoints = 7;
static const int kTextStartPoints = 6;
static const int kLastPartPoints = 3;
static const int kMostGapCost = 3;
static const int kLengthPerPoint = 8;

// ASCII only: tolower's call cost a lot in a search over 50 000 names.
static bool same_letter(char first, char second) {
    auto lower = [](char letter) {
        return letter >= 'A' && letter <= 'Z' ? (char)(letter + 32) : letter;
    };
    return lower(first) == lower(second);
}
static bool word_start(std::string_view text, size_t at) {
    if (at == 0)
        return true;
    char before = text[at - 1];
    if (before == ' ' || before == '/' || before == '_' || before == '-' || before == '.' || before == ':' ||
        before == '(' || before == '+')
        return true;
    return islower((unsigned char)before) && isupper((unsigned char)text[at]);
}
static bool is_subsequence(std::string_view word, std::string_view text) {
    size_t at = 0;
    for (char letter : word) {
        while (at < text.size() && !same_letter(text[at], letter))
            at++;
        if (at == text.size())
            return false;
        at++;
    }
    return true;
}
// Right after the last match when it is the letter, else the next word start whose rest of the word still fits
// after it (in the path's last part first), else the next place (npos: none).
static size_t next_place(std::string_view word, size_t letter, std::string_view text, size_t at, bool inRow,
                         size_t lastPart) {
    if (inRow && at < text.size() && same_letter(text[at], word[letter]))
        return at;
    size_t first = std::string_view::npos;
    size_t start = std::string_view::npos;
    for (size_t place = at; place < text.size(); place++) {
        if (!same_letter(text[place], word[letter]))
            continue;
        if (first == std::string_view::npos)
            first = place;
        if (!word_start(text, place) || !is_subsequence(word.substr(letter + 1), text.substr(place + 1)))
            continue;
        if (place >= lastPart)
            return place;
        if (start == std::string_view::npos)
            start = place;
    }
    return start != std::string_view::npos ? start : first;
}

// marks: null, or one flag per letter of the text, set where the word took a letter.
static int word_walk(std::string_view word, std::string_view text, bool* marks) {
    if (!is_subsequence(word, text))
        return kNoMatch;
    int score = 0;
    size_t at = 0;
    size_t lastPart = text.rfind('/');
    lastPart = lastPart == std::string_view::npos ? 0 : lastPart + 1;
    for (size_t letter = 0; letter < word.size(); letter++) {
        bool inRow = letter > 0;
        size_t place = next_place(word, letter, text, at, inRow, lastPart);
        if (marks)
            marks[place] = true;
        score += kLetterPoints;
        if (lastPart > 0 && place >= lastPart)
            score += kLastPartPoints;
        if (place == 0)
            score += kTextStartPoints;
        if (word_start(text, place))
            score += kWordStartPoints;
        if (inRow && place == at)
            score += kInARowPoints;
        else if (letter > 0)
            score -= (int)std::min<size_t>(place - at, kMostGapCost);
        at = place + 1;
    }
    return score;
}
int fuzzy_word_score(std::string_view word, std::string_view text) {
    return word_walk(word, text, nullptr);
}
// Sets marks (one per letter of the text) where the query's words take letters; the others stay as they are.
void fuzzy_marks(std::string_view query, std::string_view text, bool* marks) {
    size_t start = 0;
    while (start < query.size()) {
        size_t end = query.find(' ', start);
        if (end == std::string_view::npos)
            end = query.size();
        if (end > start)
            word_walk(query.substr(start, end - start), text, marks);
        start = end + 1;
    }
}
int fuzzy_score(std::string_view query, std::string_view text) {
    int total = 0;
    bool anyWord = false;
    size_t start = 0;
    while (start < query.size()) {
        size_t end = query.find(' ', start);
        if (end == std::string_view::npos)
            end = query.size();
        if (end > start) {
            int score = fuzzy_word_score(query.substr(start, end - start), text);
            if (score == kNoMatch)
                return kNoMatch;
            total += score;
            anyWord = true;
        }
        start = end + 1;
    }
    return anyWord ? total - (int)(text.size() / kLengthPerPoint) : 0;
}
