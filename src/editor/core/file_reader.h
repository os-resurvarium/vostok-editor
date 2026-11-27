// Reads files on a thread so the frame never waits for the disk (a virus scanner can hold a fresh file up to 90 ms).
#pragma once
#include "core/common.h"
#include <condition_variable>
#include <deque>

struct FileRead {
    fs::path path;
    std::vector<uint8_t> bytes;
    bool found = false;
    double milliseconds = 0;
};

class FileReader {
public:
    FileReader() = default;
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;
    ~FileReader();
    void read(const fs::path& path);
    std::vector<FileRead> take();
    void cancel();
    void wait();

private:
    void run();
    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<fs::path> queue_;
    std::vector<FileRead> done_;
    bool stop_ = false, busy_ = false;
    std::thread thread_;
};
