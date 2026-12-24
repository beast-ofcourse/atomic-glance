#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <vector>

#ifdef AG_HAVE_MUPDF
#include <mupdf/fitz.h>
#endif

#include "core/document.hpp"
#include "core/worker.hpp"

namespace {

using Clock = std::chrono::steady_clock;

double wall_ms(Clock::time_point from) {
    return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
}

double cpu_ms() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000.0 +
           static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1000.0;
}

double median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

struct Timings {
    double open_wall = 0.0;
    double open_cpu = 0.0;
    double first_wall = 0.0;
    double first_cpu = 0.0;
    double all_wall = 0.0;
    double all_cpu = 0.0;
    double text_wall = 0.0;
    double text_cpu = 0.0;
    int pages = 0;
    double peak_rss_mb = 0.0;
};

struct Options {
    std::string path;
    std::string password;
    double scale = 1.0;
    int iterations = 3;
    bool json = false;
    bool skip_mupdf = false;
    std::string only;
};

Timings run_ag(const Options& opts) {
    Timings out;
    const double c0 = cpu_ms();
    const auto w0 = Clock::now();
    std::string error;
    std::shared_ptr<ag::Document> doc(ag::Document::open(opts.path, opts.password, error).release());
    out.open_wall = wall_ms(w0);
    out.open_cpu = cpu_ms() - c0;
    if (!doc || doc->needs_password()) {
        std::fprintf(stderr, "ag open failed: %s\n", error.c_str());
        return out;
    }
    out.pages = doc->info().page_count;

    const double c1 = cpu_ms();
    const auto w1 = Clock::now();
    doc->render_page(0, opts.scale, ag::kDefaultMaxPixels);
    out.first_wall = wall_ms(w1);
    out.first_cpu = cpu_ms() - c1;

    std::vector<double> walls;
    std::vector<double> cpus;
    for (int it = 0; it < opts.iterations; ++it) {
        const double c = cpu_ms();
        const auto w = Clock::now();
        for (int p = 0; p < out.pages; ++p) doc->render_page(p, opts.scale, ag::kDefaultMaxPixels);
        walls.push_back(wall_ms(w));
        cpus.push_back(cpu_ms() - c);
    }
    out.all_wall = median(walls);
    out.all_cpu = median(cpus);

    const double c2 = cpu_ms();
    const auto w2 = Clock::now();
    for (int p = 0; p < out.pages; ++p) doc->page_text(p);
    out.text_wall = wall_ms(w2);
    out.text_cpu = cpu_ms() - c2;

    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    out.peak_rss_mb = static_cast<double>(usage.ru_maxrss) / 1024.0;
    return out;
}

