#pragma once

#include <cstddef>
#include <list>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace ag {

// Byte-bounded LRU cache. Every operation is O(1) and thread-safe; callers can
// use it from worker and UI threads without external locking.
template <typename Key, typename Value, typename Hash = std::hash<Key>>
class LruCache {
public:
    explicit LruCache(std::size_t budget_bytes = 0) : budget_(budget_bytes) {}

    void set_budget(std::size_t budget_bytes) {
        std::lock_guard lock(mutex_);
        budget_ = budget_bytes;
        evict_locked();
    }

    std::size_t budget() const {
        std::lock_guard lock(mutex_);
        return budget_;
    }

    std::size_t bytes() const {
        std::lock_guard lock(mutex_);
        return bytes_;
    }

    std::size_t size() const {
        std::lock_guard lock(mutex_);
        return entries_.size();
    }

    bool get(const Key& key, Value& out) {
        std::lock_guard lock(mutex_);
        const auto it = entries_.find(key);
        if (it == entries_.end()) return false;
        order_.splice(order_.begin(), order_, it->second.order);
        out = it->second.value;
        return true;
    }

    void put(const Key& key, Value value, std::size_t bytes) {
        std::lock_guard lock(mutex_);
        if (budget_ == 0 || bytes > budget_) return;
        const auto existing = entries_.find(key);
        if (existing != entries_.end()) {
            bytes_ -= existing->second.bytes;
            order_.erase(existing->second.order);
            entries_.erase(existing);
        }
        order_.push_front(key);
        entries_.emplace(key, Entry{std::move(value), bytes, order_.begin()});
        bytes_ += bytes;
        evict_locked();
    }

    void clear() {
        std::lock_guard lock(mutex_);
        entries_.clear();
        order_.clear();
        bytes_ = 0;
    }

private:
    struct Entry {
        Value value;
        std::size_t bytes = 0;
        typename std::list<Key>::iterator order;
    };

    void evict_locked() {
        while (bytes_ > budget_ && !order_.empty()) {
            const Key& victim = order_.back();
            const auto it = entries_.find(victim);
            if (it != entries_.end()) {
                bytes_ -= it->second.bytes;
                entries_.erase(it);
            }
            order_.pop_back();
        }
    }

    mutable std::mutex mutex_;
    std::size_t budget_ = 0;
    std::size_t bytes_ = 0;
    std::list<Key> order_;
    std::unordered_map<Key, Entry, Hash> entries_;
};

}  // namespace ag
