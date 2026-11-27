// Drops the least recently used value first, never one used in the current frame. Value is copied around, so
// use a pointer or handle: the owner frees what put() evicts.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

template <class Value> class LruCache {
public:
    explicit LruCache(size_t capacity) : capacity_(capacity) {
    }
    // Null when not cached; marks it used in this frame.
    Value* find(const std::string& key, uint64_t frame) {
        auto it = entries_.find(key);
        if (it == entries_.end())
            return nullptr;
        it->second.frame = frame;
        return &it->second.value;
    }
    // When full, the least recently used entry not used in this frame goes into `evicted`; when every entry was used
    // in this frame nothing is added and put returns false: the caller frees the value.
    bool put(const std::string& key, Value value, uint64_t frame, std::vector<Value>& evicted) {
        if (entries_.size() >= capacity_ && !entries_.count(key)) {
            auto oldest = entries_.end();
            for (auto it = entries_.begin(); it != entries_.end(); ++it)
                if (it->second.frame < frame && (oldest == entries_.end() || it->second.frame < oldest->second.frame))
                    oldest = it;
            if (oldest == entries_.end())
                return false;
            evicted.push_back(oldest->second.value);
            entries_.erase(oldest);
        }
        auto [it, added] = entries_.insert({key, Entry{value, frame}});
        if (!added) {
            evicted.push_back(it->second.value);
            it->second = Entry{value, frame};
        }
        return true;
    }
    // Hands every value to the caller to free.
    std::vector<Value> clear() {
        std::vector<Value> values;
        for (auto& [key, entry] : entries_)
            values.push_back(entry.value);
        entries_.clear();
        return values;
    }
    size_t size() const {
        return entries_.size();
    }
    size_t capacity() const {
        return capacity_;
    }

private:
    struct Entry {
        Value value;
        uint64_t frame;
    };
    size_t capacity_;
    std::unordered_map<std::string, Entry> entries_;
};
