# Atomic Glance

A fast, keyboard-first PDF reader built in modern C++20 with a clean GTK4 interface and a sandboxed Lua extension system.

Atomic Glance is designed around one idea: a PDF viewer should feel instantaneous. Documents open in milliseconds, pages render asynchronously on a dedicated worker with a priority queue and bounded caches, and every visible interaction has a keyboard path. The C++ core is deliberately small; new features ship as Lua extensions that load, configure, and distribute without recompiling the application.

## Features

- **Fast loading and rendering** — MuPDF engine behind a small RAII wrapper, one background worker thread, priority-ordered render/text tasks, task deduplication, and LRU caches (192 MiB render, 32 MiB text).
- **Smooth continuous scrolling** — virtualized page layout renders only visible pages and keeps a one-page overscan; scroll position is anchored to the PDF point under the viewport when zooming or resizing.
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

## Build

### Requirements

- C++20 compiler (GCC 12+, Clang 15+, or MSVC 2022+)
- CMake 3.22+
- pkg-config
- GTK4 (4.10 or newer; developed against 4.22)
- Lua 5.4 (`lua` pkg-config module)
- zlib
- MuPDF 1.28 shared library (`libmupdf.so.28`); headers are vendored in `third_party/mupdf/include`

On Fedora:

```bash
sudo dnf install gcc-c++ cmake pkgconf-pkg-config gtk4-devel lua-devel zlib-devel mupdf-devel
```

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

The bundled extensions are copied next to both executables after each build. If MuPDF lives in a non-standard location, point CMake at it with `-DMUPDF_LIBRARY=/path/to/libmupdf.so.28` (or set `MUPDF_LIB_DIR`).

### Run

```bash
./build/atomic-glance tests/fixtures/sample.pdf
./build/atomic-glance-cli --help
```

Regenerate test fixtures with `python3 scripts/gen_fixtures.py` if needed; they are checked in under `tests/fixtures/`.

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

Measured with the headless CLI on the checked-in fixtures (single run, Release build, x86-64 Linux):

| Fixture | Pages | Open | First page render | All pages render | All pages text | All pages search |
| --- | --- | --- | --- | --- | --- | --- |
| `sample.pdf` | 14 | 1.6 ms | 7.8 ms | 1.8 ms/page (76 ms) | 12.3 ms total | 12.5 ms total |
| `large.pdf` | 150 | 1.8 ms | 9.4 ms | 5.9 ms/page (888 ms) | 265 ms total | 273 ms total |

Reproduce with:

```bash
./build/atomic-glance-cli benchmark tests/fixtures/sample.pdf --iterations 3
./build/atomic-glance-cli benchmark tests/fixtures/large.pdf --iterations 1
```

In the UI, page textures are uploaded to the GPU via `GdkMemoryTexture` and painted by GTK's renderer. Only visible pages (plus one viewport of overscan) are requested, and uploaded textures are held in a 256 MiB LRU cache that is released when the document closes.

## Project layout

```
src/core/       Document engine, worker, caches, search, text, persistence, extensions, PNG writer
src/ui/         GTK4 application: window, viewer, sidebar, palette, extension host, theme
src/cli/        Headless CLI
extensions/     Bundled Lua extensions
tests/          Core test suite, sandbox test extension, fixtures
docs/           Extension SDK reference and architecture notes
third_party/    Vendored MuPDF headers (AGPL-3.0-or-later)
scripts/        Fixture generator
```

See [`docs/architecture.md`](docs/architecture.md) for the module map, threading model, rendering pipeline, and design decisions.

## Testing

`ctest` runs the core suite and a CLI smoke test. The core suite covers document loading (including encrypted and malformed files), text extraction and search, LRU caches, the asynchronous worker and cache eviction, persistence round-trips, PNG output, and the extension runtime (lifecycle, permissions, instruction and memory limits, sandbox escapes, nested command invocation, overlays, panels, status items, keybindings, events, config, and module loading).

## Cross-platform notes

- The core is portable C++20. Platform-specific code is limited to path discovery (`src/core/platform_paths.cpp`), which handles XDG on Linux, `Library/Application Support` on macOS, and `APPDATA`/`LOCALAPPDATA` on Windows.
- The UI targets GTK4, which is available on Linux, macOS (Homebrew), and Windows (MSYS2). The CMake project links GTK4, Lua, zlib, and MuPDF through pkg-config/CMake and does not assume a Unix toolchain.
- No POSIX-only APIs are used outside the platform path helper.

## License

Atomic Glance links against MuPDF, which is licensed under the GNU Affero General Public License v3.0 or later (AGPL-3.0-or-later). The application as a whole is therefore distributed under AGPL-3.0-or-later. The MuPDF headers in `third_party/mupdf/include` retain their original license.
