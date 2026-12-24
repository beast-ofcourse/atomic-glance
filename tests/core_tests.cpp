#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

#include "core/document.hpp"
#include "core/extension.hpp"
#include "core/lru_cache.hpp"
#include "core/persistence.hpp"
#include "core/platform_paths.hpp"
#include "core/png_writer.hpp"
#include "core/search.hpp"
#include "core/text_util.hpp"
#include "core/worker.hpp"

namespace {

namespace fs = std::filesystem;

void set_env(const char* name, const std::string& value) {
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}

int g_failures = 0;
std::string g_fixtures;
std::string g_source;
std::string g_temp;

#define CHECK(cond)                                                                              \
    do {                                                                                         \
        if (!(cond)) {                                                                           \
            std::cerr << "  FAIL " << __FILE__ << ":" << __LINE__ << ": " << #cond << "\n";      \
            ++g_failures;                                                                        \
        }                                                                                        \
    } while (false)

#define CHECK_EQ(actual, expected)                                                               \
    do {                                                                                         \
        const auto& a_ = (actual);                                                               \
        const auto& e_ = (expected);                                                             \
        if (!(a_ == e_)) {                                                                       \
            std::cerr << "  FAIL " << __FILE__ << ":" << __LINE__ << ": " << #actual << " == "  \
                      << #expected << "\n";                                                      \
            ++g_failures;                                                                        \
        }                                                                                        \
    } while (false)

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

std::string read_text(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

class RecordingHost final : public ag::ExtensionHost {
public:
    void log(const std::string& extension_id, const std::string& level, const std::string& message) override {
        logs.push_back(extension_id + ":" + level + ":" + message);
    }
    void notify(const std::string& message, const std::string& level) override {
        notifications.push_back(level + ":" + message);
    }
    bool has_document() const override { return has_document_; }
    std::string document_path() const override { return document_path_; }
    std::string document_title() const override { return document_title_; }
    int page_count() const override { return page_count_; }
    int current_page() const override { return current_page_; }
    void go_to_page(int page, double x, double y) override {
        current_page_ = std::clamp(page, 0, std::max(0, page_count_ - 1));
        actions.push_back("go_to_page:" + std::to_string(current_page_) + ":" + std::to_string(x) + ":" +
                          std::to_string(y));
    }
    double zoom() const override { return zoom_; }
    void set_zoom(double zoom) override {
        zoom_ = zoom;
        actions.push_back("set_zoom:" + std::to_string(zoom));
    }
    void set_zoom_mode(const std::string& mode) override { actions.push_back("zoom_mode:" + mode); }
    void set_theme(const std::string& theme) override { actions.push_back("theme:" + theme); }
    void set_sidebar(const std::string& tab) override { actions.push_back("sidebar:" + tab); }
    void set_fullscreen(bool fullscreen) override {
        actions.push_back(std::string("fullscreen:") + (fullscreen ? "true" : "false"));
    }
    void search(const std::string& query) override { actions.push_back("search:" + query); }
    std::string selection_text() const override { return selection; }
    void copy_to_clipboard(const std::string& text) override {
        clipboard = text;
        actions.push_back("clipboard");
    }
    void open_uri(const std::string& uri) override { actions.push_back("open_uri:" + uri); }
    std::vector<ag::OutlineItem> document_outline() const override { return outline; }
    void request_redraw() override { ++redraws; }

    void attach(const ag::Document& doc) {
        has_document_ = true;
        document_path_ = doc.info().path;
        document_title_ = doc.info().title;
        page_count_ = doc.info().page_count;
        outline = doc.outline();
    }

    std::vector<std::string> logs;
    std::vector<std::string> notifications;
    std::vector<std::string> actions;
    std::vector<ag::OutlineItem> outline;
    std::string selection;
    std::string clipboard;
    std::string document_path_;
    std::string document_title_;
    int page_count_ = 0;
    int current_page_ = 0;
    double zoom_ = 1.0;
    int redraws = 0;
    bool has_document_ = false;
};

// ---- Tests ----------------------------------------------------------------

void test_text_util() {
    const std::string original = "Hello, 世界 — naïve café";
    const std::u32string wide = ag::u32_from_utf8(original);
    CHECK_EQ(ag::utf8_from_u32(wide), original);
    CHECK_EQ(wide.size(), static_cast<std::size_t>(22));
    const std::u32string broken = ag::u32_from_utf8("\xFF\xFE");
    CHECK(!broken.empty());
}

void test_target_size() {
    const ag::TargetSize normal = ag::compute_target_size({600.0, 800.0}, 2.0, ag::kDefaultMaxPixels);
    CHECK_EQ(normal.width, 1200);
    CHECK_EQ(normal.height, 1600);
    const ag::TargetSize capped = ag::compute_target_size({600.0, 800.0}, 10.0, 1'000'000);
    CHECK(static_cast<std::size_t>(capped.width) * static_cast<std::size_t>(capped.height) <= 1'000'000);
    CHECK(capped.scale < 10.0);
    const ag::TargetSize tiny = ag::compute_target_size({600.0, 800.0}, 0.0, ag::kDefaultMaxPixels);
    CHECK(tiny.width > 0);
}

void test_document_sample() {
    std::string error;
    auto doc = ag::Document::open(g_fixtures + "/sample.pdf", "", error);
    CHECK(doc != nullptr);
    if (!doc) return;
    const auto& info = doc->info();
    CHECK_EQ(info.page_count, 14);
    CHECK_EQ(info.title, std::string("Atomic Glance Sample"));
    CHECK_EQ(info.author, std::string("Atomic Glance"));
    CHECK(!info.encrypted);
    CHECK(!doc->needs_password());

    const ag::PageSize size = doc->page_size(0);
    CHECK(size.width > 590.0 && size.width < 600.0);
    CHECK(size.height > 838.0 && size.height < 846.0);
    CHECK_EQ(doc->all_page_sizes().size(), static_cast<std::size_t>(14));
    CHECK_EQ(doc->page_label(0), std::string("1"));

    const auto outline = doc->outline();
    CHECK_EQ(outline.size(), static_cast<std::size_t>(13));
    CHECK_EQ(outline[0].title, std::string("Cover"));
    CHECK_EQ(outline[0].page, 0);
    CHECK_EQ(outline[1].title, std::string("Contents"));
    CHECK_EQ(outline[1].page, 1);
    CHECK_EQ(outline[2].page, 2);
    CHECK_EQ(outline[2].children.size(), static_cast<std::size_t>(1));
    CHECK_EQ(outline[2].children[0].title, std::string("How it works"));

    const auto links = doc->links(1);
    CHECK(links.size() >= 10);
    bool has_external = false;
    bool has_internal = false;
    for (const auto& link : links) {
        if (link.uri == "https://example.com") has_external = true;
        if (contains(link.uri, "#") || contains(link.uri, "ch")) has_internal = true;
    }
    CHECK(has_external);
    CHECK(has_internal);

    int page = -1;
    float x = 0.0F;
    float y = 0.0F;
    CHECK(doc->resolve_internal_link(links.front().uri, page, x, y));
    CHECK(page >= 0 && page < 14);
    CHECK(!doc->resolve_internal_link("https://example.com", page, x, y));

    const ag::TextPage text = doc->page_text(2);
    const std::string plain = ag::utf8_from_u32(text.text);
    CHECK(contains(plain, "Rendering at the speed of thought"));
    CHECK(contains(plain, "Atomic Glance renders each visible page"));
    CHECK(!text.lines.empty());
    CHECK(!text.lines[0].chars.empty());

    const auto hits = ag::search_text_page(text, 2, "LAZY DOG");
    CHECK(!hits.empty());
    if (!hits.empty()) {
        CHECK_EQ(hits[0].page, 2);
        CHECK(!hits[0].rects.empty());
        CHECK(contains(hits[0].snippet, "lazy dog"));
    }
    const auto case_hits = ag::search_text_page(text, 2, "atomic glance");
    CHECK(!case_hits.empty());
    const auto phrase = ag::search_text_page(text, 2, "each visible page on demand");
    CHECK(!phrase.empty());
    const auto empty = ag::search_text_page(text, 2, "   ");
    CHECK(empty.empty());
    const auto unicode_hits = ag::search_text_page(doc->page_text(8), 8, "naïve café");
    CHECK(!unicode_hits.empty());

    const ag::RenderResult render = doc->render_page(0, 1.0, ag::kDefaultMaxPixels);
    CHECK(render.ok());
    CHECK(render.width >= 595 && render.width <= 596);
    CHECK(render.height >= 841 && render.height <= 842);
    CHECK_EQ(render.rgba.size(), static_cast<std::size_t>(render.width) * static_cast<std::size_t>(render.height) * 4);
    CHECK(render.rgba[0] < 80);  // dark cover background
    CHECK_EQ(render.rgba[3], 255);

    const ag::RenderResult capped = doc->render_page(0, 20.0, 1'000'000);
    CHECK(capped.ok());
    CHECK(static_cast<std::size_t>(capped.width) * static_cast<std::size_t>(capped.height) <= 1'000'000);
    CHECK(capped.scale < 20.0);

    const ag::RenderResult invalid = doc->render_page(99, 1.0, ag::kDefaultMaxPixels);
    CHECK(!invalid.ok());
    CHECK(!invalid.error.empty());

    const std::string png_path = g_temp + "/render.png";
    std::string png_error;
    CHECK(ag::write_png(png_path, render.width, render.height, render.rgba.data(), png_error));
    const std::string bytes = read_text(png_path);
    CHECK(bytes.size() > 8);
    CHECK(bytes.compare(0, 8, std::string("\x89PNG\r\n\x1a\n", 8)) == 0);
}

void test_document_encrypted_and_broken() {
    std::string error;
    auto doc = ag::Document::open(g_fixtures + "/encrypted.pdf", "", error);
    CHECK(doc != nullptr);
    if (doc) {
        CHECK(doc->needs_password());
        CHECK_EQ(doc->info().page_count, 0);
        CHECK(!doc->unlock("wrong", error));
        CHECK(doc->needs_password());
        CHECK(doc->unlock("glance", error));
        CHECK(!doc->needs_password());
        CHECK_EQ(doc->info().page_count, 3);
        const std::string text = ag::utf8_from_u32(doc->page_text(0).text);
        CHECK(contains(text, "secret"));
        CHECK(!ag::search_text_page(doc->page_text(0), 0, "SECRET").empty());
    }
    auto wrong = ag::Document::open(g_fixtures + "/encrypted.pdf", "nope", error);
    CHECK(wrong != nullptr);
    if (wrong) CHECK(wrong->needs_password());

    auto broken = ag::Document::open(g_fixtures + "/broken.pdf", "", error);
    CHECK(broken == nullptr);
    CHECK(!error.empty());
    auto missing = ag::Document::open(g_fixtures + "/does-not-exist.pdf", "", error);
    CHECK(missing == nullptr);
    CHECK(!error.empty());
}

void test_document_mixed_sizes() {
    std::string error;
    auto doc = ag::Document::open(g_fixtures + "/mixed.pdf", "", error);
    CHECK(doc != nullptr);
    if (!doc) return;
    const auto sizes = doc->all_page_sizes();
    CHECK_EQ(sizes.size(), static_cast<std::size_t>(3));
    CHECK(sizes[0].height > sizes[0].width);
    CHECK(sizes[1].width > sizes[1].height);
    CHECK_EQ(static_cast<int>(sizes[2].width), 320);
    CHECK_EQ(static_cast<int>(sizes[2].height), 480);
    CHECK(doc->render_page(1, 1.0, ag::kDefaultMaxPixels).ok());
}

void test_lru_cache() {
    ag::LruCache<int, std::string> cache(10);
    cache.put(1, "a", 4);
    cache.put(2, "b", 4);
    std::string out;
    CHECK(cache.get(1, out));
    CHECK_EQ(out, std::string("a"));
    cache.put(3, "c", 4);
    CHECK_EQ(cache.size(), static_cast<std::size_t>(2));
    CHECK(cache.get(1, out));
    CHECK(!cache.get(2, out));
    CHECK(cache.get(3, out));
    cache.put(4, "huge", 100);
    CHECK_EQ(cache.size(), static_cast<std::size_t>(2));
    cache.set_budget(4);
    CHECK_EQ(cache.size(), static_cast<std::size_t>(1));
    cache.clear();
    CHECK_EQ(cache.bytes(), static_cast<std::size_t>(0));
}

void test_worker() {
    std::string error;
    auto doc = ag::Document::open(g_fixtures + "/sample.pdf", "", error);
    CHECK(doc != nullptr);
    if (!doc) return;
    auto shared = std::shared_ptr<ag::Document>(std::move(doc));
    ag::DocumentWorker worker(shared, 32ULL << 20);

    std::mutex mutex;
    std::condition_variable cv;
    std::vector<ag::TaskResult> results;
    worker.set_callback([&](ag::TaskResult result) {
        std::lock_guard lock(mutex);
        results.push_back(std::move(result));
        cv.notify_all();
    });
    worker.start();
    const auto page_id = worker.request_page(0, 1.0);
    const auto thumb_id = worker.request_page(1, 0.2, ag::TaskKind::Thumbnail, 30);
    const auto text_id = worker.request_text(2);
    const auto search_id = worker.request_search("lazy dog");
    CHECK(page_id != 0 && thumb_id != 0 && text_id != 0 && search_id != 0);

    {
        std::unique_lock lock(mutex);
        const bool done = cv.wait_for(lock, std::chrono::seconds(10), [&] { return results.size() >= 4; });
        CHECK(done);
    }
    worker.stop();

    bool got_page = false;
    bool got_thumb = false;
    bool got_text = false;
    bool got_search = false;
    for (const auto& result : results) {
        if (result.id == page_id) {
            got_page = result.render != nullptr && result.render->ok() && result.render->width >= 595;
        } else if (result.id == thumb_id) {
            got_thumb = result.render != nullptr && result.render->ok() && result.render->width < 200;
        } else if (result.id == text_id) {
            got_text = result.text != nullptr && contains(ag::utf8_from_u32(result.text->text), "Chapter 1");
        } else if (result.id == search_id) {
            got_search = result.search != nullptr && result.search->hits.size() >= 10 && !result.search->cancelled;
        }
    }
    CHECK(got_page);
    CHECK(got_thumb);
    CHECK(got_text);
    CHECK(got_search);
    CHECK(worker.cache_bytes() > 0);
}

void test_persistence() {
    const std::string doc_a = g_temp + "/documents/doc a.pdf";
    const std::string doc_b = g_temp + "/documents/doc-b.pdf";
    ag::save_bookmarks(doc_a, {{2, "Second page", 100}, {0, "Cover", 50}});
    ag::save_bookmarks(doc_b, {{4, "Other doc", 200}});
    const auto a = ag::load_bookmarks(doc_a);
    CHECK_EQ(a.size(), static_cast<std::size_t>(2));
    CHECK_EQ(a[0].page, 0);
    CHECK_EQ(a[0].title, std::string("Cover"));
    CHECK_EQ(a[1].page, 2);
    const auto b = ag::load_bookmarks(doc_b);
    CHECK_EQ(b.size(), static_cast<std::size_t>(1));
    CHECK_EQ(b[0].title, std::string("Other doc"));
    ag::save_bookmarks(doc_a, {});
    CHECK(ag::load_bookmarks(doc_a).empty());
    CHECK_EQ(ag::load_bookmarks(doc_b).size(), static_cast<std::size_t>(1));

    ag::save_setting("theme", "dark");
    CHECK_EQ(ag::load_setting("theme", "system"), std::string("dark"));
    CHECK_EQ(ag::load_setting("missing", "fallback"), std::string("fallback"));
    ag::save_setting("theme", "light");
    CHECK_EQ(ag::load_setting("theme", "system"), std::string("light"));

    ag::add_recent_file(g_fixtures + "/sample.pdf");
    ag::add_recent_file(g_fixtures + "/mixed.pdf");
    ag::add_recent_file(g_fixtures + "/sample.pdf");
    const auto recent = ag::load_recent_files();
    CHECK(recent.size() >= 2);
    CHECK_EQ(recent[0], g_fixtures + "/sample.pdf");
    CHECK_EQ(recent[1], g_fixtures + "/mixed.pdf");
}

void test_extensions() {
    // Config written before loading so the extension sees it at init.
    const fs::path config_dir = fs::path(ag::user_config_dir()) / "extensions" / "hello";
    fs::create_directories(config_dir);
    {
        std::ofstream file(config_dir / "config.lua");
        file << "return { greeting = 'Custom hello', overlay = { color = '#00ff00', alpha = 0.5 } }\n";
    }

    RecordingHost host;
    ag::ExtensionManager manager;
    manager.set_host(&host);
    const int active = manager.load_from_roots({g_source + "/tests/extensions", g_source + "/extensions"});
    CHECK_EQ(active, 4);
    CHECK_EQ(manager.extensions().size(), static_cast<std::size_t>(4));
    CHECK(manager.find_extension("hello") != nullptr);
    CHECK(manager.find_extension("hello")->enabled);
    CHECK(manager.find_extension("page-metrics") != nullptr);
    CHECK(manager.find_extension("reading-mode") != nullptr);
    CHECK(manager.find_extension("sandbox-test") != nullptr);
    CHECK_EQ(manager.commands().size(), static_cast<std::size_t>(18));
    CHECK(manager.find_command("hello.greeting") != nullptr);
    CHECK_EQ(manager.find_command("hello.greeting")->keybinding, std::string("Ctrl+Alt+H"));

    // Custom config is applied.
    CHECK(manager.invoke_command("hello.greeting"));
    CHECK(!host.notifications.empty());
    CHECK_EQ(host.notifications.back(), std::string("info:Custom hello"));
    host.notifications.clear();

    // Document-aware context and event delivery.
    std::string error;
    auto doc = ag::Document::open(g_fixtures + "/sample.pdf", "", error);
    CHECK(doc != nullptr);
    if (doc) host.attach(*doc);
    host.current_page_ = 1;
    host.zoom_ = 1.5;
    ag::EventContext context;
    context.page = 1;
    context.page_count = 14;
    context.zoom = 1.5;
    context.path = g_fixtures + "/sample.pdf";
    context.title = "Atomic Glance Sample";
    manager.emit_event("document_opened", context);
    CHECK(!host.logs.empty());
    bool opened_logged = false;
    for (const auto& line : host.logs) {
        if (contains(line, "Opened Atomic Glance Sample (14 pages)")) opened_logged = true;
    }
    CHECK(opened_logged);
    manager.emit_event("page_changed", context);
    bool page_logged = false;
    for (const auto& line : host.logs) {
        if (contains(line, "Page changed to 2/14")) page_logged = true;
    }
    CHECK(page_logged);

    CHECK(manager.invoke_command("hello.greeting"));
    CHECK_EQ(host.notifications.back(), std::string("info:Custom hello — Page 2 of 14"));
    host.notifications.clear();

    // Sandbox: forbidden globals are absent, allowed libraries work, require works.
    CHECK(manager.invoke_command("sandbox-test.check"));
    CHECK_EQ(host.notifications.back(),
             std::string("info:sandbox:io=nil,debug=nil,package=nil,dofile=nil,loadfile=nil,load=nil,os.execute=nil,"
                         "os.time=function,string=function,utf8=function,require=function,helper=ok"));
    host.notifications.clear();

    // Infinite loop is interrupted by the instruction budget and the state stays usable.
    CHECK(!manager.invoke_command("sandbox-test.loop"));
    CHECK(contains(manager.last_error("sandbox-test"), "instruction budget"));
    CHECK(manager.invoke_command("sandbox-test.check"));
    host.notifications.clear();

    // Memory bomb hits the allocator cap.
    CHECK(!manager.invoke_command("sandbox-test.memory"));
    CHECK(!manager.last_error("sandbox-test").empty());
    CHECK(manager.invoke_command("sandbox-test.check"));
    host.notifications.clear();

    // Module traversal and missing permissions are rejected.
    CHECK(!manager.invoke_command("sandbox-test.escape"));
    CHECK(contains(manager.last_error("sandbox-test"), "invalid module name"));
    CHECK(!manager.invoke_command("sandbox-test.clipboard"));
    CHECK(contains(manager.last_error("sandbox-test"), "clipboard"));
    CHECK(host.clipboard.empty());

    // Lua errors are isolated.
    CHECK(!manager.invoke_command("sandbox-test.throw"));
    CHECK(contains(manager.last_error("sandbox-test"), "boom"));
    CHECK(manager.invoke_command("sandbox-test.check"));
    host.notifications.clear();

    // Arguments, nested invocation, view actions, and overlays.
    CHECK(manager.invoke_command("sandbox-test.args", "hello"));
    CHECK_EQ(host.notifications.back(), std::string("info:arg=hello,value=hello,page=2"));
    host.notifications.clear();
    CHECK(manager.invoke_command("sandbox-test.nested"));
    CHECK_EQ(host.notifications.back(), std::string("info:arg=from-nested,value=from-nested,page=2"));
    host.notifications.clear();

    CHECK(manager.invoke_command("sandbox-test.overlay"));
    const auto overlays = manager.overlays();
    CHECK_EQ(overlays.size(), static_cast<std::size_t>(1));
    if (!overlays.empty()) {
        CHECK_EQ(overlays[0].page, 1);
        CHECK(overlays[0].r > 0.9F && overlays[0].g < 0.1F);
    }
    CHECK(host.redraws > 0);

    CHECK(manager.invoke_command("reading-mode.next-section"));
    CHECK(!host.actions.empty());
    CHECK_EQ(host.actions.back(), std::string("go_to_page:2:0.000000:0.000000"));
    host.actions.clear();
    CHECK(manager.invoke_command("reading-mode.copy-outline"));
    CHECK(contains(host.clipboard, "Cover (page 1)"));
    CHECK(contains(host.clipboard, "Appendix: Keyboard shortcuts (page 13)"));
    host.actions.clear();
    CHECK(manager.invoke_command("reading-mode.toggle-focus"));
    CHECK_EQ(host.actions[0], std::string("sidebar:none"));
    CHECK_EQ(host.actions[1], std::string("fullscreen:true"));
    host.actions.clear();

    CHECK(manager.invoke_command("hello.mark-page"));
    const auto marked = manager.overlays();
    bool found_mark = false;
    for (const auto& overlay : marked) {
        if (overlay.page == 2 && overlay.width == 240.0 && overlay.g > 0.9F && overlay.r < 0.1F) found_mark = true;
    }
    CHECK(found_mark);
    host.notifications.clear();

    CHECK(manager.invoke_command("hello.copy-page-info"));
    CHECK(contains(host.clipboard, "Atomic Glance Sample — Page 3 of 14 (150%)"));
    host.notifications.clear();

    // Status items and panels.
    const auto status = manager.status_items();
    bool has_static = false;
    bool has_dynamic = false;
    bool has_hello = false;
    for (const auto& item : status) {
        if (item.extension_id == "sandbox-test" && item.id == "static" && item.text == "static-status") {
            has_static = true;
        }
        if (item.extension_id == "sandbox-test" && item.id == "dynamic" && item.text == "page=3") has_dynamic = true;
        if (item.extension_id == "hello" && item.id == "status" && contains(item.text, "Page 3 of 14")) {
            has_hello = true;
        }
    }
    CHECK(has_static);
    CHECK(has_dynamic);
    CHECK(has_hello);

    const auto panels = manager.panels();
    CHECK_EQ(panels.size(), static_cast<std::size_t>(3));
    std::vector<ag::PanelBlock> blocks;
    CHECK(manager.render_panel("sandbox-test", "panel", blocks));
    CHECK_EQ(blocks.size(), static_cast<std::size_t>(6));
    if (blocks.size() == 6) {
        CHECK_EQ(blocks[0].type, std::string("heading"));
        CHECK_EQ(blocks[0].text, std::string("H"));
        CHECK_EQ(blocks[2].type, std::string("button"));
        CHECK_EQ(blocks[2].command, std::string("sandbox-test.check"));
        CHECK_EQ(blocks[3].items.size(), static_cast<std::size_t>(2));
        CHECK_EQ(blocks[4].type, std::string("separator"));
        CHECK_EQ(blocks[5].type, std::string("progress"));
        CHECK(blocks[5].value > 0.49 && blocks[5].value < 0.51);
    }
    CHECK(manager.render_panel("hello", "tools", blocks));
    CHECK(blocks.size() >= 8);
    CHECK(manager.render_panel("page-metrics", "metrics", blocks));
    CHECK(blocks.size() >= 4);
    CHECK(!manager.render_panel("sandbox-test", "missing", blocks));

    // Disabling persists and removes commands; enabling restores them.
    CHECK(manager.set_enabled("hello", false));
    CHECK_EQ(manager.extensions().size(), static_cast<std::size_t>(4));
    CHECK(!manager.find_extension("hello")->enabled);
    CHECK(manager.find_command("hello.greeting") == nullptr);
    CHECK_EQ(manager.commands().size(), static_cast<std::size_t>(13));
    CHECK(manager.set_enabled("hello", true));
    CHECK(manager.find_extension("hello")->enabled);
    CHECK(manager.find_command("hello.greeting") != nullptr);
    CHECK_EQ(manager.commands().size(), static_cast<std::size_t>(18));
    // Config persists across reload.
    CHECK(manager.invoke_command("hello.greeting"));
    CHECK_EQ(host.notifications.back(), std::string("info:Custom hello — Page 3 of 14"));
}

void test_extension_manifest_errors() {
    const fs::path bad_root = fs::path(g_temp) / "bad-extensions";
    fs::create_directories(bad_root / "future-api");
    fs::create_directories(bad_root / "broken-main");
    fs::create_directories(bad_root / "good");
    {
        std::ofstream(bad_root / "future-api" / "manifest.lua")
            << "return { id = 'future-api', name = 'Future', api_version = 99 }\n";
        std::ofstream(bad_root / "broken-main" / "manifest.lua")
            << "return { id = 'broken-main', name = 'Broken' }\n";
        std::ofstream(bad_root / "broken-main" / "init.lua") << "error('init exploded')\n";
        std::ofstream(bad_root / "good" / "manifest.lua") << "return { id = 'good', name = 'Good' }\n";
        std::ofstream(bad_root / "good" / "init.lua")
            << "ag.register_command({ id = 'ping', run = function() ag.notify('pong') end })\n";
    }
    RecordingHost host;
    ag::ExtensionManager manager;
    manager.set_host(&host);
    const int active = manager.load_from_roots({bad_root.generic_string()});
    CHECK_EQ(active, 1);
    const auto* future = manager.find_extension("future-api");
    CHECK(future != nullptr);
    if (future) {
        CHECK(!future->enabled);
        CHECK(contains(future->error, "API version"));
    }
    const auto* broken = manager.find_extension("broken-main");
    CHECK(broken != nullptr);
    if (broken) {
        CHECK(!broken->enabled);
        CHECK(contains(broken->error, "init exploded"));
    }
    CHECK(manager.invoke_command("good.ping"));
    CHECK_EQ(host.notifications.back(), std::string("info:pong"));
    CHECK(!manager.invoke_command("does.not.exist"));
}

struct RgbImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;
};

std::uint8_t paeth(std::uint8_t a, std::uint8_t b, std::uint8_t c) {
    const int p = static_cast<int>(a) + static_cast<int>(b) - static_cast<int>(c);
    const int pa = std::abs(p - static_cast<int>(a));
    const int pb = std::abs(p - static_cast<int>(b));
    const int pc = std::abs(p - static_cast<int>(c));
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
}

bool read_png(const std::string& path, RgbImage& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    static constexpr std::uint8_t kSignature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (data.size() < 8 || !std::equal(data.begin(), data.begin() + 8, kSignature)) return false;
    std::vector<std::uint8_t> idat;
    int color_type = 2;
    std::size_t pos = 8;
    while (pos + 12 <= data.size()) {
        const std::size_t length = (static_cast<std::size_t>(data[pos]) << 24) |
                                   (static_cast<std::size_t>(data[pos + 1]) << 16) |
                                   (static_cast<std::size_t>(data[pos + 2]) << 8) | data[pos + 3];
        const std::string type(reinterpret_cast<const char*>(data.data() + pos + 4), 4);
        if (pos + 12 + length > data.size()) return false;
        const std::uint8_t* chunk = data.data() + pos + 8;
        if (type == "IHDR") {
            if (length < 13 || chunk[8] != 8 || (chunk[9] != 2 && chunk[9] != 6) || chunk[10] != 0 ||
                chunk[11] != 0 || chunk[12] != 0) {
                return false;
            }
            color_type = chunk[9];
            out.width = static_cast<int>((static_cast<std::uint32_t>(chunk[0]) << 24) |
                                         (static_cast<std::uint32_t>(chunk[1]) << 16) |
                                         (static_cast<std::uint32_t>(chunk[2]) << 8) | chunk[3]);
            out.height = static_cast<int>((static_cast<std::uint32_t>(chunk[4]) << 24) |
                                          (static_cast<std::uint32_t>(chunk[5]) << 16) |
                                          (static_cast<std::uint32_t>(chunk[6]) << 8) | chunk[7]);
        } else if (type == "IDAT") {
            idat.insert(idat.end(), chunk, chunk + length);
        } else if (type == "IEND") {
            break;
        }
        pos += 12 + length;
    }
    if (out.width <= 0 || out.height <= 0 || idat.empty()) return false;
    const int bpp = color_type == 6 ? 4 : 3;
    uLongf raw_size = static_cast<uLongf>(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(bpp) + 1) *
                      static_cast<std::size_t>(out.height);
    std::vector<std::uint8_t> raw(raw_size);
    if (uncompress(raw.data(), &raw_size, idat.data(), static_cast<uLong>(idat.size())) != Z_OK) return false;
    const std::size_t stride = static_cast<std::size_t>(out.width) * static_cast<std::size_t>(bpp);
    out.rgb.assign(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 3, 0);
    std::vector<std::uint8_t> prev(stride, 0);
    std::vector<std::uint8_t> row(stride, 0);
    for (int y = 0; y < out.height; ++y) {
        const std::size_t offset = static_cast<std::size_t>(y) * (stride + 1);
        if (offset + stride + 1 > raw_size) return false;
        const std::uint8_t filter = raw[offset];
        const std::uint8_t* src = raw.data() + offset + 1;
        for (std::size_t i = 0; i < stride; ++i) {
            const std::uint8_t a = i >= static_cast<std::size_t>(bpp) ? row[i - bpp] : 0;
            const std::uint8_t b = prev[i];
            const std::uint8_t c = i >= static_cast<std::size_t>(bpp) ? prev[i - bpp] : 0;
            std::uint8_t value = src[i];
            if (filter == 1) value = static_cast<std::uint8_t>(value + a);
            else if (filter == 2) value = static_cast<std::uint8_t>(value + b);
            else if (filter == 3) value = static_cast<std::uint8_t>(value + (a + b) / 2);
            else if (filter == 4) value = static_cast<std::uint8_t>(value + paeth(a, b, c));
            else if (filter != 0) return false;
            row[i] = value;
        }
        for (int x = 0; x < out.width; ++x) {
            const std::size_t dst = (static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) +
                                     static_cast<std::size_t>(x)) * 3;
            out.rgb[dst] = row[static_cast<std::size_t>(x) * bpp];
            out.rgb[dst + 1] = row[static_cast<std::size_t>(x) * bpp + 1];
            out.rgb[dst + 2] = row[static_cast<std::size_t>(x) * bpp + 2];
        }
        prev = row;
    }
    return true;
}

