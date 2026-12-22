#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "core/config.hpp"
#include "core/document.hpp"
#include "core/extension.hpp"
#include "core/platform_paths.hpp"
#include "core/png_writer.hpp"
#include "core/search.hpp"
#include "core/text_util.hpp"

namespace {

using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Options {
    std::string password;
    std::vector<std::string> roots;
    int iterations = 1;
    double scale = 1.0;
    std::size_t max_pixels = ag::kDefaultMaxPixels;
    int limit = 200;
    bool json = false;
    std::vector<std::string> positional;
};

bool parse_options(int argc, char** argv, int start, Options& options, std::string& error) {
    for (int i = start; i < argc; ++i) {
        const std::string arg = argv[i];
        auto need_value = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                error = std::string("missing value for ") + name;
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "--password") {
            const char* value = need_value("--password");
            if (value == nullptr) return false;
            options.password = value;
        } else if (arg == "--root") {
            const char* value = need_value("--root");
            if (value == nullptr) return false;
            options.roots.emplace_back(value);
        } else if (arg == "--iterations") {
            const char* value = need_value("--iterations");
            if (value == nullptr) return false;
            options.iterations = std::max(1, std::atoi(value));
        } else if (arg == "--scale") {
            const char* value = need_value("--scale");
            if (value == nullptr) return false;
            options.scale = std::atof(value);
        } else if (arg == "--max-pixels") {
            const char* value = need_value("--max-pixels");
            if (value == nullptr) return false;
            options.max_pixels = static_cast<std::size_t>(std::strtoull(value, nullptr, 10));
        } else if (arg == "--limit") {
            const char* value = need_value("--limit");
            if (value == nullptr) return false;
            options.limit = std::max(1, std::atoi(value));
        } else if (arg == "--json") {
            options.json = true;
        } else if (arg == "--help" || arg == "-h") {
            options.positional.emplace_back("--help");
        } else if (!arg.empty() && arg.front() == '-' && arg != "-") {
            error = "unknown option: " + arg;
            return false;
        } else {
            options.positional.push_back(arg);
        }
    }
    return true;
}

int usage() {
    std::cout << "Atomic Glance CLI " << ag::kVersion << "\n\n"
              << "Usage: atomic-glance-cli <command> [options]\n\n"
              << "Commands:\n"
              << "  info <file>                       Document metadata, pages, and page sizes\n"
              << "  render <file> <page> <scale> <out.png>  Render a page to PNG (page is 1-based)\n"
              << "  text <file> <page>                Extract page text\n"
              << "  search <file> <query>             Search the document\n"
              << "  outline <file>                    Print the outline tree\n"
              << "  benchmark <file>                  Measure open, render, text, and search speed\n"
              << "  extensions                        List installed extensions and their commands\n"
              << "  run-command <file|-> <id> [arg]   Run an extension command headlessly\n"
              << "  install-extension <path>          Copy an extension into the user extension directory\n"
              << "  version                           Print the version\n\n"
              << "Options:\n"
              << "  --password <pw>    Password for encrypted documents\n"
              << "  --root <dir>       Extension root directory (repeatable)\n"
              << "  --iterations <n>   Benchmark iterations\n"
              << "  --scale <s>        Render scale in pixels per PDF point\n"
              << "  --max-pixels <n>   Per-surface pixel cap\n"
              << "  --limit <n>        Maximum search hits\n";
    return 0;
}

std::unique_ptr<ag::Document> open_document(const std::string& path, const Options& options) {
    std::string error;
    auto doc = ag::Document::open(path, options.password, error);
    if (!doc) {
        std::cerr << "error: " << error << "\n";
        return nullptr;
    }
    if (doc->needs_password()) {
        std::cerr << "error: document requires a password (use --password)\n";
        return nullptr;
    }
    return doc;
}

