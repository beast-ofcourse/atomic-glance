# Product

<!-- impeccable:product-schema 1 -->

> Explicit-brief assumptions: no interactive product interview was held for this autonomous redesign. Everything below is taken from the repository (README, source, docs, tests) and the user's brief. Items marked *assumption* were inferred to fill gaps and can be corrected by the owner.

## Platform

adaptive

Native desktop application for Linux, Windows, and macOS (one GTK 4 visual language across operating systems, adapting to light and dark scenes). The redesign surface is the desktop app shell; the headless CLI is out of scope.

## Stack

C++20, GTK 4.22, MuPDF 1.28, embedded Lua 5.4, zlib via CMake; no web runtime and no frontend framework.

## Users

- Primary: developers, researchers, students, and knowledge workers who read long technical PDFs every day and expect the reader to respond instantly. *Assumption:* they often work long sessions in mixed light, value keyboard command over mouse travel, and keep the document — not the application chrome — as the visual focus.
- Secondary: extension authors who write Lua commands, panels, overlays, and status items that appear inside the same shell.

## Product Purpose

Read PDFs at native speed with a quiet, keyboard-first interface. Success means a document opens in milliseconds, pages render progressively without blocking interactions, zoom and scroll stay anchored and smooth, and every feature is reachable from the keyboard or command palette without hunting.

## Positioning

A small, native C++20 reader built on MuPDF with a single background worker, bounded LRU caches, and a sandboxed Lua extension system — performance and extensibility without Electron or a bundled browser engine.

## Operating Context

- Local desktop reading of documents from a few pages to hundreds of pages, in light rooms and dark evening sessions; the UI must serve both themes with equal legibility.
- Keyboard-first flow: `Ctrl+O` open, `Ctrl+F` find, `Ctrl+K` commands, `F9` sidebar, `F11` fullscreen, zoom and bookmark shortcuts, plus extension keybindings.
- Extension UI (panels, status items, page overlays, notifications, log) renders inside the same native shell and must match its visual vocabulary.
- No network dependency; documents and bookmarks persist locally under the user config/data directories.

## Capabilities and Constraints

- Confirmed capabilities: fast load and asynchronous render, continuous virtualized scrolling, fit-width / fit-page / actual-size / incremental zoom, text selection and copy, incremental search with hit navigation, bookmarks, outline tree, page thumbnails, internal and external links, light/dark/system themes, password-protected documents, command palette, drag and drop, Lua extensions (commands, keybindings, events, status items, panels, overlays, notifications, config), and the headless CLI.
- Confirmed constraints: C++20; GTK 4.10+ (developed on 4.22); MuPDF 1.28 behind an RAII wrapper; Lua extensions run in per-extension sandboxed states (memory cap, instruction budget, no io/package/debug, permission-gated clipboard/open); MuPDF calls must not cross C++ objects across `longjmp`.
- Performance facts from the repository benchmarks (1920×1080, Linux, Release): 14-page sample opens in 1.61 ms, renders all pages in 76 ms, searches in 12.5 ms; 150-page document renders all pages in 888 ms.
- Undecided facts: no custom brand font, logo, or marketing copy is established; no localization beyond English exists; no touch/tablet layout is specified.

## Brand Commitments

- Name: **Atomic Glance**; version string `Atomic Glance 0.1.1` (from CMake project version metadata).
- Tagline in the welcome view: "Fast, keyboard-first PDF reading with Lua extensions".
- Bundled example extensions (`hello`, `page-metrics`, `reading-mode`) keep their names and behaviour.
- No logo asset, icon set, or colour commitment exists beyond what the redesign establishes.

## Evidence on Hand

- `README.md`: feature list, shortcuts table, build and CLI instructions, benchmark table.
- `tests/fixtures/sample.pdf` (14 pages) and `tests/fixtures/large.pdf` (150 pages) as synthetic test documents.
- `tests/core_tests.cpp` core test suite (`ctest`, 2/2 passing).
- `docs/extensions.md` and `docs/architecture.md`.
- `extensions/` bundled Lua examples.
- Absent: testimonials, marketing claims, user photos, custom imagery, brand guidelines.

## Product Principles

1. **The document is the subject.** Chrome stays quiet and predictable so pages, text selection, and search results dominate attention.
2. **Instant response beats ceremony.** No blocking animation, no spinners over content, no layout that shifts under the reader.
3. **Keyboard-first, pointer-friendly.** Every action has a shortcut or palette entry, and every control keeps a visible focus state.
4. **One vocabulary everywhere.** Built-in controls and extension-rendered UI share the same type scale, radii, spacing, and state colours.
5. **Additive extension surface.** Extensions can add commands, panels, overlays, status items, and notifications without breaking or restyling the core shell.

## Accessibility & Inclusion

- Full keyboard reachability with visible focus indicators on buttons, entries, list rows, switches, and the palette.
- Text contrast target ≥ 4.5:1 on every text surface in both themes; icon-only buttons carry tooltips and accessible labels.
- Type scale expressed in `em` so the interface follows the user's desktop text-scaling preference; tabular numerals for page counts and zoom.
- Light and dark themes are designed together with equal hierarchy, not inverted afterthoughts.
