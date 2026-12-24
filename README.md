<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/banner-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="assets/banner.svg">
  <img src="assets/banner.svg" alt="Atomic Glance: fast, keyboard-first PDF reading with Lua extensions" width="100%">
</picture>

# <img src="assets/mark-small.svg" width="36" height="36" alt=""> Atomic Glance

[![CI](https://github.com/beast-ofcourse/atomic-glance/actions/workflows/ci.yml/badge.svg)](https://github.com/beast-ofcourse/atomic-glance/actions/workflows/ci.yml)
[![Release](https://github.com/beast-ofcourse/atomic-glance/actions/workflows/release.yml/badge.svg)](https://github.com/beast-ofcourse/atomic-glance/actions/workflows/release.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

A fast, keyboard-first PDF reader built in modern C++20 with a clean GTK4 interface, an independently engineered native PDF engine, and a sandboxed Lua extension system.

Atomic Glance is designed around one idea: a PDF viewer should feel instantaneous. Documents open through memory-mapped lazy parsing, pages render asynchronously on a priority-ordered thread pool, and every visible interaction has a keyboard path. The entire PDF stack—parsing, xref, filters, fonts, colorspaces, rasterization, encryption, and rendering—is native `ag::pdf` code with no third-party PDF engine.

## Install

### Windows (PowerShell)

```powershell
irm https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.ps1 | iex
```

### Linux / macOS

```sh
curl -fsSL https://raw.githubusercontent.com/beast-ofcourse/atomic-glance/main/installers/install.sh | sh
```

The installers detect OS and architecture, download the matching release archive and `SHA256SUMS.txt`, verify the SHA-256 checksum, install the binaries and bundled extensions, and support clean uninstall. Windows archives bundle the required DLLs and GTK runtime data; Linux release binaries link Lua statically and use your system GTK4, FreeType, lcms2, OpenSSL, and zlib packages; prebuilt macOS binaries use your system GTK4, Lua, FreeType, lcms2, OpenSSL, and zlib packages (see [`docs/INSTALLATION.md`](docs/INSTALLATION.md)). Prebuilt macOS binaries are Apple Silicon (`arm64`); Intel macOS builds from source. Set `AG_REPO=owner/repo` if the project is hosted under a different GitHub owner. See [`docs/INSTALLATION.md`](docs/INSTALLATION.md) for manual installs, GPG signature verification, environment variables, and uninstall commands.

## Features

- **Native PDF engine** — C++20 `ag::pdf` with memory-mapped lazy xref/object parsing, Flate/ASCII85/AHex/LZW/RunLength filters, native baseline JPEG (`DCTDecode`), FreeType glyph bitmap caching, ICC/Lab/Separation/DeviceN/Indexed color spaces, axial/radial shadings, tiling/shading patterns, soft masks, transparency groups, R2–R6 RC4/AES encryption, and annotation appearances.
- **Fast loading and rendering** — priority-ordered parallel worker pool, task deduplication, cross-page font/image caches, recycled pixel buffers, and byte-bounded LRU caches (192 MiB render, 32 MiB text).
- **Smooth continuous scrolling** — virtualized page layout renders only visible pages plus one-page overscan; scroll position is anchored to the PDF point under the viewport when zooming or resizing.
- **Zoom** — fit width, fit page, actual size, incremental zoom, and cursor-anchored `Ctrl`+scroll.
- **Text selection and copy** — click, drag, double-click word, triple-click line, `Ctrl+C`.
- **Search** — incremental case-insensitive search across the document with next/previous navigation and hit highlights.
- **Bookmarks** — per-document page bookmarks persisted under the user data directory.
- **Outline and thumbnails** — nested table of contents with internal link targets, and asynchronously rendered page thumbnails.
- **Internal and external links** — clickable outline targets and `http`/`https`/`mailto` links.
- **Dark mode** — light/dark/system palettes with a single toggle, persisted between sessions.
- **Password-protected documents** — modal unlock dialog with retry and error feedback.
- **Command palette** — every built-in action and extension command in one searchable list (`Ctrl+K`).
- **Drag and drop** — drop a PDF onto the window to open it.
- **Lua extensions** — commands, keybindings, event hooks, status bar items, side panels, page overlays, notifications, configuration, and multi-file modules in a sandboxed runtime.
- **Headless CLI** — the same core powers inspection, rendering, text extraction, search, benchmarking, and extension tooling.

## Documentation

| Document | Contents |
| --- | --- |
| [`docs/INSTALLATION.md`](docs/INSTALLATION.md) | One-line installers, checksum/GPG verification, uninstall, manual install |
| [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) | Platform dependencies, build options, tests, local packaging |
| [`docs/RELEASING.md`](docs/RELEASING.md) | Release workflow, reproducible builds, signing secrets |
| [`docs/architecture.md`](docs/architecture.md) | Application architecture and rendering pipeline |
| [`PDF_ENGINE_ARCHITECTURE.md`](PDF_ENGINE_ARCHITECTURE.md) | Native engine modules, implementation status, security limits |
| [`PDF_ENGINE_PERFORMANCE.md`](PDF_ENGINE_PERFORMANCE.md) | Benchmark methodology, measured comparisons, known gaps |
| [`docs/extensions.md`](docs/extensions.md) | Complete Lua extension SDK reference |
| [`CONTRIBUTING.md`](CONTRIBUTING.md), [`CHANGELOG.md`](CHANGELOG.md), [`SECURITY.md`](SECURITY.md) | Contribution workflow, release history, vulnerability reporting |

## Build from source

### Requirements

- C++20 compiler (GCC 12+, Clang 15+, or MSVC 2022+)
- CMake 3.22+, Ninja (recommended), pkg-config
- GTK4 (4.10 or newer), Lua 5.4, zlib, FreeType 2, lcms2, OpenSSL (`libcrypto`)

On Ubuntu / Debian:

```bash
sudo apt-get install cmake ninja-build pkg-config libgtk-4-dev liblua5.4-dev \
  zlib1g-dev libfreetype-dev liblcms2-dev libssl-dev
```

On Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build pkgconf-pkg-config gtk4-devel lua-devel \
  zlib-devel freetype-devel lcms2-devel openssl-devel
```

On macOS (Homebrew) and Windows (MSYS2 UCRT64), see [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md).

### Configure, build, test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Build options:

| Option | Default | Purpose |
| --- | --- | --- |
| `AG_BUILD_UI` | `ON` | Build the GTK4 desktop application (`atomic-glance`) |
| `AG_BUILD_CLI` | `ON` | Build the headless CLI (`atomic-glance-cli`) |
| `AG_BUILD_TESTS` | `ON` | Build the core test suite (`atomic-glance-tests`) |
| `AG_BUILD_BENCHMARKS` | `OFF` | Build the competitive benchmark harness (`engine-bench`) |

Bundled extensions are copied next to both executables after each build.

### Run

```bash
./build/atomic-glance tests/fixtures/sample.pdf
./build/atomic-glance-cli --help
```

Regenerate test fixtures with `python3 scripts/gen_fixtures.py`, `scripts/gen_feature_fixtures.py`, and `scripts/gen_jpeg_fixture.py`.

## Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Ctrl+O` | Open PDF |
| `Ctrl+W` | Close document |
| `Ctrl+K` / `Ctrl+P` | Command palette |
| `Ctrl+F` | Find in document |
| `F3` / `Ctrl+G` | Next match |
| `Shift+F3` / `Ctrl+Shift+G` | Previous match |
| `F9` | Toggle sidebar |
| `Ctrl++` / `Ctrl+-` | Zoom in / out |
| `Ctrl+0` | Actual size (100%) |
| `Ctrl+1` | Fit width |
| `Ctrl+2` | Fit page |
| `Ctrl+Scroll` | Zoom at pointer |
| `Ctrl+D` | Toggle bookmark |
| `Ctrl+Shift+D` | Toggle dark mode |
| `F11` | Toggle fullscreen |
| `Ctrl+Q` | Quit |
| `Page Up` / `Page Down`, `Space` / `Shift+Space` | Scroll by a screen |
| `Arrow keys` | Scroll |
| `Home` / `End` | First / last page |
| `+` / `-` | Zoom in / out |
| `Ctrl+C` | Copy selection |
| `Esc` | Clear selection, close find bar, panel, palette, or leave fullscreen |

Extension commands can register their own keybindings (for example `Ctrl+Alt+H`, `Ctrl+Alt+M`, `Ctrl+Alt+F`, `Ctrl+Alt+N` in the bundled extensions); they are listed in the Extensions sidebar and the command palette.

## Command palette

The palette searches built-in actions and every command registered by enabled extensions. Matching is case-insensitive across command titles, descriptions, and ids. Rows show the command title, description, and keybinding. Use the arrow keys or `Page Up`/`Page Down` to move, `Return` to run, and `Esc` or a click outside to close.

## Lua extensions

Extensions live in:

1. `<executable dir>/extensions` (bundled; also `../share/atomic-glance/extensions` and `../Resources/extensions` for installed layouts)
2. `<user config dir>/extensions` (user-installed; on Linux `~/.config/atomic-glance/extensions`)

An extension is either a directory with `manifest.lua` and an entry script, or a single `.lua` file that returns its manifest table. Install one with:

```bash
./build/atomic-glance-cli install-extension path/to/my-extension
```

Enable or disable extensions from the Extensions sidebar tab, or reload all extensions after editing with the reload button or `win.reload-extensions` (also available in the main menu). Enabled state is stored in `<config dir>/atomic-glance/extensions.state`.

Minimal single-file example:

```lua
ag.register_command({
  id = "hello",
  title = "Say hello",
  keybinding = "Ctrl+Alt+H",
  run = function(ctx)
    ag.notify(ctx.has_document and ("Page " .. ctx.page) or "No document", "info")
  end,
})

ag.ui.add_status_item({
  id = "hello",
  text = function(ctx) return ctx.has_document and ("Page " .. ctx.page) or "Ready" end,
})

return {
  name = "Hello",
  version = "1.0.0",
  api_version = 1,
}
```

See [`docs/extensions.md`](docs/extensions.md) for the complete API, lifecycle, sandbox rules, UI block reference, event list, configuration, and distribution guide. Three bundled extensions serve as working references:

- `extensions/hello/` — directory extension with a `util.lua` module, commands, panel, status item, overlays, event hooks, and config.
- `extensions/page-metrics.lua` — single-file extension with a panel and status item.
- `extensions/reading-mode.lua` — single-file workflow extension (focus mode, section navigation, outline export).

## CLI

```
Usage: atomic-glance-cli <command> [options]

Commands:
  info <file>                       Document metadata, pages, and page sizes
  render <file> <page> <scale> <out.png>  Render a page to PNG (page is 1-based)
  text <file> <page>                Extract page text
  search <file> <query>             Search the document
  outline <file>                    Print the outline tree
  benchmark <file>                  Measure open, render, text, and search speed
  extensions                        List installed extensions and their commands
  run-command <file|-> <id> [arg]   Run an extension command headlessly
  install-extension <path>          Copy an extension into the user extension directory
  version                           Print the version

Options:
  --password <pw>    Password for encrypted documents
  --root <dir>       Extension root directory (repeatable)
  --iterations <n>   Benchmark iterations
  --scale <s>        Render scale in pixels per PDF point
  --max-pixels <n>   Per-surface pixel cap
  --limit <n>        Maximum search hits
```

Example: `atomic-glance-cli run-command tests/fixtures/sample.pdf page-metrics.report`.

## Performance

Measured on x86-64 Linux with `engine-bench` (Release, scale 1.0, CPU ms) against MuPDF 1.28 on identical documents:

| Fixture | Pages | ag all-pages render | MuPDF all-pages render | ag text | MuPDF text |
| --- | ---: | ---: | ---: | ---: | ---: |
| `large.pdf` | 150 | **268.3 ms** | 316.8 ms | **63.1 ms** | 201.5 ms |
| `sample.pdf` | 14 | 15.2 ms | **11.3 ms** | **1.5 ms** | 3.3 ms |
| `mixed.pdf` | 3 | **1.3 ms** | 3.0 ms | **0.17 ms** | 0.21 ms |
| `encrypted.pdf` | 3 | 0.54 ms | **0.40 ms** | **0.25 ms** | 0.26 ms |
| `jpeg.pdf` | 2 | **0.09 ms** | 0.11 ms | **0.01 ms** | 0.05 ms |

Reproduce with:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAG_BUILD_BENCHMARKS=ON
./build/engine-bench tests/fixtures/large.pdf --iterations 3
```

In the UI, page textures are uploaded to the GPU via `GdkMemoryTexture` and painted by GTK's renderer. Only visible pages (plus one viewport of overscan) are requested, and uploaded textures are held in a 256 MiB LRU cache that is released when the document closes. Full methodology, parallel scaling, reference-image parity, and honest limitations are in [`PDF_ENGINE_PERFORMANCE.md`](PDF_ENGINE_PERFORMANCE.md).

## Project layout

```
assets/         Logo, mark, and README banner SVGs
src/pdf/        Native PDF engine: parser, xref, filters, JPEG, crypto, fonts, colorspaces, shading, rasterizer, renderer
src/core/       Document API adapter, worker pool, caches, search, text, persistence, extensions, PNG writer
src/ui/         GTK4 application: window, viewer, sidebar, palette, extension host, theme
src/cli/        Headless CLI
extensions/     Bundled Lua extensions
tests/          Core test suite, sandbox test extension, fixtures + reference renders
benchmarks/     Competitive benchmark harness
installers/     Checksum-verified Windows and Unix installers
scripts/        Fixture generators and deterministic release packaging
.github/        CI, release automation, issue/PR templates
docs/           Installation, development, releasing, architecture, extension SDK
```

See [`PDF_ENGINE_ARCHITECTURE.md`](PDF_ENGINE_ARCHITECTURE.md) for the engine design and [`docs/architecture.md`](docs/architecture.md) for the application architecture.

## Testing

`ctest` runs the core suite and a CLI smoke test. The core suite covers document loading (including encrypted and malformed files), text extraction and search, 18 reference-image rendering comparisons, 120 deterministic fuzz mutations, LRU caches, the parallel worker and cache eviction, persistence round-trips, PNG output, and the extension runtime (lifecycle, permissions, instruction and memory limits, sandbox escapes, nested command invocation, overlays, panels, status items, keybindings, events, config, and module loading). GitHub Actions additionally builds on Linux/macOS/Windows and runs ASan+UBSan.

## Cross-platform notes

- The core is portable C++20. Platform-specific code is limited to path discovery (`src/core/platform_paths.cpp`) and read-only memory mapping (POSIX `mmap` guarded by `#if !defined(_WIN32)`, with a buffered file fallback on Windows).
- The UI targets GTK4, available on Linux, macOS (Homebrew), and Windows (MSYS2). CMake links GTK4, Lua, zlib, FreeType, lcms2, and OpenSSL through pkg-config/CMake and does not assume a Unix toolchain.

## Contributing and security

See [`CONTRIBUTING.md`](CONTRIBUTING.md), [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md), and [`SECURITY.md`](SECURITY.md). Please report security vulnerabilities privately via GitHub Security Advisories.

## License

Atomic Glance is distributed under the [MIT license](LICENSE). External dependencies are general-purpose primitives (zlib, FreeType, lcms2, OpenSSL, Lua, GTK4) with permissive licenses; no third-party PDF engine is bundled or linked.
