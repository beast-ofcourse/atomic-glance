# PDF Engine Architecture

Atomic Glance uses an independently engineered PDF engine in `src/pdf/` (`ag::pdf`, ~6.6k lines of C++20). It is not a wrapper around MuPDF, PDFium, Poppler, or any other PDF engine. External libraries are used only for general-purpose primitives: zlib (Flate), FreeType (glyph outline loading and bitmap rasterization), lcms2 (ICC profile transforms), and OpenSSL `libcrypto` (MD5/SHA/AES/RC4 primitives).

## Layering and public API

```
UI (GTK4) / CLI ──► ag::Document (src/core/document.cpp)
                        │  thin Pimpl adapter, stable value types
                        ▼
                    ag::pdf::Engine (src/pdf/engine.hpp)
                        │  open/unlock, info, page_size, outline, links,
                        │  page_text, render_page, resolve_internal_link
                        ▼
             ┌──────────┴───────────┐
             ▼                      ▼
        File / parser          RenderCache + render_page / page_text
             │                      │
   Object, Lexer, Filters      PageRenderer, Font, ColorSpace,
   Crypto, xref/objstm         ImageData, Canvas / rasterizer
```

`ag::Document` and `ag::pdf::Engine` are the only interfaces the viewer and CLI depend on. Page dictionaries, content operators, FreeType faces, and raster buffers never cross this boundary. `Engine` owns a `std::shared_ptr<File>` and a `RenderCache`; it is safe for concurrent rendering and text extraction from multiple threads.

## Module responsibilities

| Module | Responsibility |
| --- | --- |
| `object.*`, `lexer.*` | PDF value types (null/bool/int/real/name/string/array/dict/ref/stream), tokenizer, indirect object parser, length resolution |
| `file.*` | Xref tables and streams, hybrid/repaired xref recovery, object streams (`/ObjStm`), encryption/authentication, lazy page tree, inherited page attributes, metadata, outlines, labels, named destinations, links, stream decode caching |
| `filters.*` | ASCII85, ASCIIHex, RunLength, LZW, Flate (zlib) and PNG/TIFF predictors; detects image codecs (DCT/JPX/CCITT/JBIG2) without claiming to decode them |
| `crypto.*` | Standard security handler R2–R6, RC4 (V1–V4), AES-128/AES-256 (V4/V5), key derivation, owner/user password verification, per-object key computation |
| `content_lexer.*`, `render.cpp` | Content-stream tokenizer and interpreter: graphics state stack, path construction/painting/clipping, text objects and positioning, XObjects/forms/inline images, resource lookup, marked content, text extraction with line grouping and character bounds |
| `font.*` | Type1/TrueType/Type0/CID font dictionaries, descendant fonts, `/Widths`, `/FontDescriptor`, `/ToUnicode` CMaps, WinAnsi/MacRoman encodings, base-14 fallback via system Liberation fonts, FreeType glyph index and bitmap caches |
| `colorspace.*` | DeviceGray/RGB/CMYK, Indexed, Separation, DeviceN, ICCBased (lcms2), Lab, Pattern; PDF functions (type 2 exponential interpolation, type 0 sampled) |
| `image.*` | Image XObject and imagemask decoding, bit depths 1/2/4/8, decode arrays, ICC/Device/Indexed conversion, `/SMask` application, fast RGB/Gray 8-bit path |
| `jpeg.cpp` | Native baseline/extended sequential JPEG decoder (SOF0/SOF1): Huffman/DC/AC, restart markers, 4:4:4/4:2:2/4:2:0, YCbCr/Gray/RGB/CMYK |
| `shading.*` | Axial (type 2) and radial (type 3) shading evaluation, stitched/type 0/2 functions, LUT-accelerated spans |
| `raster.*` | RGBA8 `Canvas`, 8× vertical-supersampled scan conversion for fills/clips, stroke expansion with caps/joins/dashes, integer coverage glyph-mask blending, axis-aligned integer bilinear image resampling, blend modes and alpha |
| `engine.*` | Stable facade and shared `RenderCache` (fonts keyed by font object number, decoded images keyed by stream object number) |

## Parsing strategy

- `File::open` memory-maps the file read-only on POSIX (falling back to a buffered read on Windows), parses xref sections/trailer, authenticates if encrypted, and builds document metadata plus a lightweight page reference list. Individual `PageRecord`s (inherited `MediaBox`/`CropBox`/`Rotate`/`Resources`, dimensions) are materialized on first access.
- Object access is lazy and cached behind a recursive mutex. Decoded non-image streams are cached as immutable shared byte vectors. Stream lengths are resolved from indirect `/Length` objects when needed.
- Content streams are decoded per render/text pass; decoded fonts and images live in `RenderCache` for the lifetime of the `Engine`, so a 150-page document with identical embedded fonts loads and rasterizes each glyph mask once.

## Rendering pipeline

