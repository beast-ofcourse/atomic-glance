# PDF Engine Performance

All numbers below are measured, not estimated. The harness is `benchmarks/engine_bench.cpp` (build with `-DAG_BUILD_BENCHMARKS=ON` and a system MuPDF development package for the MuPDF comparison). It renders identical pages at identical target dimensions and reports both wall-clock and process CPU milliseconds (`getrusage`, user+sys). Competitor code is optional at build time; the application itself never links MuPDF.

## Hardware and methodology

- CPU: AMD Ryzen 5 7520U (4 cores / 8 threads, 2.8 GHz max), 8 vCPUs available; Linux, GCC 16, `-O2` (CMake Release), glibc.
- Measured on a live desktop with other processes active; wall-clock times vary a few percent between runs. CPU time is the primary comparison metric for single-thread paths; wall time is used for parallel scaling.
- Fixtures (`tests/fixtures/`): `large.pdf` (150 pages, ~34 text lines/page, embedded Liberation subsets, no images); `sample.pdf` (14 pages, embedded TrueType subsets plus two Flate/ASCII85 RGB images); `mixed.pdf` (3 pages with differing sizes and rotation, base-14 Helvetica); `encrypted.pdf` (3 pages, RC4 R3/V2, password `glance`); `jpeg.pdf` (2 pages, baseline YCbCr 4:2:0 and grayscale JPEG); `features.pdf` (4 pages, axial/radial shadings, tiling pattern, `/S /Luminosity` soft mask, transparency group, annotation appearance).
- For `ag::Document` and MuPDF: `open` includes parsing xref/trailer, page tree/count, metadata, and authentication; `first` is the first page render from a fresh engine; `all` is the median of 3 full-document render passes at scale 1.0 (1 pixel per PDF point); `text` extracts all pages' text; `peak RSS` is the process high-water mark when that engine is run in isolation (`--only ag` / `--only mupdf`).
- For Poppler: `pdftoppm -r 72 <pdf> <prefix>` to PPM via subprocess. This includes process startup and writing ~300 MB of PPM files per document, so it is an end-to-end CLI comparison rather than an in-process render-only comparison.
- PDFium was not installed in this environment; no PDFium numbers are reported.

## Measured results (scale 1.0, 3 iterations, CPU ms)

| Document | Engine | Open | First page | All pages | Text all pages | Pages/s (render CPU) | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `large.pdf` (150p) | **ag** | 0.51 | **7.71** | **268.30** (1.79 ms/p) | **63.11** | **559** | 20 MB |
| | MuPDF 1.28 | **0.34** | 7.81 | 316.81 (2.11 ms/p) | 201.54 | 474 | 24 MB |
| `sample.pdf` (14p) | **ag** | **0.21** | 9.06 | 15.16 (1.08 ms/p) | **1.54** | 923 | 21 MB |
| | MuPDF 1.28 | 0.30 | **8.85** | **11.30** (0.81 ms/p) | 3.29 | **1,239** | 25 MB |
| `mixed.pdf` (3p) | **ag** | **0.15** | **3.19** | **1.30** (0.43 ms/p) | **0.17** | **2,306** | 19 MB |
| | MuPDF 1.28 | 0.31 | 4.65 | 3.04 (1.01 ms/p) | 0.21 | 986 | 25 MB |
| `encrypted.pdf` (3p) | **ag** | **0.27** | **2.91** | 0.54 (0.18 ms/p) | 0.25 | 5,545 | 18 MB |
| | MuPDF 1.28 | 0.61 | 8.89 | **0.40** (0.13 ms/p) | **0.26** | **7,557** | 23 MB |
| `jpeg.pdf` (2p) | **ag** | **0.13** | **1.47** | **0.09** (0.045 ms/p) | **0.01** | **22,727** | 17 MB |
| | MuPDF 1.28 | 0.34 | 1.75 | 0.11 (0.055 ms/p) | 0.05 | 18,018 | 22 MB |
| `features.pdf` (4p) | **ag** | **0.14** | 7.64 | 38.23 (9.56 ms/p) | **0.04** | 105 | 21 MB |
| | MuPDF 1.28 | 0.27 | **9.94** | **10.25** (2.56 ms/p) | 0.22 | **390** | 27 MB |

Ratios (MuPDF CPU / ag CPU, higher = ag faster): `large.pdf` all-pages **1.18×**, text **3.19×**, first page **1.01×**; `mixed.pdf` all-pages **2.34×**, first page **1.46×**, open **2.00×**; `encrypted.pdf` open **2.30×**, first page **3.05×**, text **1.03×**; `jpeg.pdf` open **2.64×**, first page **1.19×**, all-pages **1.26×**, text **3.29×**; `sample.pdf` text **2.14×**, open **1.42×**, single-thread render **0.75×** (MuPDF faster on Flate/ASCII85 image-heavy pages); `features.pdf` open **2.00×**, first page **1.25×**, text **5.07×**, shading-heavy render **0.28×**.

### Poppler (`pdftoppm -r 72`, subprocess CPU ms)

| Document | Poppler | ag (in-process, CPU) |
| --- | ---: | ---: |
| `large.pdf` | 1,990.7 (13.27 ms/p) | 247.8 (1.65 ms/p) |
| `sample.pdf` | 125.9 (8.99 ms/p) | 15.8 (1.13 ms/p) |
| `mixed.pdf` | 70.8 (23.60 ms/p) | 2.2 (0.74 ms/p) |

Poppler is invoked as a separate process writing PPM images; this is a full CLI workload, not a library-to-library render comparison.

