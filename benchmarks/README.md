# Competitive benchmark harness

`engine_bench.cpp` measures native engine open, first-page render, full-document render, text extraction, peak RSS, and parallel worker throughput on the same PDF with identical scale/target dimensions. When MuPDF development files are installed at configure time (`-DAG_BUILD_BENCHMARKS=ON`), it also runs MuPDF 1.x in-process for direct comparison.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAG_BUILD_UI=OFF -DAG_BUILD_BENCHMARKS=ON
cmake --build build -j
./build/engine-bench tests/fixtures/large.pdf --iterations 3
./build/engine-bench --only ag tests/fixtures/large.pdf --iterations 1
./build/engine-bench --json tests/fixtures/large.pdf --iterations 3
```

Options: `--scale`, `--iterations`, `--password`, `--json`, `--skip-mupdf`, `--only ag|mupdf`.

Wall-clock and process CPU times are reported separately. Use `--only` in separate processes when comparing peak RSS, because `getrusage(RUSAGE_SELF)` reports a process-wide high-water mark. Poppler is compared separately with `pdftoppm -r 72` as a subprocess CLI workload; PDFium is only comparable when installed locally.

Measured results, methodology, and caveats are documented in [`PDF_ENGINE_PERFORMANCE.md`](../PDF_ENGINE_PERFORMANCE.md).