void print_outline(const std::vector<ag::OutlineItem>& items, int depth) {
    for (const auto& item : items) {
        std::cout << std::string(static_cast<std::size_t>(depth) * 2, ' ') << item.title;
        if (item.page >= 0) std::cout << "  [page " << (item.page + 1) << "]";
        std::cout << "\n";
        print_outline(item.children, depth + 1);
    }
}

int cmd_info(const Options& options) {
    if (options.positional.empty()) return usage();
    auto doc = open_document(options.positional[0], options);
    if (!doc) return 1;
    const auto& info = doc->info();
    const auto sizes = doc->all_page_sizes();
    std::cout << "Path:        " << info.path << "\n"
              << "Title:       " << (info.title.empty() ? "(none)" : info.title) << "\n"
              << "Author:      " << (info.author.empty() ? "(none)" : info.author) << "\n"
              << "Subject:     " << (info.subject.empty() ? "(none)" : info.subject) << "\n"
              << "Pages:       " << info.page_count << "\n"
              << "Encrypted:   " << (info.encrypted ? "yes" : "no") << "\n";
    if (!sizes.empty()) {
        std::cout << "Page 1 size: " << std::fixed << std::setprecision(2) << sizes[0].width << " x "
                  << sizes[0].height << " pt\n";
        bool uniform = true;
        for (const auto& size : sizes) {
            if (std::fabs(size.width - sizes[0].width) > 0.01 || std::fabs(size.height - sizes[0].height) > 0.01) {
                uniform = false;
                break;
            }
        }
        std::cout << "Uniform:     " << (uniform ? "yes" : "no") << "\n";
    }
    return 0;
}

int cmd_render(const Options& options) {
    if (options.positional.size() < 4) return usage();
    auto doc = open_document(options.positional[0], options);
    if (!doc) return 1;
    const int page = std::atoi(options.positional[1].c_str()) - 1;
    const double scale = std::atof(options.positional[2].c_str());
    const std::string output = options.positional[3];
    const ag::RenderResult result = doc->render_page(page, scale, options.max_pixels);
    if (!result.ok()) {
        std::cerr << "error: " << result.error << "\n";
        return 1;
    }
    std::string error;
    if (!ag::write_png(output, result.width, result.height, result.rgba.data(), error)) {
        std::cerr << "error: " << error << "\n";
        return 1;
    }
    std::cout << "Rendered page " << (page + 1) << " at " << result.width << "x" << result.height << " (scale "
              << std::fixed << std::setprecision(3) << result.scale << ") -> " << output << "\n";
    return 0;
}

int cmd_text(const Options& options) {
    if (options.positional.size() < 2) return usage();
    auto doc = open_document(options.positional[0], options);
    if (!doc) return 1;
    const int page = std::atoi(options.positional[1].c_str()) - 1;
    const ag::TextPage text = doc->page_text(page);
    std::cout << ag::utf8_from_u32(text.text) << "\n";
    return 0;
}

int cmd_search(const Options& options) {
    if (options.positional.size() < 2) return usage();
    auto doc = open_document(options.positional[0], options);
    if (!doc) return 1;
    const std::string& query = options.positional[1];
    int total = 0;
    const auto start = Clock::now();
    for (int page = 0; page < doc->info().page_count && total < options.limit; ++page) {
        const auto hits = ag::search_text_page(doc->page_text(page), page, query, options.limit - total);
        for (const auto& hit : hits) {
            ++total;
            std::cout << "Page " << (hit.page + 1) << ": " << hit.snippet << "\n";
        }
    }
    std::cout << total << " hit(s) in " << std::fixed << std::setprecision(1) << ms_since(start) << " ms\n";
    return 0;
}

int cmd_outline(const Options& options) {
    if (options.positional.empty()) return usage();
    auto doc = open_document(options.positional[0], options);
    if (!doc) return 1;
    print_outline(doc->outline(), 0);
    return 0;
}