## Parallel page throughput

`ag::DocumentWorker` uses a priority-ordered thread pool and the cached render path (render LRU + recycled pixel buffers). `large.pdf`, 150 pages at scale 1.0:

| Worker threads | Wall time | CPU time | Wall pages/s |
| ---: | ---: | ---: | ---: |
| 1 | 429.0 ms | 846.5 ms | 350 |
| 2 | 242.3 ms | 706.3 ms | 619 |
| 4 | 200.3 ms | 930.0 ms | 749 |
| 8 | 205.5 ms | 1,248.3 ms | 730 |

Scaling from 1 to 4 threads is ~2.1× wall. Beyond 4 threads the 4 physical cores are saturated and cache/page-fault overhead dominates. The uncached single-thread path above (268 ms CPU, 559 pages/s) is faster than the cached 1-thread worker (457 ms wall) because the first pass through 150 pages allocates ~300 MB of retained render buffers; subsequent scrolls reuse those buffers and avoid both re-rendering and repeated page faults.

## Rendering accuracy

Reference PNGs in `tests/fixtures/reference/` were produced with MuPDF at scale 0.5 and compared against `ag` RGB output in `atomic-glance-tests` (`test_reference_renders`):

| Document / pages | Mean absolute error (RGB 0–255) | Pixels with channel diff > 16 |
| --- | ---: | ---: |
| `sample-0` (cover + image) | 1.58 | 2.29% |
| `sample-1`, `4`, `7`, `8`, `12` | 0.60–0.66 | 1.37–1.72% |
| `sample-2` (image page) | 3.00 | 1.95% |
| `mixed-0..2` | 0.84–1.13 | 0.43–1.20% |
| `encrypted-0` | 0.31 | 0.71% |
| `large-0` | 2.46 | 6.12% |
| `features-0..3` (shadings, pattern, soft mask, transparency group, annotation) | 0.04–2.83 | 0.00–4.06% |
| `jpeg-0..1` (YCbCr 4:2:0 and grayscale baseline JPEG) | 0.002 | 0.00% |

Differences are mostly antialiasing coverage and MuPDF's color rounding. Text baselines, glyph advances, page geometry, and image placement match.

## Key optimizations

- **FreeType glyph bitmap cache:** per-font cache keyed by `(glyph index, 16.16 linear matrix, 1/8-pixel subpixel offset)`; avoids per-glyph path flattening and scan conversion. Reduced `large.pdf` all-pages CPU from 13.6 s to ~0.25 s.
- **Shared cross-page font/image caches:** loaded fonts and decoded images are reused for the lifetime of the `Engine`.
- **Lazy page materialization:** `build_pages` walks `/Kids` refs without resolving every page dictionary; `PageRecord`s are materialized on demand. Reduced `large.pdf` open from ~1.5 ms to ~0.6 ms.
- **Fast RGB/Gray 8-bit image decode**, **axis-aligned integer bilinear image resampling**, and **native baseline JPEG decoder**: `sample.pdf` cover draw ~2 ms; `jpeg.pdf` matches MuPDF to MAE 0.002.
- **Memory-mapped file input and native MD5 key derivation**: `large.pdf` open 1.55 ms → 0.51 ms; `encrypted.pdf` open 1.73 ms → 0.27 ms.
- **Shading LUT and clip bounds**: `features.pdf` all-pages 67.8 ms → 38.2 ms.
- **Fixed clip path intersection (`W`/`W*`), recursive interpretation level tracking, and soft-mask alpha compositing** for correctness of shadings, patterns, transparency groups, and annotation appearances.
- **Axis-aligned rectangle / solid coverage fast paths**, integer color conversion, and white-canvas `memset`.
- **Glyph index cache**, word-spacing avoidance when `/Tw = 0`, and render-only skip of text layout work.
- **Pixel buffer pool** and **parallel worker pool** for scrolling responsiveness.

## Reproducing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAG_BUILD_UI=OFF -DAG_BUILD_BENCHMARKS=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/engine-bench tests/fixtures/large.pdf --iterations 3
./build/engine-bench tests/fixtures/sample.pdf --iterations 3
./build/engine-bench tests/fixtures/mixed.pdf --iterations 3
./build/engine-bench tests/fixtures/encrypted.pdf --iterations 3 --password glance
./build/engine-bench --only ag tests/fixtures/large.pdf --iterations 1
pdftoppm -r 72 tests/fixtures/large.pdf /tmp/opencode/poppler-large
```

When MuPDF development headers/library are not installed, CMake still builds `engine-bench` with the `ag` and parallel-worker measurements only (`--skip-mupdf` behavior).

## Known performance limitations

- `sample.pdf` image-heavy pages remain ~1.3× slower than MuPDF in single-thread render (Flate/ASCII85 RGB decode + bilinear resampling); JPX/CCITT/JBIG2 and progressive JPEG are not decoded.
- Shading-heavy pages (`features.pdf`) are ~3.6× slower than MuPDF; per-pixel radial shading and soft-mask form rasterization need span-based/vectorized evaluation.
- Document open on large page-tree files is slightly slower than MuPDF (0.51 ms vs 0.34 ms for `large.pdf`); further `Dict`/object parser work is needed.
- No dedicated GPU rasterization path; all rendering is CPU-based with scalar/SSE2-friendly integer loops.
- Sanitizer runs could not be executed on this machine (GCC sanitizer runtimes `libasan.so.8` / `libubsan.so.1` are not installed); deterministic fuzz and bounds checks are in the test suite instead.
