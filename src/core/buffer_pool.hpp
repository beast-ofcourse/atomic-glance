#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ag {

class PixelBufferPool {
public:
    static constexpr std::size_t kMaxBytes = 256ULL << 20;
    static constexpr std::size_t kMaxBuffers = 128;

    ~PixelBufferPool() {
        for (auto& [bytes, pointers] : free_) {
            for (void* p : pointers) ::operator delete(p);
        }
    }

    static PixelBufferPool& instance() {
        static PixelBufferPool pool;
        return pool;
    }

    void* acquire(std::size_t bytes) {
        std::lock_guard lock(mutex_);
        auto it = free_.find(bytes);
        if (it != free_.end() && !it->second.empty()) {
            void* p = it->second.back();
            it->second.pop_back();
            cached_bytes_ -= bytes;
            --buffers_;
            return p;
        }
        return ::operator new(bytes);
    }

    void release(void* p, std::size_t bytes) noexcept {
        std::lock_guard lock(mutex_);
        if (buffers_ < kMaxBuffers && cached_bytes_ + bytes <= kMaxBytes) {
            free_[bytes].push_back(p);
            cached_bytes_ += bytes;
            ++buffers_;
            return;
        }
        ::operator delete(p);
    }

private:
    std::mutex mutex_;
    std::unordered_map<std::size_t, std::vector<void*>> free_;
    std::size_t cached_bytes_ = 0;
    std::size_t buffers_ = 0;
};

template <typename T>
struct PoolAllocator {
    using value_type = T;

    T* allocate(std::size_t n) {
        return static_cast<T*>(PixelBufferPool::instance().acquire(n * sizeof(T)));
    }

    void deallocate(T* p, std::size_t n) noexcept {
        PixelBufferPool::instance().release(p, n * sizeof(T));
    }

    template <typename U>
    bool operator==(const PoolAllocator<U>&) const noexcept { return true; }
    template <typename U>
    bool operator!=(const PoolAllocator<U>&) const noexcept { return false; }
};

using PixelBuffer = std::vector<std::uint8_t, PoolAllocator<std::uint8_t>>;

}  // namespace ag