1. `compute_target_size` derives the output dimensions from page size, scale, and pixel cap; the same helper is used for cache keys.
2. `Canvas` allocates a recycled pixel buffer (`ag::PixelBufferPool`, 256 MiB cap) filled with white.
3. `page_device_matrix` maps PDF user space (including `/Rotate` and `/CropBox` origin) to top-left device pixels. Stretch factors `target.width / page.width` and `target.height / page.height` match the reference renderer.
4. `PageRenderer::interpret` walks content tokens. Text runs compute glyph-to-device matrices; `Font::rasterize_glyph` renders FreeType coverages at a 1000-unit em with a quantized 16.16 transform and 1/8-pixel subpixel origin, cached per `(glyph, matrix, subpixel)` in a bounded per-font map. `Canvas::draw_mask` blends coverage into RGBA.
5. Vector fills use axis-aligned rectangle fast paths or an 8-sample vertical scan converter with analytic horizontal coverage; strokes are expanded into polygons before filling.
6. Images are decoded to RGBA once and resampled with an axis-aligned integer bilinear fast path or the general affine path.

## Threading and memory

- `ag::DocumentWorker` runs a priority-ordered thread pool (`clamp(hardware_concurrency / 2, 1, 4)` by default). Visible pages outrank thumbnails, text, and search; pending requests for the same page/kind are deduplicated.
- `ag::LruCache` is thread-safe and byte-budgeted (192 MiB rendered pages, 32 MiB extracted text). `PixelBufferPool` recycles evicted 2–8 MiB render buffers to avoid repeated anonymous page faults.
- `File` protects object/xref/page caches with a recursive mutex; `Font` protects FreeType face state and glyph caches with its own mutex; `RenderCache` protects its font/image maps with a mutex. All mutable state is shared safely across worker threads.

## Implementation status

| Area | Status |
| --- | --- |
| Xref tables, xref streams, object streams, incremental updates, basic xref repair | Implemented |
| Filters: Flate, ASCII85, ASCIIHex, RunLength, LZW, PNG/TIFF predictors | Implemented |
| Encryption: R2–R4 RC4, R4 AES-128, R5/R6 AES-256, empty/user/owner passwords | Implemented |
| Graphics state, paths, fills, strokes, clips (`W`/`W*`), dashes, blend modes, alpha, inline images, Form XObjects, transparency groups | Implemented |
| Shadings: axial (type 2), radial (type 3), type 0/2/3 functions and stitching | Implemented |
| Patterns: colored/uncolored tiling (type 1) and shading (type 2) | Implemented |
| Soft-mask ExtGState (`/S /Alpha`, `/S /Luminosity`, Form `/G`), annotation appearance streams (`/AP /N`) | Implemented |
| Baseline/extended sequential JPEG (`DCTDecode`, SOF0/SOF1, YCbCr/Gray/CMYK, subsampling, restart markers) | Implemented (native decoder) |
| Text extraction, Unicode/ToUnicode, CID fonts, embedded TrueType/Type1 fallback, glyph caching | Implemented |
| Color spaces: Device, Indexed, Separation, DeviceN, ICCBased (lcms2), Lab, Pattern dicts; Type 0/2 functions | Implemented |
| Image masks, `/SMask`, 1/2/4/8-bit images, fast RGB/Gray decode and resampling | Implemented |
| Outlines, links, named destinations, page labels, metadata | Implemented |
| Mesh shadings (types 4–7), Type 3 glyph procedures, isolated transparency group color-space conversion, non-appearance annotation editing | Not implemented |
| Progressive JPEG (SOF2), lossless JPEG (SOF3), JPXDecode, CCITTFaxDecode, JBIG2Decode | Not implemented (detected and reported as unsupported) |
| AcroForm field appearance generation, JavaScript, XFA | Not implemented |

## Security and robustness

- Decoded filter output is capped at 512 MiB; image/JPEG dimensions are capped at 65,536 per side; JPEG component planes are capped at 64 MiB; recursion depth is bounded for page trees, forms, patterns, functions, and destinations.
- Malformed xrefs fall back to a scanned repair pass; malformed objects and streams return errors rather than aborting the process.
- Deterministic mutation fuzzing (120 cases over `mixed.pdf`) and reference-image regression comparisons are part of `atomic-glance-tests`.

## Dependencies and licensing

| Library | Purpose | License |
| --- | --- | --- |
| zlib | FlateDecode | Zlib |
| FreeType 2 | Glyph outline/bitmap rasterization | FreeType / GPLv2 dual |
| lcms2 | ICC color transforms | MIT |
| OpenSSL `libcrypto` | MD5/SHA/AES cryptographic primitives | Apache-2.0 |
| Lua 5.4 | Sandboxed extensions | MIT |
| GTK4 | Desktop UI | LGPL-2.1+ |

Project code is MIT licensed (see `LICENSE`). No third-party PDF engine is linked or vendored. MuPDF headers are used only by the optional, out-of-tree competitive benchmark harness (`AG_BUILD_BENCHMARKS=ON`).