#ifdef AG_HAVE_MUPDF
Timings run_mupdf(const Options& opts) {
    Timings out;
    fz_context* ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    fz_register_document_handlers(ctx);
    const double c0 = cpu_ms();
    const auto w0 = Clock::now();
    fz_document* doc = fz_open_document(ctx, opts.path.c_str());
    if (!doc) {
        std::fprintf(stderr, "mupdf open failed\n");
        fz_drop_context(ctx);
        return out;
    }
    if (!opts.password.empty() && fz_needs_password(ctx, doc)) {
        fz_authenticate_password(ctx, doc, opts.password.c_str());
    }
    out.pages = fz_count_pages(ctx, doc);
    out.open_wall = wall_ms(w0);
    out.open_cpu = cpu_ms() - c0;

    auto render_one = [&](int p) {
        fz_try(ctx) {
            fz_page* page = fz_load_page(ctx, doc, p);
            fz_rect bounds = fz_bound_page(ctx, page);
            const float w = bounds.x1 - bounds.x0;
            const float h = bounds.y1 - bounds.y0;
            const int tw = std::max(1, static_cast<int>(std::floor(static_cast<double>(w) * opts.scale)));
            const int th = std::max(1, static_cast<int>(std::floor(static_cast<double>(h) * opts.scale)));
            fz_pixmap* pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), tw, th, nullptr, 0);
            fz_clear_pixmap_with_value(ctx, pix, 0xFF);
            fz_matrix ctm = fz_pre_translate(fz_scale(static_cast<float>(tw) / w, static_cast<float>(th) / h),
                                             -bounds.x0, -bounds.y0);
            fz_device* dev = fz_new_draw_device(ctx, ctm, pix);
            fz_run_page(ctx, page, dev, fz_identity, nullptr);
            fz_close_device(ctx, dev);
            fz_drop_device(ctx, dev);
            fz_drop_pixmap(ctx, pix);
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx) {
        }
    };

    const double c1 = cpu_ms();
    const auto w1 = Clock::now();
    render_one(0);
    out.first_wall = wall_ms(w1);
    out.first_cpu = cpu_ms() - c1;

    std::vector<double> walls;
    std::vector<double> cpus;
    for (int it = 0; it < opts.iterations; ++it) {
        const double c = cpu_ms();
        const auto w = Clock::now();
        for (int p = 0; p < out.pages; ++p) render_one(p);
        walls.push_back(wall_ms(w));
        cpus.push_back(cpu_ms() - c);
    }
    out.all_wall = median(walls);
    out.all_cpu = median(cpus);

    const double c2 = cpu_ms();
    const auto w2 = Clock::now();
    for (int p = 0; p < out.pages; ++p) {
        fz_try(ctx) {
            fz_stext_page* stext = fz_new_stext_page_from_page_number(ctx, doc, p, nullptr);
            fz_drop_stext_page(ctx, stext);
        }
        fz_catch(ctx) {
        }
    }
    out.text_wall = wall_ms(w2);
    out.text_cpu = cpu_ms() - c2;

    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    out.peak_rss_mb = static_cast<double>(usage.ru_maxrss) / 1024.0;
    fz_drop_document(ctx, doc);
    fz_drop_context(ctx);
    return out;
}
#endif

struct ParallelTiming {
    std::size_t threads = 0;
    double wall = 0.0;
    double cpu = 0.0;
    int failures = 0;
};

ParallelTiming run_parallel(const Options& opts, std::size_t threads) {
    ParallelTiming out;
    out.threads = threads;
    std::string error;
    std::shared_ptr<ag::Document> doc(ag::Document::open(opts.path, opts.password, error).release());
    if (!doc || doc->needs_password()) {
        out.failures = 1;
        return out;
    }
    const int pages = doc->info().page_count;
    std::atomic<int> done{0};
    std::atomic<int> failed{0};
    auto worker = std::make_shared<ag::DocumentWorker>(doc, 192ULL << 20, threads);
    worker->set_callback([&](ag::TaskResult r) {
        if ((r.kind == ag::TaskKind::Page || r.kind == ag::TaskKind::Thumbnail) && (!r.render || !r.render->ok())) {
            ++failed;
        }
        ++done;
    });
    const double c0 = cpu_ms();
    const auto w0 = Clock::now();
    worker->start();
    for (int p = 0; p < pages; ++p) worker->request_page(p, opts.scale, ag::TaskKind::Page, 100);
    while (done.load() < pages) std::this_thread::yield();
    out.wall = wall_ms(w0);
    out.cpu = cpu_ms() - c0;
    worker->stop();
    out.failures = failed.load();
    return out;
}

void print_row(const char* name, const Timings& t) {
    std::printf("  %-8s open=%6.2f/%6.2f  first=%7.2f/%7.2f  all=%8.2f/%8.2f  text=%7.2f/%7.2f\n", name,
                t.open_wall, t.open_cpu, t.first_wall, t.first_cpu, t.all_wall, t.all_cpu, t.text_wall,
                t.text_cpu);
}

}  // namespace

