# Contributing

Thank you for helping improve Atomic Glance. Contributions are welcome under the project's MIT license.

## Getting started

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

See [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) for platform-specific dependencies, build options, and the extension SDK.

## Coding standards

- C++20, `-Wall -Wextra -Wpedantic` (MSVC `/W4`); keep the core portable across Linux, macOS, and Windows.
- Prefer explicit ownership, strong types, and small cohesive modules. Avoid `any`, unsafe casts, and unnecessary abstraction.
- Comments explain *why* (non-obvious PDF semantics, security bounds, concurrency), not *what*.
- Public viewer/CLI code depends only on `src/core/document.hpp` and the `ag::pdf::Engine` facade; never reach into `src/pdf/` internals from the UI.
- Every allocation from untrusted PDF input must be bounded; never silently swallow parse or crypto errors.

## Tests and rendering parity

- Add unit tests or reference-image comparisons in `tests/core_tests.cpp` for every parser, font, color, image, or rendering change.
- Generate fixtures with the scripts in `scripts/` and reference PNGs using an established renderer at scale 0.5; record MAE/outlier thresholds honestly.
- Keep `test_malformed_pdfs()` passing; fuzz-sensitive code must handle truncation and bit flips gracefully.
- Run the benchmark harness (`-DAG_BUILD_BENCHMARKS=ON`) when changing hot paths, and update `PDF_ENGINE_PERFORMANCE.md` with measured numbers.

## Pull requests

1. Fork and create a topic branch (`fix/cmap-bounds`, `feat/jbig2`).
2. Keep commits focused; write imperative commit subjects (`Fix CID width lookup`).
3. Verify build and tests locally (or let CI confirm on all three platforms).
4. Fill out the PR template, link the relevant issue, and note any performance or rendering-parity impact.
5. By contributing you certify you have the right to submit the work under the MIT license (Developer Certificate of Origin 1.1).

## Security issues

Do not open public issues for vulnerabilities. Follow [`SECURITY.md`](SECURITY.md) for private disclosure.

## Code of conduct

Participation is governed by [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md).