void test_reference_renders() {
    struct Case {
        const char* pdf;
        const char* password;
        int page;
        const char* reference;
        double max_mae;
        double max_outlier_pct;
    };
    const Case cases[] = {
        {"sample.pdf", "", 0, "sample-0.png", 2.0, 3.0},
        {"sample.pdf", "", 1, "sample-1.png", 1.5, 2.5},
        {"sample.pdf", "", 2, "sample-2.png", 4.0, 2.5},
        {"sample.pdf", "", 4, "sample-4.png", 1.5, 2.5},
        {"sample.pdf", "", 7, "sample-7.png", 1.5, 2.5},
        {"sample.pdf", "", 8, "sample-8.png", 1.5, 2.5},
        {"sample.pdf", "", 12, "sample-12.png", 1.5, 2.5},
        {"mixed.pdf", "", 0, "mixed-0.png", 2.0, 2.0},
        {"mixed.pdf", "", 1, "mixed-1.png", 2.0, 2.0},
        {"mixed.pdf", "", 2, "mixed-2.png", 3.0, 3.0},
        {"encrypted.pdf", "glance", 0, "encrypted-0.png", 1.0, 1.5},
        {"large.pdf", "", 0, "large-0.png", 3.0, 7.0},
        {"features.pdf", "", 0, "features-0.png", 3.0, 3.0},
        {"features.pdf", "", 1, "features-1.png", 4.0, 5.0},
        {"features.pdf", "", 2, "features-2.png", 1.5, 2.0},
        {"features.pdf", "", 3, "features-3.png", 1.0, 1.0},
        {"jpeg.pdf", "", 0, "jpeg-0.png", 1.0, 0.5},
        {"jpeg.pdf", "", 1, "jpeg-1.png", 1.0, 0.5},
    };
    for (const Case& item : cases) {
        RgbImage ref;
        CHECK(read_png(g_fixtures + "/reference/" + item.reference, ref));
        std::string error;
        auto doc = ag::Document::open(g_fixtures + "/" + item.pdf, item.password, error);
        CHECK(doc != nullptr);
        if (!doc || ref.rgb.empty()) continue;
        const ag::RenderResult rendered = doc->render_page(item.page, 0.5, ag::kDefaultMaxPixels);
        CHECK(rendered.ok());
        CHECK_EQ(rendered.width, ref.width);
        CHECK_EQ(rendered.height, ref.height);
        if (!rendered.ok() || rendered.width != ref.width || rendered.height != ref.height) continue;
        double sum = 0.0;
        std::size_t outliers = 0;
        const std::size_t pixels = static_cast<std::size_t>(ref.width) * static_cast<std::size_t>(ref.height);
        for (std::size_t i = 0; i < pixels; ++i) {
            int max_diff = 0;
            for (int c = 0; c < 3; ++c) {
                const int diff = std::abs(static_cast<int>(rendered.rgba[i * 4 + c]) -
                                          static_cast<int>(ref.rgb[i * 3 + c]));
                sum += diff;
                max_diff = std::max(max_diff, diff);
            }
            if (max_diff > 16) ++outliers;
        }
        const double mae = sum / static_cast<double>(pixels * 3);
        const double outlier_pct = 100.0 * static_cast<double>(outliers) / static_cast<double>(pixels);
        if (mae > item.max_mae || outlier_pct > item.max_outlier_pct) {
            std::cerr << "Reference mismatch for " << item.reference << ": MAE=" << mae
                      << " outliers=" << outlier_pct << "%\n";
            ++g_failures;
        }
    }
}

