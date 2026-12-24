# Architecture

Atomic Glance is split into a portable C++20 core (`ag_core`), a GTK4 desktop front end, and a headless CLI. Both executables link the same core, so document handling, rendering, search, persistence, and the Lua extension runtime behave identically in the UI and in automation.

## Design principles

- **One engine, small surface.** The native `ag::pdf::Engine` is wrapped by a single `ag::Document` class. Everything else works with plain structs (`RenderResult`, `TextPage`, `SearchHit`, `OutlineItem`, `Link`).
- **Rendering never blocks the UI.** Page, thumbnail, text, and search work runs on a priority-ordered worker pool; the UI thread only lays out, uploads textures, and paints.
- **Bounded memory.** Render results, extracted text, and uploaded page textures live in byte-budgeted LRU caches (192 MiB, 32 MiB, and 256 MiB).
- **Explicit lifetime.** Asynchronous callbacks carry a `weak_ptr` to an `AsyncGate` and a document generation counter, so results for closed windows or replaced documents are dropped without touching freed state.
- **Extensions are isolated and optional.** Each extension has a private Lua state with its own allocator, instruction hook, and curated API. The core never depends on a specific extension.
- **No speculative abstraction.** Modules map to one responsibility; data crosses layers as values, not inheritance hierarchies.

## Module map

```
src/core/
  document.*        Thin adapter over ag::pdf::Engine: open/unlock, metadata, page sizes, outline, links, text, render
  buffer_pool.hpp   Recycled pixel buffers for render results
  document_types.hpp Stable value types for the engine API
  worker.*          DocumentWorker: parallel thread pool, priority queue, dedup, render/text LRU caches, search
  lru_cache.hpp     Thread-safe byte-bounded LRU cache
  render_types.hpp  PageSize, Rect, RenderResult, compute_target_size
  search.*          Case-insensitive Unicode search with whitespace normalization
  text_util.*       UTF-8/codepoint helpers and text normalization shared by search and selection
  persistence.*     Bookmarks, recent files, settings
  platform_paths.*  Config/data/extension directories and executable location per OS
  extension.*       ExtensionManager: discovery, sandboxed Lua states, API, commands, events, UI data
  png_writer.*      Minimal PNG encoder (zlib) used by the CLI renderer and tests

src/ui/
  main.cpp          GtkApplication entry point, command-line handling
  app_window.*      AppWindow: window composition, actions/accelerators, document lifecycle, worker glue
  viewer.*          Continuous-scroll layout, zoom anchoring, painting, input, selection, links, search
  page_view.*       Custom GtkWidget hosting the page canvas and input controllers
  sidebar.*         Welcome screen, outline/thumbnails/bookmarks/extensions tabs, panels, palette, notifications
  extension_host.*  ExtensionHost implementation and extension UI refresh/keybinding/command plumbing
  theme.*           Light/dark palettes and generated CSS

src/pdf/            Native PDF engine (see PDF_ENGINE_ARCHITECTURE.md)
src/cli/main.cpp    Headless commands: info, render, text, search, outline, benchmark, extensions, run-command, install-extension
```

## Document layer

`ag::Document` owns a `std::unique_ptr<ag::pdf::Engine>` and exposes:

- `open(path, password, error)` — opens the document with the native engine, extracts metadata, page count, and encryption flags. A password-protected file opens successfully with `needs_password() == true`; `unlock(password, error)` retries authentication.
- `page_size`, `all_page_sizes`, `page_label`, `outline`, `links`, `page_text`, `resolve_internal_link`.
- `render_page(page, scale, max_pixels)` — renders to tightly packed RGBA8 with a top-left origin.

`ag::pdf::Engine` is thread-safe for concurrent page rendering and text extraction. Its `File` parses the xref and page tree lazily, caches decoded objects and streams, and protects mutable cache state with recursive mutexes; fonts guard FreeType face state and glyph masks per font; the render cache shares fonts and decoded images across pages. Errors are returned as strings or result fields, never as exceptions or `longjmp`.

### Render sizing

`compute_target_size(page, scale, max_pixels)` is the single source of truth for output dimensions and is used both by the renderer and by cache keys:

- `scale` is pixels per PDF point, clamped to `[0.01, 64]`.
- The longer side is capped at 16,384 pixels.
- Total pixels are capped at `max_pixels` (16,000,000 by default), shrinking the scale uniformly if needed.
- Dimensions are floored and clamped to at least 1×1, so the pixel cap is never exceeded by rounding.

