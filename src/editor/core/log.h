#pragma once
#include "core/common.h"

// Any thread may add to text, under the mutex.
struct Log {
    std::string status;
    std::string text;
    std::mutex mutex;
};

void logln(Log& log, const std::string& line);
std::string narrow(const std::wstring& wide);
