#include "core/log.h"
#include "render/scene.h"

void logln(Log& log, const std::string& line) {
    std::lock_guard<std::mutex> lock(log.mutex);
    log.text += line + "\n";
}
// From the interface thread only: it also sets the status line, which has no lock.
void report_error(Log& log, const std::string& message) {
    {
        std::lock_guard<std::mutex> lock(log.mutex);
        log.text += "error: " + message + "\n";
        log.errors.push_back(message);
    }
    log.status = message;
}

std::string narrow(const std::wstring& wide) {
    return fs::path(wide).u8string();
}