The UI requests page renders at `zoom × device_scale` so output matches physical pixels on HiDPI displays.

## Worker and caches

`ag::DocumentWorker` owns one `std::thread` and one `std::deque<Task>` guarded by a mutex and condition variable.

- **Task kinds and priorities**: `Page` (visible pages priority 100, overscan priority 50, thumbnails use `TaskKind::Thumbnail` at priority 30), `Text` (20), `Search` (5). The queue is ordered by priority, then insertion sequence; lower priority values run after higher ones, so visible pages always preempt thumbnails, text extraction, and full-document search.
- **Deduplication**: queueing a page render for the same `(kind, page)` replaces any queued task for that page, so rapid scrolling never builds up stale renders.
- **Cancellation**: the UI cancels pending page tasks outside the kept page window and can cancel all pending tasks of a kind.
- **Render cache**: `LruCache<RenderCacheKey, shared_ptr<const RenderResult>>` keyed by `(page, width, height)`, budget 192 MiB by default. Cache hits are returned immediately as completed tasks.
- **Text cache**: `LruCache<int, shared_ptr<const TextPage>>`, budget 32 MiB.
- **Search**: runs on the worker over pages in order, reusing cached text, stops at the hit limit (2,000 total, 100 per page), and reports whether results were truncated.

A task is delivered through the callback with a `TaskResult` containing the task id, kind, page, scale, and a `shared_ptr` to the render, text, or search payload. Rendering a page that the UI no longer needs is harmless: the result simply lands in the LRU cache (or is discarded if over budget).

## UI layer

### Window composition

`AppWindow` builds:

```
GtkApplicationWindow
└─ GtkOverlay
   ├─ GtkBox (vertical)
   │  ├─ GtkHeaderBar (open, sidebar toggle, bookmark, title, find, zoom out, zoom label, zoom in, menu)
   │  ├─ GtkRevealer (find bar)
   │  ├─ GtkBox (horizontal)
   │  │  ├─ GtkRevealer (sidebar, 290 px; GtkStackSwitcher + Outline/Thumbnails/Bookmarks/Extensions pages)
   │  │  └─ GtkOverlay
   │  │     ├─ GtkStack (welcome / viewer)
   │  │     └─ GtkRevealer (extension panel, 340 px, right side)
   │  └─ Status bar (page indicator, notification, extension status items, zoom label)
   └─ Command palette backdrop (GtkEntry + GtkListBox in a centered card)
```

Actions are registered as `win.*` `GSimpleAction`s and bound to accelerators in `install_accels()`. The same actions are exposed to assistive technologies and used by the palette.

### Continuous-scroll layout

The viewer is not a `GtkScrolledWindow` containing widgets per page. `AgPageView` is a single custom `GtkWidget` backed by two `GtkAdjustment`s; the page stack is laid out in content coordinates:

- Each page has a size in PDF points from `Document::page_size`; displayed size is `pdf_size × zoom`.
- Pages are stacked vertically in document order with a 24 px outer margin and a 16 px gap.
- `recompute_layout()` recomputes page origins and updates adjustment upper bounds. It is O(pages) arithmetic and runs only on document open, zoom change, or viewport resize.
- Only pages intersecting the viewport are painted. Pages within one viewport height above or below are requested at priority 50 as overscan; pages within two pages of the visible range are kept, and pending requests outside that window are cancelled.
- Rendered pages are uploaded once as `GdkMemoryTexture` (RGBA8) and cached in an LRU map keyed by page and pixel size (bounded at 256 MiB). GTK's renderer composites them on the GPU; pages without a texture yet draw a placeholder with their page number.
- Overlays (selection highlights, search hits, extension rectangles, link hover) are drawn as snapshot nodes in page coordinates.

### Zoom and scroll anchoring

Zoom is stored as a factor (`1.0` = 100%, clamped to `[0.1, 8.0]`). Zoom modes are `fit-width` (default on open), `fit-page`, and `custom`:

- `fit-width` uses the widest page and the viewport width minus margins.
- `fit-page` uses the largest page and the smaller of width/height constraints.
- When the viewport resizes while a fit mode is active, zoom is recomputed to keep fitting.

