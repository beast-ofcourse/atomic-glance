#!/usr/bin/env python3
"""Generates the PDF fixtures used by tests and benchmarks."""

from __future__ import annotations

import io
import os
import sys
from pathlib import Path

from PIL import Image, ImageDraw
from reportlab.lib import colors, pdfencrypt
from reportlab.lib.pagesizes import A4, landscape
from reportlab.lib.units import mm
from reportlab.lib.utils import ImageReader
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas

ROOT = Path(__file__).resolve().parent.parent
FIXTURES = ROOT / "tests" / "fixtures"
FONT_DIR = Path("/usr/share/fonts/liberation-sans-fonts")
SERIF_DIR = Path("/usr/share/fonts/liberation-serif-fonts")


def register_fonts() -> None:
    if (FONT_DIR / "LiberationSans-Regular.ttf").exists():
        pdfmetrics.registerFont(TTFont("Sans", str(FONT_DIR / "LiberationSans-Regular.ttf")))
        pdfmetrics.registerFont(TTFont("Sans-Bold", str(FONT_DIR / "LiberationSans-Bold.ttf")))
        pdfmetrics.registerFont(TTFont("Sans-Italic", str(FONT_DIR / "LiberationSans-Italic.ttf")))
    else:
        pdfmetrics.registerFont(TTFont("Sans", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"))
        pdfmetrics.registerFont(TTFont("Sans-Bold", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"))
        pdfmetrics.registerFont(TTFont("Sans-Italic", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Oblique.ttf"))
    if (SERIF_DIR / "LiberationSerif-Regular.ttf").exists():
        pdfmetrics.registerFont(TTFont("Serif", str(SERIF_DIR / "LiberationSerif-Regular.ttf")))
        pdfmetrics.registerFont(TTFont("Serif-Bold", str(SERIF_DIR / "LiberationSerif-Bold.ttf")))
    else:
        pdfmetrics.registerFont(TTFont("Serif", "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf"))
        pdfmetrics.registerFont(TTFont("Serif-Bold", "/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf"))


def gradient_image(width: int = 640, height: int = 360) -> ImageReader:
    image = Image.new("RGB", (width, height))
    pixels = image.load()
    for y in range(height):
        for x in range(width):
            t = x / (width - 1)
            s = y / (height - 1)
            pixels[x, y] = (
                int(24 + 60 * t),
                int(30 + 110 * (1 - s)),
                int(70 + 140 * t * (1 - s * 0.6)),
            )
    draw = ImageDraw.Draw(image)
    draw.ellipse((60, 60, 300, 300), outline=(120, 220, 255), width=6)
    draw.ellipse((180, 40, 520, 320), outline=(255, 190, 90), width=4)
    draw.line((40, 310, 600, 50), fill=(240, 240, 255), width=3)
    buffer = io.BytesIO()
    image.save(buffer, format="PNG")
    buffer.seek(0)
    return ImageReader(buffer)


CHAPTERS = [
    ("Rendering at the speed of thought", "Atomic Glance renders each visible page on demand, caches the result, and keeps the interface responsive while the worker thread does the heavy lifting."),
    ("Continuous scrolling", "Scrolling is smooth because page layout is computed once per zoom level. Visible pages are drawn from cached textures and neighbouring pages are prefetched."),
    ("Search that keeps up", "Press Ctrl+F and type a phrase. The search worker scans every page, ignores letter case, collapses whitespace, and reports snippets with highlighted rectangles."),
    ("Text selection", "Drag across a page to select text. The selected range is copied with Ctrl+C. Double-click selects a word; the status bar shows the active page."),
    ("Lua extensions", "Extensions live in their own sandbox. Each one has a private Lua state, a memory cap, and an instruction budget so a buggy script cannot freeze the viewer."),
    ("Commands and keybindings", "An extension registers commands and optional keybindings. Every command appears in the command palette and can invoke other commands or drive the view."),
    ("Events and workflows", "Event hooks receive document_opened, page_changed, selection_changed, and theme_changed. A workflow can react to those events and update panels or overlays."),
    ("Dark mode and focus", "A distraction-free layout hides everything except the document. Toggle the sidebar, switch themes, or enter focus mode with the keyboard."),
    ("Bookmarks and outlines", "PDF outlines are flattened into a navigable tree. Personal bookmarks are stored per document and can be added or removed at any time."),
    ("Thumbnails and navigation", "The thumbnail sidebar renders pages lazily as they scroll into view. Click a thumbnail, an outline entry, or a bookmark to jump straight to that page."),
]

FILLER = (
    "The quick brown fox jumps over the lazy dog. Pack my box with five dozen liquor jugs. "
    "How vexingly quick daft zebras jump! Sphinx of black quartz, judge my vow. "
    "Performance is a feature: measure first, keep the hot path small, and let the GPU composite what the CPU prepared."
)


def wrap_text(c: canvas.Canvas, text: str, font: str, size: float, x: float, y: float, max_width: float, leading: float) -> float:
    words = text.split()
    line = ""
    c.setFont(font, size)
    for word in words:
        candidate = word if not line else line + " " + word
        if pdfmetrics.stringWidth(candidate, font, size) > max_width and line:
            c.drawString(x, y, line)
            y -= leading
            line = word
        else:
            line = candidate
    if line:
        c.drawString(x, y, line)
        y -= leading
    return y


def make_sample(path: Path) -> None:
    c = canvas.Canvas(str(path), pagesize=A4, pageCompression=1)
    c.setTitle("Atomic Glance Sample")
    c.setAuthor("Atomic Glance")
    c.setSubject("A demonstration document for the Atomic Glance PDF viewer")
    width, height = A4
    margin = 22 * mm

    # Cover
    c.setFillColor(colors.HexColor("#101827"))
    c.rect(0, 0, width, height, fill=1, stroke=0)
    c.setFillColor(colors.HexColor("#7dd3fc"))
    c.setFont("Sans-Bold", 46)
    c.drawString(margin, height - 95 * mm, "Atomic Glance")
    c.setFillColor(colors.HexColor("#e5e7eb"))
    c.setFont("Serif", 18)
    c.drawString(margin, height - 112 * mm, "A fast, keyboard-first PDF reader")
    c.setFillColor(colors.HexColor("#94a3b8"))
    c.setFont("Sans", 11)
    c.drawString(margin, height - 124 * mm, "Sample document · 14 pages · Generated for tests and benchmarks")
    c.drawImage(gradient_image(), margin, 60 * mm, width=width - 2 * margin, height=72 * mm, mask=None)
    c.bookmarkPage("cover")
    c.addOutlineEntry("Cover", "cover", level=0)
    c.showPage()

    # Contents
    c.setFillColor(colors.HexColor("#111827"))
    c.setFont("Sans-Bold", 26)
    c.drawString(margin, height - 32 * mm, "Contents")
    c.setFont("Sans", 12)
    y = height - 48 * mm
    toc_entries = [("Cover", 1, "cover"), ("Contents", 2, "contents")]
    for index in range(len(CHAPTERS)):
        toc_entries.append((f"Chapter {index + 1}: {CHAPTERS[index][0]}", 3 + index, f"ch{index + 1}"))
    toc_entries.append(("Appendix: Keyboard shortcuts", 13, "appendix"))
    for title, page, key in toc_entries:
        c.setFillColor(colors.HexColor("#1d4ed8"))
        c.drawString(margin, y, title)
        c.linkAbsolute(title, key, (margin, y - 3, margin + 380, y + 14))
        c.setFillColor(colors.HexColor("#111827"))
        c.drawRightString(width - margin, y, str(page))
        c.setStrokeColor(colors.HexColor("#e5e7eb"))
        c.setLineWidth(0.5)
        c.line(margin, y - 5, width - margin, y - 5)
        y -= 10 * mm
    c.setFont("Sans-Italic", 10)
    c.setFillColor(colors.HexColor("#6b7280"))
    c.drawString(margin, 30 * mm, "Click any entry to jump to that chapter. External link: example.com")
    c.linkURL("https://example.com", (margin, 28 * mm, margin + 150, 36 * mm), relative=0)
    c.bookmarkPage("contents")
    c.addOutlineEntry("Contents", "contents", level=0)
    c.showPage()

    # Chapters
    for index, (title, paragraph) in enumerate(CHAPTERS):
        page_key = f"ch{index + 1}"
        c.bookmarkPage(page_key)
        c.addOutlineEntry(f"Chapter {index + 1}: {title}", page_key, level=0)
        if index in (0, 4):
            c.bookmarkPage(f"{page_key}-sec")
            c.addOutlineEntry("How it works", f"{page_key}-sec", level=1)

        c.setFillColor(colors.HexColor("#111827"))
        c.setFont("Sans-Bold", 24)
        c.drawString(margin, height - 32 * mm, f"Chapter {index + 1}")
        c.setFont("Sans-Bold", 17)
        c.drawString(margin, height - 43 * mm, title)

        c.setFillColor(colors.HexColor("#374151"))
        y = height - 60 * mm
        y = wrap_text(c, paragraph, "Serif", 11.5, margin, y, width - 2 * margin, 17)
        y -= 6 * mm
        y = wrap_text(c, FILLER, "Serif", 11.5, margin, y, width - 2 * margin, 17)
        y -= 8 * mm

        if index == 0:
            c.setFillColor(colors.HexColor("#f3f4f6"))
            c.roundRect(margin, y - 30 * mm, width - 2 * margin, 30 * mm, 4 * mm, fill=1, stroke=0)
            c.setFillColor(colors.HexColor("#1f2937"))
            c.setFont("Sans-Bold", 12)
            c.drawString(margin + 6 * mm, y - 9 * mm, "Design goals")
            c.setFont("Sans", 10.5)
            c.drawString(margin + 6 * mm, y - 17 * mm, "• Instant open, smooth zoom, and zero jank while scrolling.")
            c.drawString(margin + 6 * mm, y - 24 * mm, "• Clean C++ core with a sandboxed Lua extension layer.")
            y -= 40 * mm
        elif index == 1:
            c.drawImage(gradient_image(520, 240), margin, y - 56 * mm, width=width - 2 * margin, height=56 * mm)
            y -= 66 * mm
        elif index == 4:
            c.setFont("Sans-Bold", 13)
            c.drawString(margin, y, "How it works")
            y -= 7 * mm
            y = wrap_text(
                c,
                "Each extension receives its own Lua state. The host exposes a narrow API for commands, events, panels, overlays, configuration, and view control. There is no io, no os.execute, no package loader, and no debug library.",
                "Serif", 11.5, margin, y, width - 2 * margin, 17,
            )
            y -= 4 * mm
        elif index == 6:
            c.setFont("Sans-Bold", 13)
            c.drawString(margin, y, "Unicode check: naïve café — résumé — Ελληνικά — Кириллица")
            y -= 10 * mm
        elif index == 8:
            c.setFillColor(colors.HexColor("#fef3c7"))
            c.rect(margin, y - 22 * mm, width - 2 * margin, 22 * mm, fill=1, stroke=0)
            c.setFillColor(colors.HexColor("#78350f"))
            c.setFont("Sans", 11)
            c.drawString(margin + 5 * mm, y - 9 * mm, "Tip: press Ctrl+D to bookmark this page, then find it in the Bookmarks tab.")
            c.drawString(margin + 5 * mm, y - 16 * mm, "Search for 'lazy dog' to see hits across multiple pages.")
            y -= 32 * mm

        # Decorative table
        c.setStrokeColor(colors.HexColor("#d1d5db"))
        c.setLineWidth(0.6)
        c.line(margin, y + 2 * mm, width - margin, y + 2 * mm)
        c.setFont("Sans", 9.5)
        c.setFillColor(colors.HexColor("#6b7280"))
        c.drawString(margin, y - 3 * mm, f"Atomic Glance Sample · Chapter {index + 1} · page {index + 3}")
        c.drawRightString(width - margin, y - 3 * mm, "atomic-glance")
        c.showPage()

    # Appendix
    c.bookmarkPage("appendix")
    c.addOutlineEntry("Appendix: Keyboard shortcuts", "appendix", level=0)
    c.setFillColor(colors.HexColor("#111827"))
    c.setFont("Sans-Bold", 24)
    c.drawString(margin, height - 32 * mm, "Appendix")
    c.setFont("Sans-Bold", 16)
    c.drawString(margin, height - 43 * mm, "Keyboard shortcuts")
    shortcuts = [
        ("Ctrl+O", "Open a PDF"), ("Ctrl+W", "Close document"), ("Ctrl+F", "Find in document"),
        ("Ctrl+P / Ctrl+K", "Command palette"), ("Ctrl+B", "Toggle sidebar"), ("Ctrl+D", "Add bookmark"),
        ("Ctrl+Shift+D", "Toggle dark mode"), ("F9", "Focus mode"), ("F11", "Fullscreen"),
        ("Ctrl++ / Ctrl+-", "Zoom in / out"), ("Ctrl+0", "Actual size"), ("Ctrl+1 / Ctrl+2", "Fit page / fit width"),
        ("PageDown / PageUp", "Next / previous page"), ("Ctrl+C", "Copy selection"), ("n / N", "Next / previous search hit"),
    ]
    y = height - 58 * mm
    c.setFont("Sans", 11)
    for key, action in shortcuts:
        c.setFillColor(colors.HexColor("#1d4ed8"))
        c.setFont("Sans-Bold", 10.5)
        c.drawString(margin, y, key)
        c.setFillColor(colors.HexColor("#374151"))
        c.setFont("Sans", 11)
        c.drawString(margin + 55 * mm, y, action)
        c.setStrokeColor(colors.HexColor("#f3f4f6"))
        c.line(margin, y - 3 * mm, width - margin, y - 3 * mm)
        y -= 8.5 * mm
    c.showPage()

    # Back cover
    c.setFillColor(colors.HexColor("#101827"))
    c.rect(0, 0, width, height, fill=1, stroke=0)
    c.setFillColor(colors.HexColor("#e5e7eb"))
    c.setFont("Sans-Bold", 28)
    c.drawCentredString(width / 2, height / 2 + 10 * mm, "The end.")
    c.setFillColor(colors.HexColor("#94a3b8"))
    c.setFont("Serif", 13)
    c.drawCentredString(width / 2, height / 2 - 2 * mm, "Fast, focused, and extensible.")
    c.showPage()
    c.save()


def make_large(path: Path, pages: int = 150) -> None:
    c = canvas.Canvas(str(path), pagesize=A4, pageCompression=1)
    c.setTitle("Atomic Glance Benchmark Document")
    width, height = A4
    margin = 20 * mm
    for index in range(pages):
        c.setFont("Sans-Bold", 18)
        c.setFillColor(colors.HexColor("#111827"))
        c.drawString(margin, height - 28 * mm, f"Benchmark page {index + 1} of {pages}")
        c.setFont("Serif", 10.5)
        c.setFillColor(colors.HexColor("#374151"))
        y = height - 42 * mm
        for row in range(34):
            line = f"Row {row + 1:02d}: " + FILLER
            c.drawString(margin, y, line[:118])
            y -= 6.2 * mm
        c.setFont("Sans", 9)
        c.setFillColor(colors.HexColor("#6b7280"))
        c.drawString(margin, 16 * mm, f"Atomic Glance benchmark fixture · page {index + 1}")
        if index % 10 == 0:
            c.bookmarkPage(f"bp{index}")
            c.addOutlineEntry(f"Section {index // 10 + 1}", f"bp{index}", level=0)
        c.showPage()
    c.save()


def make_encrypted(path: Path) -> None:
    encryption = pdfencrypt.StandardEncryption("glance", ownerPassword="atomic-owner", strength=128,
                                               canPrint=1, canModify=0, canCopy=1, canAnnotate=0)
    c = canvas.Canvas(str(path), pagesize=A4, encrypt=encryption, pageCompression=1)
    c.setTitle("Encrypted Sample")
    c.setAuthor("Atomic Glance")
    width, height = A4
    for page in range(3):
        c.setFont("Helvetica-Bold", 22)
        c.drawString(72, height - 90, f"Encrypted page {page + 1}")
        c.setFont("Helvetica", 12)
        c.drawString(72, height - 120, "The password is 'glance'. Search for 'secret' on this page.")
        c.drawString(72, height - 140, "This secret document verifies password handling and search.")
        c.showPage()
    c.save()


def make_mixed_sizes(path: Path) -> None:
    c = canvas.Canvas(str(path), pageCompression=1)
    sizes = [("Portrait", A4), ("Landscape", landscape(A4)), ("Small page", (320, 480))]
    for index, (label, size) in enumerate(sizes):
        c.setPageSize(size)
        w, h = size
        c.setFillColor(colors.HexColor("#f8fafc"))
        c.rect(0, 0, w, h, fill=1, stroke=0)
        c.setFillColor(colors.HexColor("#111827"))
        c.setFont("Helvetica-Bold", 22)
        c.drawString(36, h - 60, f"{label} — page {index + 1}")
        c.setFont("Helvetica", 12)
        c.drawString(36, h - 86, "This document mixes page sizes to exercise the layout engine.")
        c.showPage()
    c.save()


def main() -> int:
    register_fonts()
    FIXTURES.mkdir(parents=True, exist_ok=True)
    make_sample(FIXTURES / "sample.pdf")
    make_large(FIXTURES / "large.pdf", 150)
    make_encrypted(FIXTURES / "encrypted.pdf")
    make_mixed_sizes(FIXTURES / "mixed.pdf")
    (FIXTURES / "broken.pdf").write_bytes(b"this is not a pdf file\n")
    for item in sorted(FIXTURES.glob("*.pdf")):
        print(f"{item.name}: {item.stat().st_size} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