void test_malformed_pdfs() {
    std::ifstream input(g_fixtures + "/mixed.pdf", std::ios::binary);
    const std::vector<std::uint8_t> original((std::istreambuf_iterator<char>(input)),
                                             std::istreambuf_iterator<char>());
    CHECK(!original.empty());
    std::uint32_t state = 0x9E3779B9U;
    auto next = [&] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    const std::string path = g_temp + "/fuzz.pdf";
    for (int iteration = 0; iteration < 120; ++iteration) {
        std::vector<std::uint8_t> bytes = original;
        const int edits = 1 + static_cast<int>(next() % 6);
        for (int e = 0; e < edits && !bytes.empty(); ++e) {
            const std::size_t at = next() % bytes.size();
            if ((next() & 3U) == 0) {
                bytes.resize(at);
            } else {
                bytes[at] = static_cast<std::uint8_t>(next());
            }
        }
        {
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        std::string error;
        auto doc = ag::Document::open(path, "", error);
        if (!doc || doc->needs_password()) continue;
        doc->outline();
        doc->all_page_sizes();
        const int count = std::min(doc->info().page_count, 3);
        for (int page = 0; page < count; ++page) {
            doc->page_text(page);
            doc->links(page);
            const auto rendered = doc->render_page(page, 0.25, 1'000'000);
            if (rendered.ok()) {
                CHECK_EQ(rendered.rgba.size(), static_cast<std::size_t>(rendered.width) *
                                                   static_cast<std::size_t>(rendered.height) * 4);
            }
        }
    }
}

}  // namespace

