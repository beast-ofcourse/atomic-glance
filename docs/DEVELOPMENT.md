# Development

## Prerequisites

| Platform | Packages |
| --- | --- |
| Linux (Debian/Ubuntu) | `cmake ninja-build pkg-config libgtk-4-dev liblua5.4-dev zlib1g-dev libfreetype-dev liblcms2-dev libssl-dev` |
| Linux (Fedora) | `cmake ninja-build pkgconf-pkg-config gtk4-devel lua-devel zlib-devel freetype-devel lcms2-devel openssl-devel` |
| macOS (Homebrew) | `cmake ninja pkg-config gtk4 lua zlib freetype lcms2 openssl@3` (set `PKG_CONFIG_PATH` for `openssl@3` and `lua`) |
| Windows (MSYS2 UCRT64) | `mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,gtk4,lua,zlib,freetype,lcms2,openssl}` |

C++20 compiler required (GCC 12+, Clang 15+, MSVC 2022+).

## Build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Options:

| Option | Default | Purpose |
| --- | --- | --- |
| `AG_BUILD_UI` | `ON` | Build the GTK4 desktop application |
| `AG_BUILD_CLI` | `ON` | Build the headless CLI |
| `AG_BUILD_TESTS` | `ON` | Build `atomic-glance-tests` |
| `AG_BUILD_BENCHMARKS` | `OFF` | Build `engine-bench` (optionally with system MuPDF for comparison) |
| `AG_STATIC_LUA` | `ON` | Link Lua statically when `liblua5.4.a` is available (Linux release binaries) |

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAG_BUILD_BENCHMARKS=ON
./build/engine-bench tests/fixtures/large.pdf --iterations 3
```

## Test suite

`atomic-glance-tests` covers document loading, encryption and wrong/owner passwords, malformed PDF mutations (120 deterministic fuzz cases), text extraction and search, LRU caches, parallel worker and cache eviction, persistence, Lua extension sandbox, PNG output, and 18 reference-image rendering comparisons (MAE/outlier thresholds) against established-engine reference renders checked into `tests/fixtures/reference/`.

Regenerate fixtures with `python3 scripts/gen_fixtures.py`, `scripts/gen_feature_fixtures.py`, and `scripts/gen_jpeg_fixture.py`.

## Packaging locally

```bash
SOURCE_DATE_EPOCH=$(git log -1 --format=%ct) \
  python3 scripts/package_release.py --build-dir build --version 0.1.0 \
  --os linux --arch x86_64 --out-dir dist
(cd dist && sha256sum -c SHA256SUMS.txt)
```

The packaging script produces deterministic archives (fixed timestamps, sorted entries, normalized permissions), a `MANIFEST.txt` for clean uninstall, `UNINSTALL.sh`/`UNINSTALL.ps1`, and a `SHA256SUMS.txt` entry.

See [`RELEASING.md`](RELEASING.md) for the GitHub Actions release pipeline and signing secrets.
