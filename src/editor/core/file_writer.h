// Writes files on a thread so the frame never waits for the disk (a virus scanner can hold a new file up to 40 ms).
#pragma once
#include "core/common.h"
#include <condition_variable>
#include <deque>

class FileWriter {
public:
    FileWriter() = default;
    FileWriter(const FileWriter&) = delete;
    FileWriter& operator=(const FileWriter&) = delete;
    ~FileWriter();
    void write(const fs::path& path, std::vector<uint8_t> bytes);
    void wait();

private:
    void run();
    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<std::pair<fs::path, std::vector<uint8_t>>> queue_;
    bool stop_ = false, busy_ = false;
    std::thread thread_;
};