int main() {
    g_source = AG_SOURCE_DIR;
    g_fixtures = g_source + "/tests/fixtures";
    std::error_code ec;
    g_temp = (fs::temp_directory_path(ec) / "atomic-glance-tests").generic_string();
    fs::remove_all(g_temp, ec);
    fs::create_directories(g_temp + "/config", ec);
    fs::create_directories(g_temp + "/data", ec);
#if defined(_WIN32)
    set_env("APPDATA", g_temp + "/config");
    set_env("LOCALAPPDATA", g_temp + "/data");
#elif defined(__APPLE__)
    set_env("HOME", g_temp);
#else
    set_env("XDG_CONFIG_HOME", g_temp + "/config");
    set_env("XDG_DATA_HOME", g_temp + "/data");
#endif

    const bool verbose = std::getenv("AG_TEST_VERBOSE") != nullptr;
#define RUN_TEST(fn)                                              \
    do {                                                          \
        if (verbose) std::cerr << "[test] " #fn "\n";              \
        fn();                                                     \
    } while (0)
    RUN_TEST(test_text_util);
    RUN_TEST(test_target_size);
    RUN_TEST(test_document_sample);
    RUN_TEST(test_document_encrypted_and_broken);
    RUN_TEST(test_document_mixed_sizes);
    RUN_TEST(test_lru_cache);
    RUN_TEST(test_worker);
    RUN_TEST(test_persistence);
    RUN_TEST(test_extensions);
    RUN_TEST(test_extension_manifest_errors);
    RUN_TEST(test_reference_renders);
    RUN_TEST(test_malformed_pdfs);
#undef RUN_TEST

    if (g_failures == 0) {
        std::cout << "All core tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " check(s) failed.\n";
    return 1;
}