int cmd_benchmark(const Options& options) {
    if (options.positional.empty()) return usage();
    const std::string& path = options.positional[0];
    std::string error;

    auto t0 = Clock::now();
    auto doc = ag::Document::open(path, options.password, error);
    const double open_ms = ms_since(t0);
    if (!doc || doc->needs_password()) {
        std::cerr << "error: " << (doc ? "password required" : error) << "\n";
        return 1;
    }
    const int pages = doc->info().page_count;

    t0 = Clock::now();
    const auto outline = doc->outline();
    const double outline_ms = ms_since(t0);
    (void)outline;

    t0 = Clock::now();
    const auto sizes = doc->all_page_sizes();
    const double sizes_ms = ms_since(t0);
    (void)sizes;

    t0 = Clock::now();
    ag::RenderResult first;
    for (int i = 0; i < options.iterations; ++i) {
        first = doc->render_page(0, options.scale, options.max_pixels);
    }
    const double first_page_ms = ms_since(t0) / options.iterations;
    if (!first.ok()) {
        std::cerr << "error: " << first.error << "\n";
        return 1;
    }

    t0 = Clock::now();
    std::size_t rendered = 0;
    std::size_t bytes = 0;
    for (int i = 0; i < options.iterations; ++i) {
        for (int page = 0; page < pages; ++page) {
            const auto result = doc->render_page(page, options.scale, options.max_pixels);
            if (result.ok()) {
                ++rendered;
                bytes += result.byte_size();
            }
        }
    }
    const double all_render_ms = ms_since(t0);
    const double per_page_ms = pages > 0 ? all_render_ms / (static_cast<double>(pages) * options.iterations) : 0.0;

    t0 = Clock::now();
    std::size_t characters = 0;
    for (int i = 0; i < options.iterations; ++i) {
        for (int page = 0; page < pages; ++page) {
            characters += doc->page_text(page).text.size();
        }
    }
    const double text_ms = ms_since(t0);

    t0 = Clock::now();
    int hits = 0;
    for (int i = 0; i < options.iterations; ++i) {
        hits = 0;
        for (int page = 0; page < pages; ++page) {
            hits += static_cast<int>(ag::search_text_page(doc->page_text(page), page, "atomic glance").size());
        }
    }
    const double search_ms = ms_since(t0);

    if (options.json) {
        std::cout << "{\n"
                  << "  \"file\": \"" << path << "\",\n"
                  << "  \"pages\": " << pages << ",\n"
                  << "  \"iterations\": " << options.iterations << ",\n"
                  << "  \"scale\": " << options.scale << ",\n"
                  << "  \"open_ms\": " << open_ms << ",\n"
                  << "  \"outline_ms\": " << outline_ms << ",\n"
                  << "  \"page_sizes_ms\": " << sizes_ms << ",\n"
                  << "  \"first_page_render_ms\": " << first_page_ms << ",\n"
                  << "  \"all_pages_render_ms\": " << all_render_ms << ",\n"
                  << "  \"per_page_render_ms\": " << per_page_ms << ",\n"
                  << "  \"all_pages_text_ms\": " << text_ms << ",\n"
                  << "  \"all_pages_search_ms\": " << search_ms << ",\n"
                  << "  \"rendered_pages\": " << rendered << ",\n"
                  << "  \"rendered_bytes\": " << bytes << ",\n"
                  << "  \"text_characters\": " << characters << ",\n"
                  << "  \"search_hits\": " << hits << "\n"
                  << "}\n";
    } else {
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "File:                  " << path << "\n"
                  << "Pages:                 " << pages << "\n"
                  << "Iterations:            " << options.iterations << "\n"
                  << "Render scale:          " << options.scale << " (" << first.width << "x" << first.height
                  << " for page 1)\n"
                  << "Open:                  " << open_ms << " ms\n"
                  << "Outline:               " << outline_ms << " ms\n"
                  << "Page sizes:            " << sizes_ms << " ms\n"
                  << "First page render:     " << first_page_ms << " ms\n"
                  << "All pages render:      " << all_render_ms << " ms (" << per_page_ms << " ms/page, " << rendered
                  << " pages, " << (static_cast<double>(bytes) / (1024.0 * 1024.0)) << " MiB)\n"
                  << "All pages text:        " << text_ms << " ms (" << characters << " chars)\n"
                  << "All pages search:      " << search_ms << " ms (" << hits << " hits for 'atomic glance')\n";
    }
    return 0;
}

