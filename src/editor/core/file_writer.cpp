#include "core/file_writer.h"

FileWriter::~FileWriter() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable())
        thread_.join();
}

void FileWriter::write(const fs::path& path, std::vector<uint8_t> bytes) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.emplace_back(path, std::move(bytes));
        if (!thread_.joinable())
            thread_ = std::thread(&FileWriter::run, this);
    }
    wake_.notify_one();
}

void FileWriter::wait() {
    std::unique_lock<std::mutex> lock(mutex_);
    idle_.wait(lock, [this] { return queue_.empty() && !busy_; });
}

// A failed write is skipped (a cache file is made again).
void FileWriter::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
        if (queue_.empty())
            return;  // stopped, nothing left
        auto [path, bytes] = std::move(queue_.front());
        queue_.pop_front();
        busy_ = true;
        lock.unlock();
        std::error_code ignored;
        fs::create_directories(path.parent_path(), ignored);
        std::ofstream(path, std::ios::binary).write((const char*)bytes.data(), (std::streamsize)bytes.size());
        lock.lock();
        busy_ = false;
        if (queue_.empty())
            idle_.notify_all();
    }
}