int main(int argc, char** argv) {
    Options opts;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--scale" && i + 1 < argc) opts.scale = std::atof(argv[++i]);
        else if (arg == "--iterations" && i + 1 < argc) opts.iterations = std::atoi(argv[++i]);
        else if (arg == "--password" && i + 1 < argc) opts.password = argv[++i];
        else if (arg == "--json") opts.json = true;
        else if (arg == "--skip-mupdf") opts.skip_mupdf = true;
        else if (arg == "--only" && i + 1 < argc) opts.only = argv[++i];
        else if (arg.empty() || arg[0] != '-') opts.path = arg;
    }
    if (opts.path.empty() || opts.iterations < 1) {
        std::fprintf(stderr,
                     "usage: engine-bench <pdf> [--scale 1.0] [--iterations 3] [--password pw] [--json] "
                     "[--skip-mupdf]\n");
        return 2;
    }

    Timings ag;
    if (opts.only != "mupdf") {
        ag = run_ag(opts);
        if (ag.pages == 0) return 1;
        if (!opts.json) {
            std::printf("%s scale=%.2f pages=%d iterations=%d (wall/cpu ms)\n", opts.path.c_str(), opts.scale,
                        ag.pages, opts.iterations);
            print_row("ag", ag);
            std::printf("  process peak RSS=%.0f MB\n", ag.peak_rss_mb);
        }
    }
#ifdef AG_HAVE_MUPDF
    Timings mu;
    if (!opts.skip_mupdf && opts.only != "ag") {
        mu = run_mupdf(opts);
        if (!opts.json) {
            if (opts.only == "mupdf") {
                std::printf("%s scale=%.2f pages=%d iterations=%d (wall/cpu ms)\n", opts.path.c_str(), opts.scale,
                            mu.pages, opts.iterations);
            }
            print_row("mupdf", mu);
            std::printf("  process peak RSS=%.0f MB\n", mu.peak_rss_mb);
            if (opts.only.empty() && ag.pages > 0) {
                std::printf("  ratio (mupdf cpu / ag cpu): open=%.2f first=%.2f all=%.2f text=%.2f (ag "
                            "pages/s=%.1f, mupdf pages/s=%.1f)\n",
                            mu.open_cpu / std::max(0.01, ag.open_cpu),
                            mu.first_cpu / std::max(0.01, ag.first_cpu),
                            mu.all_cpu / std::max(0.01, ag.all_cpu),
                            mu.text_cpu / std::max(0.01, ag.text_cpu),
                            ag.all_cpu > 0 ? 1000.0 * ag.pages / ag.all_cpu : 0.0,
                            mu.all_cpu > 0 ? 1000.0 * mu.pages / mu.all_cpu : 0.0);
            }
        }
    }
#endif

    if (!opts.json && opts.only.empty()) {
        std::printf("  parallel worker (cached render path):\n");
        for (std::size_t threads : {1U, 2U, 4U, 8U}) {
            const ParallelTiming p = run_parallel(opts, threads);
            std::printf("    threads=%zu wall=%8.2f ms cpu=%8.2f ms (%.1f pages/s wall) failures=%d\n", threads,
                        p.wall, p.cpu, p.wall > 0 ? 1000.0 * ag.pages / p.wall : 0.0, p.failures);
        }
    } else if (opts.json) {
        std::printf("{\"engine\":\"ag\",\"file\":\"%s\",\"scale\":%.2f,\"pages\":%d,\"iterations\":%d,"
                    "\"open_wall_ms\":%.3f,\"open_cpu_ms\":%.3f,\"first_wall_ms\":%.3f,\"first_cpu_ms\":%.3f,"
                    "\"all_wall_ms\":%.3f,\"all_cpu_ms\":%.3f,\"text_wall_ms\":%.3f,\"text_cpu_ms\":%.3f,"
                    "\"peak_rss_mb\":%.1f",
                    opts.path.c_str(), opts.scale, ag.pages, opts.iterations, ag.open_wall, ag.open_cpu,
                    ag.first_wall, ag.first_cpu, ag.all_wall, ag.all_cpu, ag.text_wall, ag.text_cpu,
                    ag.peak_rss_mb);
#ifdef AG_HAVE_MUPDF
        if (!opts.skip_mupdf) {
            std::printf(",\"mupdf_open_cpu_ms\":%.3f,\"mupdf_first_cpu_ms\":%.3f,\"mupdf_all_cpu_ms\":%.3f",
                        mu.open_cpu, mu.first_cpu, mu.all_cpu);
        }
#endif
        std::printf("}\n");
    }
    return 0;
}