class HeadlessHost final : public ag::ExtensionHost {
public:
    void attach(std::shared_ptr<ag::Document> doc) {
        doc_ = std::move(doc);
        if (doc_) {
            outline_ = doc_->outline();
            page_count_ = doc_->info().page_count;
        }
    }

    void log(const std::string& extension_id, const std::string& level, const std::string& message) override {
        std::cout << "[log:" << extension_id << ":" << level << "] " << message << "\n";
    }
    void notify(const std::string& message, const std::string& level) override {
        std::cout << "[notify:" << level << "] " << message << "\n";
    }
    bool has_document() const override { return doc_ != nullptr; }
    std::string document_path() const override { return doc_ ? doc_->info().path : std::string(); }
    std::string document_title() const override { return doc_ ? doc_->info().title : std::string(); }
    int page_count() const override { return page_count_; }
    int current_page() const override { return current_page_; }
    void go_to_page(int page, double x, double y) override {
        current_page_ = std::clamp(page, 0, std::max(0, page_count_ - 1));
        std::cout << "[action] go_to_page(" << (current_page_ + 1) << ", " << x << ", " << y << ")\n";
    }
    double zoom() const override { return zoom_; }
    void set_zoom(double zoom) override {
        zoom_ = std::clamp(zoom, 0.1, 8.0);
        std::cout << "[action] set_zoom(" << zoom_ << ")\n";
    }
    void set_zoom_mode(const std::string& mode) override { std::cout << "[action] zoom_mode(" << mode << ")\n"; }
    void set_theme(const std::string& theme) override { std::cout << "[action] set_theme(" << theme << ")\n"; }
    void set_sidebar(const std::string& tab) override { std::cout << "[action] set_sidebar(" << tab << ")\n"; }
    void set_fullscreen(bool fullscreen) override {
        std::cout << "[action] set_fullscreen(" << (fullscreen ? "true" : "false") << ")\n";
    }
    void search(const std::string& query) override { std::cout << "[action] search(" << query << ")\n"; }
    std::string selection_text() const override { return selection_; }
    void copy_to_clipboard(const std::string& text) override { std::cout << "[action] clipboard(" << text << ")\n"; }
    void open_uri(const std::string& uri) override { std::cout << "[action] open_uri(" << uri << ")\n"; }
    std::vector<ag::OutlineItem> document_outline() const override { return outline_; }
    void request_redraw() override {}

private:
    std::shared_ptr<ag::Document> doc_;
    std::vector<ag::OutlineItem> outline_;
    int page_count_ = 0;
    int current_page_ = 0;
    double zoom_ = 1.0;
    std::string selection_;
};

std::vector<std::string> extension_roots(const Options& options) {
    if (!options.roots.empty()) return options.roots;
    return ag::default_extension_paths();
}

int cmd_extensions(const Options& options) {
    HeadlessHost host;
    ag::ExtensionManager manager;
    manager.set_host(&host);
    const int active = manager.load_from_roots(extension_roots(options));
    std::cout << "Active extensions: " << active << "\n";
    for (const auto& info : manager.extensions()) {
        std::cout << "- " << info.id << " " << info.version << " (" << info.name << ") "
                  << (info.enabled ? "[enabled]" : "[disabled]");
        if (!info.error.empty()) std::cout << " error: " << info.error;
        std::cout << "\n    " << info.path << "\n";
        if (!info.description.empty()) std::cout << "    " << info.description << "\n";
    }
    if (!manager.commands().empty()) {
        std::cout << "\nCommands:\n";
        for (const auto& command : manager.commands()) {
            std::cout << "  " << command.id << "  " << command.title;
            if (!command.keybinding.empty()) std::cout << "  [" << command.keybinding << "]";
            if (!command.description.empty()) std::cout << "  — " << command.description;
            std::cout << "\n";
        }
    }
    const auto panels = manager.panels();
    if (!panels.empty()) {
        std::cout << "\nPanels:\n";
        for (const auto& panel : panels) {
            std::cout << "  " << panel.extension_id << "/" << panel.id << "  " << panel.title << "\n";
        }
    }
    return 0;
}

