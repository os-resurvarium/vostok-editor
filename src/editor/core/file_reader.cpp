#include "core/file_reader.h"

FileReader::~FileReader() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        queue_.clear();
    }
    wake_.notify_one();
    if (thread_.joinable())
        thread_.join();
}

void FileReader::read(const fs::path& path) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(path);
        if (!thread_.joinable())
            thread_ = std::thread(&FileReader::run, this);
    }
    wake_.notify_one();
}

std::vector<FileRead> FileReader::take() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(done_, {});
}

// A read in progress still finishes and comes back with the next take().
void FileReader::cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    done_.clear();
}

void FileReader::wait() {
    std::unique_lock<std::mutex> lock(mutex_);
    idle_.wait(lock, [this] { return queue_.empty() && !busy_; });
}

void FileReader::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
        if (stop_)
            return;
        FileRead result;
        result.path = std::move(queue_.front());
        queue_.pop_front();
        busy_ = true;
        lock.unlock();
        auto started = std::chrono::steady_clock::now();
        std::ifstream in(result.path, std::ios::binary);
        result.found = (bool)in;
        if (result.found)
            result.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        result.milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        lock.lock();
        done_.push_back(std::move(result));
        busy_ = false;
        if (queue_.empty())
            idle_.notify_all();
    }
}
