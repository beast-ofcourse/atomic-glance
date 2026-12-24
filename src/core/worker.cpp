#include "core/worker.hpp"

#include <algorithm>
#include <utility>

namespace ag {
namespace {

constexpr int kMaxHitsPerPage = 100;
constexpr std::size_t kMaxSearchHits = 2000;

std::size_t estimate_text_bytes(const TextPage& page) {
    std::size_t bytes = page.text.size() * 4;
    for (const auto& line : page.lines) {
        bytes += line.chars.size() * (sizeof(TextChar) + 8) + line.text.size() * 4 + sizeof(TextLine);
    }
    return bytes + 64;
}

}  // namespace

DocumentWorker::DocumentWorker(std::shared_ptr<Document> document, std::size_t cache_budget_bytes,
                               std::size_t thread_count)
    : document_(std::move(document)), render_cache_(cache_budget_bytes), text_cache_(32ULL << 20),
      thread_count_(thread_count > 0 ? thread_count
                                     : std::clamp<std::size_t>(std::thread::hardware_concurrency() / 2, 1, 4)) {}

DocumentWorker::~DocumentWorker() { stop(); }

void DocumentWorker::set_callback(Callback callback) {
    std::lock_guard lock(mutex_);
    callback_ = std::move(callback);
}

void DocumentWorker::start() {
    std::lock_guard lock(mutex_);
    if (started_ || !document_) return;
    stopping_ = false;
    started_ = true;
    threads_.reserve(thread_count_);
    for (std::size_t i = 0; i < thread_count_; ++i) threads_.emplace_back(&DocumentWorker::run, this);
}

void DocumentWorker::stop() {
    {
        std::lock_guard lock(mutex_);
        if (!started_) return;
        stopping_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    for (auto& thread : threads_) {
        if (thread.joinable()) thread.join();
    }
    threads_.clear();
    std::lock_guard lock(mutex_);
    started_ = false;
}

std::uint64_t DocumentWorker::request_page(int page, double scale, TaskKind kind, int priority) {
    std::lock_guard lock(mutex_);
    if (stopping_ || !document_) return 0;
    // A newer request for the same page and kind supersedes any queued scale.
    std::erase_if(queue_, [&](const Task& task) {
        return task.kind == kind && task.page == page;
    });
    Task task;
    task.id = next_id_++;
    task.kind = kind;
    task.page = page;
    task.scale = scale;
    task.priority = priority;
    task.sequence = next_sequence_++;
    const auto id = task.id;
    queue_.push_back(std::move(task));
    cv_.notify_one();
    return id;
}

std::uint64_t DocumentWorker::request_text(int page, int priority) {
    std::lock_guard lock(mutex_);
    if (stopping_ || !document_) return 0;
    std::erase_if(queue_, [&](const Task& task) { return task.kind == TaskKind::Text && task.page == page; });
    Task task;
    task.id = next_id_++;
    task.kind = TaskKind::Text;
    task.page = page;
    task.priority = priority;
    task.sequence = next_sequence_++;
    const auto id = task.id;
    queue_.push_back(std::move(task));
    cv_.notify_one();
    return id;
}

std::uint64_t DocumentWorker::request_search(std::string query, int priority) {
    std::lock_guard lock(mutex_);
    if (stopping_ || !document_) return 0;
    std::erase_if(queue_, [&](const Task& task) { return task.kind == TaskKind::Search; });
    Task task;
    task.id = next_id_++;
    task.kind = TaskKind::Search;
    task.query = std::move(query);
    task.priority = priority;
    task.sequence = next_sequence_++;
    const auto id = task.id;
    queue_.push_back(std::move(task));
    cv_.notify_one();
    return id;
}

void DocumentWorker::cancel_pending(TaskKind kind) {
    std::lock_guard lock(mutex_);
    std::erase_if(queue_, [&](const Task& task) { return task.kind == kind; });
}

void DocumentWorker::cancel_pending_pages_except(const std::vector<int>& keep_pages) {
    std::lock_guard lock(mutex_);
    std::erase_if(queue_, [&](const Task& task) {
        if (task.kind != TaskKind::Page) return false;
        return std::find(keep_pages.begin(), keep_pages.end(), task.page) == keep_pages.end();
    });
}

bool DocumentWorker::stop_requested() {
    std::lock_guard lock(mutex_);
    return stopping_;
}

void DocumentWorker::run() {
    for (;;) {
        Task task;
        Callback callback;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            auto best = queue_.begin();
            for (auto it = queue_.begin(); it != queue_.end(); ++it) {
                if (it->priority > best->priority ||
                    (it->priority == best->priority && it->sequence < best->sequence)) {
                    best = it;
                }
            }
            task = std::move(*best);
            queue_.erase(best);
            callback = callback_;
        }
        if (task.id == 0) continue;
        TaskResult result = [&]() {
            TaskResult out;
            out.id = task.id;
            out.kind = task.kind;
            out.page = task.page;
            out.scale = task.scale;
            out.query = task.query;
            if (task.kind == TaskKind::Page || task.kind == TaskKind::Thumbnail) {
                const PageSize size = document_->page_size(task.page);
                const TargetSize target = compute_target_size(size, task.scale, kDefaultMaxPixels);
                const RenderCacheKey key{task.page, target.width, target.height};
                std::shared_ptr<const RenderResult> cached;
                if (render_cache_.get(key, cached)) {
                    out.render = std::move(cached);
                } else {
                    auto rendered = std::make_shared<RenderResult>(
                        document_->render_page(task.page, task.scale, kDefaultMaxPixels));
                    if (rendered->ok()) {
                        render_cache_.put(key, rendered, rendered->byte_size());
                    }
                    out.render = std::move(rendered);
                }
            } else if (task.kind == TaskKind::Text) {
                std::shared_ptr<const TextPage> cached;
                if (!text_cache_.get(task.page, cached)) {
                    auto text = std::make_shared<TextPage>(document_->page_text(task.page));
                    text_cache_.put(task.page, text, estimate_text_bytes(*text));
                    cached = std::move(text);
                }
                out.text = std::move(cached);
            } else {
                auto search = std::make_shared<SearchResult>();
                search->query = task.query;
                const int pages = document_->info().page_count;
                for (int page = 0; page < pages; ++page) {
                    if (stop_requested()) {
                        search->cancelled = true;
                        break;
                    }
                    std::shared_ptr<const TextPage> text;
                    if (!text_cache_.get(page, text)) {
                        auto extracted = std::make_shared<TextPage>(document_->page_text(page));
                        text_cache_.put(page, extracted, estimate_text_bytes(*extracted));
                        text = std::move(extracted);
                    }
                    auto hits = search_text_page(*text, page, task.query, kMaxHitsPerPage);
                    for (auto& hit : hits) {
                        if (search->hits.size() >= kMaxSearchHits) {
                            search->truncated = true;
                            break;
                        }
                        search->hits.push_back(std::move(hit));
                    }
                    if (search->truncated) break;
                }
                out.search = std::move(search);
            }
            return out;
        }();
        if (callback) callback(std::move(result));
    }
}

}  // namespace ag
