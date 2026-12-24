# Changelog

All notable changes to Atomic Glance are documented in this file. The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Desktop integration in the installers: Linux installs a `.desktop` launcher entry and application icon; Windows creates a Start Menu shortcut. Uninstall removes them.

## [0.1.1] - 2026-12-24

### Fixed

- Linux release binaries now link Lua statically when the static archive is available, removing the runtime `liblua5.4.so.0` dependency that caused the one-line installer to fail on distributions with a differently named Lua shared library.

## [0.1.0] - 2026-12-24

### Added

- Independently engineered C++20 PDF engine (`ag::pdf`) replacing MuPDF completely:
  - Lazy memory-mapped parsing, xref tables/streams, object streams, incremental updates, xref repair.
  - Filters: Flate, ASCII85, ASCIIHex, RunLength, LZW, PNG/TIFF predictors; native baseline/extended sequential JPEG (`DCTDecode`).
  - Encryption: R2–R6, RC4, AES-128/AES-256, user/owner password flows; native MD5 key derivation.
  - Graphics state, paths, fills, strokes, clips (`W`/`W*`), dashes, blend modes, alpha, soft-mask ExtGState (`/Alpha`, `/Luminosity`), transparency groups.
  - Axial/radial shadings, tiling and shading patterns, Form XObjects, inline images, annotation appearance streams.
  - Color spaces: DeviceGray/RGB/CMYK, Indexed, Separation, DeviceN, ICCBased (lcms2), Lab; Type 0/2/3 functions.
  - FreeType glyph bitmap caching with subpixel positioning, CID/ToUnicode text extraction, base-14 fallback.
  - Thread-safe cross-page font/image cache, recycled pixel buffers, priority-ordered parallel render worker pool.
- Stable `ag::pdf::Engine` / `ag::Document` API decoupling the GTK4 UI and CLI from engine internals.
- Headless CLI (`info`, `render`, `text`, `search`, `outline`, `benchmark`, `extensions`).
- Sandboxed Lua extension runtime, GTK4 UI with light/dark themes, search, bookmarks, thumbnails, command palette.
- Reference-image regression suite (18 MuPDF parity cases) and deterministic fuzz tests.
- Competitive benchmark harness (`engine-bench`) and performance/architecture documentation.
- Cross-platform CI, reproducible release packaging, self-contained Windows archives, checksum-verified installers, and clean uninstall support.

### Known limitations

- JPXDecode, CCITTFaxDecode, JBIG2Decode, progressive JPEG, mesh shadings, Type 3 glyph procedures, AcroForm/JavaScript/XFA are not implemented.
- No GPU rasterization path; rendering is CPU-based.

[Unreleased]: https://github.com/beast-ofcourse/atomic-glance/compare/v0.1.1...HEAD
[0.1.1]: https://github.com/beast-ofcourse/atomic-glance/releases/tag/v0.1.1
[0.1.0]: https://github.com/beast-ofcourse/atomic-glance/releases/tag/v0.1.0