int cmd_run_command(const Options& options) {
    if (options.positional.size() < 2) return usage();
    HeadlessHost host;
    std::shared_ptr<ag::Document> doc;
    if (options.positional[0] != "-") {
        auto opened = open_document(options.positional[0], options);
        if (!opened) return 1;
        doc = std::shared_ptr<ag::Document>(std::move(opened));
        host.attach(doc);
    }
    ag::ExtensionManager manager;
    manager.set_host(&host);
    manager.load_from_roots(extension_roots(options));
    ag::EventContext context;
    if (doc) {
        context.page = 0;
        context.page_count = doc->info().page_count;
        context.zoom = 1.0;
        context.path = doc->info().path;
        context.title = doc->info().title;
        manager.emit_event("document_opened", context);
    }
    manager.emit_event("startup", context);
    const std::string command_id = options.positional[1];
    const std::string arg = options.positional.size() >= 3 ? options.positional[2] : "";
    if (manager.find_command(command_id) == nullptr) {
        std::cerr << "error: command not found: " << command_id << "\n";
        return 1;
    }
    const bool ok = manager.invoke_command(command_id, arg);
    std::cout << (ok ? "[ok] " : "[failed] ") << command_id << "\n";
    for (const auto& item : manager.status_items()) {
        std::cout << "[status:" << item.extension_id << "/" << item.id << "] " << item.text << "\n";
    }
    manager.emit_event("shutdown", context);
    return ok ? 0 : 1;
}

int cmd_install_extension(const Options& options) {
    if (options.positional.empty()) return usage();
    const fs::path source(options.positional[0]);
    std::error_code ec;
    if (!fs::exists(source, ec)) {
        std::cerr << "error: extension path does not exist: " << source << "\n";
        return 1;
    }
    fs::path target_dir(ag::user_extensions_dir());
    fs::create_directories(target_dir, ec);
    const fs::path target = target_dir / source.filename();
    fs::remove_all(target, ec);
    if (fs::is_directory(source, ec)) {
        fs::copy(source, target, fs::copy_options::recursive, ec);
    } else {
        fs::copy_file(source, target, fs::copy_options::overwrite_existing, ec);
    }
    if (ec) {
        std::cerr << "error: " << ec.message() << "\n";
        return 1;
    }
    std::cout << "Installed extension to " << target.generic_string() << "\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string command = argv[1];
    if (command == "help" || command == "--help" || command == "-h") return usage();
    if (command == "version" || command == "--version") {
        std::cout << ag::kAppName << " CLI " << ag::kVersion << "\n";
        return 0;
    }
    Options options;
    std::string error;
    if (!parse_options(argc, argv, 2, options, error)) {
        std::cerr << "error: " << error << "\n";
        return 2;
    }
    if (!options.positional.empty() && options.positional[0] == "--help") return usage();

    if (command == "info") return cmd_info(options);
    if (command == "render") return cmd_render(options);
    if (command == "text") return cmd_text(options);
    if (command == "search") return cmd_search(options);
    if (command == "outline") return cmd_outline(options);
    if (command == "benchmark") return cmd_benchmark(options);
    if (command == "extensions") return cmd_extensions(options);
    if (command == "run-command") return cmd_run_command(options);
    if (command == "install-extension") return cmd_install_extension(options);
    std::cerr << "error: unknown command: " << command << "\n";
    return 2;
}