When zoom changes (keyboard, buttons, `Ctrl`+scroll, fit mode, extension command), the viewer captures the PDF point under the cursor (or viewport center) and the pointer's offset inside the viewport, recomputes layout, and restores the scroll adjustments so that the same PDF point stays under the pointer. The same anchoring applies when the sidebar opens or closes and changes viewport width. `Ctrl`+scroll zooms exponentially (`1.12^-delta`) around the pointer.

### Text, selection, and search

- Page text is extracted as structured lines of `TextChar` (codepoint, bounding box, font size, bold flag). The UI requests it lazily for visible pages at priority 20.
- Hit testing picks the line whose vertical bounds are nearest the click, then the character whose box contains the horizontal position.
- Selection is an anchor/focus pair of `(line, char)` positions on one page. Dragging extends the focus; double-click selects a word (Unicode word characters and `_`); triple-click selects a line. Rectangles are merged per line and split at gaps wider than the character size, so columns and justified text highlight correctly. Copy converts codepoints to UTF-8 and joins lines with newlines.
- Clicking a link rectangle opens internal links through `Document::resolve_internal_link` or launches external `http`/`https`/`mailto` URIs with `GtkUriLauncher`. Clicking a link does not start a text selection.
- Search runs on the worker. Results are stored per page with their rectangles; the current hit is highlighted and scrolled into view. Text input is debounced by the `GtkSearchEntry` (160 ms).

### Textures and memory

`texture_from_render()` wraps the render result in a `GBytes` whose free function releases the owning `shared_ptr`, then creates a `GdkMemoryTexture` from it. The pixel buffer therefore stays alive exactly as long as the texture needs it, with no copy. Uploaded textures are stored in an LRU map keyed by `(page, width, height)` and bounded at 256 MiB; entries are evicted least-recently-used, and all textures are released when the document closes. Combined with the worker's 192 MiB render cache, memory stays bounded even for very large documents, while recently rendered pages stay warm when scrolling back or zooming between nearby levels.

### Extension integration in the UI

`AppWindow` implements `ag::ExtensionHost`. UI-facing extension state is re-evaluated at well-defined points:

- `load_extensions()` / `reload_extensions()` rebuild the Extensions tab, keybindings, status items, and any open panel.
- `refresh_extension_ui(rebuild_lists)` runs after commands, enable/disable toggles, and reloads.
- `refresh_status_items()` calls each status item's function and rebuilds labels (warning/error styling, 36-character ellipsis).
- Panels are rendered on demand into a right-side revealer; buttons invoke commands with optional arguments.
- Overlays from all active extensions are collected during painting and drawn in page coordinates.

Keybindings declared by commands are parsed into `(keyval, modifiers)` and checked in the page view's key handler before built-in single-key shortcuts. Commands invoked from the UI emit `command_invoked`; a failure shows a notification and logs the Lua error.

Events are emitted through `emit_host_event`, which suppresses nested emission with a flag. `startup` fires after extensions load; `shutdown` fires before the window is torn down.

## Extension runtime internals

`ag::ExtensionManager` owns all active extensions. Each extension is an `Extension` object containing:

- A private `lua_State` created with `lua_newstate` and a custom allocator that caps total Lua memory at 16 MiB.
- An instruction counter reset to 5,000,000 before every protected call and decremented by a count hook every 10,000 instructions; exhausting it raises an error.
- Permission set parsed from the manifest, the parsed configuration table, registered command callbacks, event hook references, status item references, panel render references, and overlay rectangles.

Standard libraries opened: `base`, `table`, `string`, `math`, `utf8`, `coroutine`, and `os`; unsafe globals and `os` functions are then removed, `print` is replaced with a logger, and `require` is replaced with a loader that only reads Lua files inside the extension directory (canonical-path checked, cached per extension). `io`, `package`, and `debug` are never opened. Files larger than 4 MiB are rejected.

Every entry point (entry script, command, event handler, status item, panel render, module load, `config.lua`) runs through `protected_call`, which resets the instruction budget, calls `lua_pcall`, and converts errors into `last_error` plus a host log entry. Failures never propagate into C++.

Command invocation tracks nesting depth (maximum 8) to prevent recursive command loops. Command ids are namespaced as `<extension-id>.<command-id>`.

Manifests are plain Lua tables returned by `manifest.lua` (directory extensions) or the extension file (single-file extensions). For directory extensions the manifest is evaluated before the API is installed, so it cannot have side effects beyond constructing the table. Single-file extensions are fully executed before their returned manifest is validated; an invalid manifest leaves the extension inactive.

