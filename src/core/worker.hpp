#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/document.hpp"
#include "core/lru_cache.hpp"
#include "core/search.hpp"

namespace ag {

enum class TaskKind { Page, Thumbnail, Text, Search };

struct SearchResult {
    std::string query;
    std::vector<SearchHit> hits;
    bool truncated = false;
    bool cancelled = false;
};

struct TaskResult {
    std::uint64_t id = 0;
    TaskKind kind = TaskKind::Page;
    int page = 0;
    double scale = 1.0;
    std::string query;
    std::shared_ptr<const RenderResult> render;
    std::shared_ptr<const TextPage> text;
    std::shared_ptr<const SearchResult> search;
};

struct RenderCacheKey {
    int page = 0;
    int width = 0;
    int height = 0;

    bool operator==(const RenderCacheKey& other) const {
        return page == other.page && width == other.width && height == other.height;
    }
};

struct RenderCacheKeyHash {
    std::size_t operator()(const RenderCacheKey& key) const {
        std::size_t h = static_cast<std::size_t>(key.page) * 0x9E3779B97F4A7C15ULL;
        h ^= static_cast<std::size_t>(key.width) * 0xBF58476D1CE4E5B9ULL + (h << 6) + (h >> 2);
        h ^= static_cast<std::size_t>(key.height) * 0x94D049BB133111EBULL + (h << 6) + (h >> 2);
        return h;
    }
};

// Priority-ordered worker pool for the active document. Visible pages win
// over thumbnails, text extraction, and full-document search; independent
// tasks execute in parallel on the document's thread-safe engine.
class DocumentWorker {
public:
    using Callback = std::function<void(TaskResult)>;

    explicit DocumentWorker(std::shared_ptr<Document> document, std::size_t cache_budget_bytes = 192ULL << 20,
                            std::size_t thread_count = 0);
    ~DocumentWorker();

    DocumentWorker(const DocumentWorker&) = delete;
    DocumentWorker& operator=(const DocumentWorker&) = delete;

    void set_callback(Callback callback);
    void start();
    void stop();

    std::uint64_t request_page(int page, double scale, TaskKind kind = TaskKind::Page, int priority = 100);
    std::uint64_t request_text(int page, int priority = 20);
    std::uint64_t request_search(std::string query, int priority = 5);

    void cancel_pending(TaskKind kind);
    void cancel_pending_pages_except(const std::vector<int>& keep_pages);
    std::size_t cache_bytes() const { return render_cache_.bytes(); }

private:
    struct Task {
        std::uint64_t id = 0;
        TaskKind kind = TaskKind::Page;
        int page = 0;
        double scale = 1.0;
        std::string query;
        int priority = 0;
        std::uint64_t sequence = 0;
    };

    void run();
    bool stop_requested();

    std::shared_ptr<Document> document_;
    LruCache<RenderCacheKey, std::shared_ptr<const RenderResult>, RenderCacheKeyHash> render_cache_;
    LruCache<int, std::shared_ptr<const TextPage>> text_cache_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Task> queue_;
    Callback callback_;
    std::vector<std::thread> threads_;
    std::size_t thread_count_ = 1;
    bool started_ = false;
    bool stopping_ = false;
    std::uint64_t next_id_ = 1;
    std::uint64_t next_sequence_ = 1;
};

}  // namespace ag
