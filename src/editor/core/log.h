#pragma once
#include "core/common.h"

// Any thread may add to text and errors, under the mutex. errors: failures not yet shown as a toast.
struct Log {
    std::string status;
    std::string text;
    std::vector<std::string> errors;
    std::mutex mutex;
};

void logln(Log& log, const std::string& line);
// The one path for a failure the user must see: an error toast (ui/toasts.cpp), the log and the status line.
void report_error(Log& log, const std::string& message);
std::string narrow(const std::wstring& wide);
