#include "core/log.h"
#include "render/scene.h"

void logln(Log& log, const std::string& line) {
    std::lock_guard<std::mutex> lock(log.mutex);
    log.text += line + "\n";
}

std::string narrow(const std::wstring& wide) {
    return fs::path(wide).u8string();
}
