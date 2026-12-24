#!/usr/bin/env python3
"""Generate tests/fixtures/jpeg.pdf with baseline YCbCr and grayscale JPEG images."""

from io import BytesIO
from pathlib import Path

from PIL import Image, ImageDraw

OUT = Path(__file__).resolve().parent.parent / "tests/fixtures/jpeg.pdf"
objects: list[bytes] = []


def add(body: bytes) -> int:
    objects.append(body)
    return len(objects)


def ref(num: int) -> bytes:
    return f"{num} 0 R".encode()


# Color test image with smooth gradients and sharp edges (YCbCr 4:2:0 JPEG)
color = Image.new("RGB", (320, 240))
pixels = color.load()
for y in range(240):
    for x in range(320):
        pixels[x, y] = (int(x * 255 / 319), int(y * 255 / 239), int((x ^ y) & 255))
draw = ImageDraw.Draw(color)
draw.rectangle((40, 40, 140, 140), fill=(230, 40, 60))
draw.ellipse((180, 90, 280, 190), fill=(30, 200, 90))
color_buf = BytesIO()
color.save(color_buf, format="JPEG", quality=85, subsampling=2)
jpeg_color = color_buf.getvalue()

gray = Image.new("L", (160, 120))
gp = gray.load()
for y in range(120):
    for x in range(160):
        gp[x, y] = (x * 2 + y) % 256
gray_buf = BytesIO()
gray.save(gray_buf, format="JPEG", quality=90)
jpeg_gray = gray_buf.getvalue()


def image_obj(w: int, h: int, colorspace: bytes, raw: bytes) -> int:
    return add(b"<< /Type /XObject /Subtype /Image /Width " + str(w).encode() + b" /Height " + str(h).encode() +
               b" /ColorSpace " + colorspace + b" /BitsPerComponent 8 /Filter /DCTDecode /Length " +
               str(len(raw)).encode() + b">>\nstream\n" + raw + b"\nendstream")


img0 = image_obj(320, 240, b"/DeviceRGB", jpeg_color)
img1 = image_obj(160, 120, b"/DeviceGray", jpeg_gray)

c0 = b"q 1 0 0 1 100 300 cm /Im0 Do Q\n"
c1 = b"q 1 0 0 1 150 400 cm /Im1 Do Q\n"
content = [add(b"<< /Length " + str(len(c)).encode() + b">>\nstream\n" + c + b"\nendstream") for c in [c0, c1]]

page_ids = [add(b"") for _ in range(2)]
pages_id = add(b"")
catalog_id = add(b"")
for i, cid in enumerate(content):
    image_name = b"/Im0 " + ref(img0) if i == 0 else b"/Im1 " + ref(img1)
    objects[page_ids[i] - 1] = (b"<< /Type /Page /Parent " + ref(pages_id) +
                                b" /MediaBox [0 0 595 842] /Resources << /XObject << " + image_name +
                                b" >> >> /Contents " + ref(cid) + b" >>")
objects[pages_id - 1] = b"<< /Type /Pages /Kids [" + b" ".join(ref(p) for p in page_ids) + b"] /Count 2 >>"
objects[catalog_id - 1] = b"<< /Type /Catalog /Pages " + ref(pages_id) + b" >>"

out = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
offsets = [0]
for idx, body in enumerate(objects, 1):
    offsets.append(len(out))
    out += f"{idx} 0 obj\n".encode() + body + b"\nendobj\n"
xref_at = len(out)
out += f"xref\n0 {len(objects) + 1}\n0000000000 65535 f \n".encode()
for off in offsets[1:]:
    out += f"{off:010d} 00000 n \n".encode()
out += (f"trailer\n<< /Size {len(objects) + 1} /Root {catalog_id} 0 R >>\nstartxref\n{xref_at}\n%%EOF\n").encode()
OUT.write_bytes(out)
print(f"Wrote {OUT} ({len(out)} bytes, {len(objects)} objects)")
