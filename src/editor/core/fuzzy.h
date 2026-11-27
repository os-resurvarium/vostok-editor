// A query matches when each of its words is a subsequence of the text (letters in order, any case). No ImGui.
#pragma once
#include <string_view>

constexpr int kNoMatch = -1;

int fuzzy_word_score(std::string_view word, std::string_view text);
int fuzzy_score(std::string_view query, std::string_view text);
void fuzzy_marks(std::string_view query, std::string_view text, bool* marks);