Extension state (`extensions.state`) and configuration (`extensions/<id>/config.lua`) live under the user config directory. State is written to a temporary file and renamed into place.

## Persistence

User data lives under the platform data directory (`~/.local/share/atomic-glance` on Linux):

| File | Contents |
| --- | --- |
| `bookmarks.tsv` | Per-document page bookmarks (`path`, page, title, timestamp) |
| `recent.txt` | Most recently opened documents, newest first |
| `settings.tsv` | Key/value settings such as `theme` |

All files use simple line-oriented formats written atomically where practical, tolerate missing or malformed entries, and cap their size (recent list length, bookmark counts).

## Concurrency and lifetime model

- **UI thread**: all GTK work, all `ExtensionManager` calls, and all `Document` metadata calls made by the UI.
- **Worker thread**: rendering, text extraction, search. It shares the `Document` through its mutex.
- **Worker → UI**: the worker callback captures a `weak_ptr<AsyncGate>` and the document generation. It allocates a small payload and calls `g_idle_add`; the idle handler checks that the gate is still alive and the generation still matches before calling into `AppWindow`, then frees the payload.
- **Window destruction**: `on_window_destroyed` emits `shutdown`, invalidates the gate, and deletes the window object. The destructor stops the worker, cancels timers, destroys dialogs, unloads extensions, clears textures, removes the CSS provider, and releases the document.
- **Document replacement**: `close_document()` bumps the generation, stops the worker, clears caches, and resets viewer state, so results from the previous document are ignored.

## CLI

`atomic-glance-cli` uses the core directly with a `HeadlessHost` implementing `ExtensionHost`. It supports:

- `info`, `outline`, `text`, `search`, `render` (PNG output via `png_writer`), and `benchmark`.
- `extensions` and `run-command`, giving extensions a fast headless test loop and making the runtime usable from scripts and CI.
- `install-extension` to copy an extension into the user extension root.

Because the CLI links the same `ag_core`, extension behavior, search semantics, and rendering limits are identical to the desktop application.

## Performance notes

- Opening a document reads metadata and page sizes once; page content is never parsed eagerly. `sample.pdf` opens in ~1.6 ms and `large.pdf` (150 pages) in ~1.8 ms.
- Rendering is on demand; the first page is available in ~8–9 ms at 1× scale, and cached pages are instant.
- Search and text extraction scale with page content and run off the UI thread, so typing in the find bar never blocks scrolling or painting.
- Layout recomputation is arithmetic only; scrolling changes two adjustment values and repaints only the canvas.
- The page canvas draws only visible pages and skips work for pages without cached textures or text.
- Benchmarks are reproducible with `atomic-glance-cli benchmark`; see the README for measured numbers.

## Testing strategy

`tests/core_tests.cpp` is a self-contained test binary (no external test framework) covering:

- Document loading, metadata, page sizes, outline, links, text extraction, password-protected and malformed files, and rendering limits.
- Search normalization, hit counts, and limits.
- LRU cache eviction and byte accounting.
- Worker ordering, deduplication, cancellation, cache reuse, and shutdown.
- Persistence round-trips for bookmarks, recent files, and settings.
- PNG output structure.
- Extension runtime: discovery, enable/disable persistence, manifest validation, commands, keybindings, events, config, modules, panels, status items, overlays, sandbox escape attempts, permission enforcement, instruction and memory limits, and nested command invocation.

UI flows are exercised interactively through the AT-SPI accessibility tree (actions, text entry, toggles) and screenshots: document open, zoom modes, sidebar tabs, search, bookmarks, dark mode, extension panels/overlays/status items, enable/disable, password retry, error handling, and focus mode.

## Cross-platform

- `platform_paths.cpp` is the only OS-specific core file: `APPDATA`/`LOCALAPPDATA` on Windows, `Library/Application Support` on macOS, XDG on Linux; executable directory via `GetModuleFileNameW`, `_NSGetExecutablePath`, or `/proc/self/exe`.
- The core uses the C++ standard library, Lua, zlib, FreeType, lcms2, and OpenSSL. The UI uses GTK4, which is available on Linux, macOS, and Windows.
- CMake selects `/W4` for MSVC and `-Wall -Wextra -Wpedantic` for GCC/Clang, and optionally builds the competitive benchmark harness with `AG_BUILD_BENCHMARKS=ON`.
