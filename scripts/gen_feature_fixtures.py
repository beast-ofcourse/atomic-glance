#!/usr/bin/env python3
"""Generate tests/fixtures/features.pdf exercising shadings, patterns, soft masks,
transparency groups, and annotation appearances."""

from pathlib import Path
import zlib

OUT = Path(__file__).resolve().parent.parent / "tests/fixtures/features.pdf"
objects: list[bytes] = []


def add(body: bytes) -> int:
    objects.append(body)
    return len(objects)


def ref(num: int) -> bytes:
    return f"{num} 0 R".encode()


def arr(values) -> bytes:
    return ("[" + " ".join(str(v) for v in values) + "]").encode()


def stream_obj(extra: bytes, data: bytes) -> int:
    compressed = zlib.compress(data)
    return add(extra + b"/Filter /FlateDecode " + f"/Length {len(compressed)}>>\nstream\n".encode() + compressed + b"\nendstream")


# 1: Shading functions and shadings
axial_fn = add(b"<< /FunctionType 2 /Domain [0 1] /C0 [0.9 0.15 0.1] /C1 [0.1 0.25 0.9] /N 1 >>")
radial_fn = add(b"<< /FunctionType 2 /Domain [0 1] /C0 [1 0.85 0.1] /C1 [0.1 0.6 0.3] /N 1 >>")
axial_sh = add(b"<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [50 400 545 400] /Extend [true true] /Function " +
               ref(axial_fn) + b" >>")
radial_sh = add(b"<< /ShadingType 3 /ColorSpace /DeviceRGB /Coords [300 300 10 300 300 140] /Extend [true false] "
                b"/Function " + ref(radial_fn) + b" >>")

# 2: Tiling pattern stream (50x50 tile)
tile_content = b"0.1 0.2 0.35 rg 0 0 50 50 re f 0.95 0.65 0.15 rg 0 0 25 50 re f\n"
tile = stream_obj(b"<< /Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox " + arr([0, 0, 50, 50]) +
                  b" /XStep 50 /YStep 50 /Resources << >> ", tile_content)

# 3: Soft mask form (/S /Alpha) with 16 alpha bands from 1/16 to 16/16
alpha_gs_ids = [add(f"<< /Type /ExtGState /ca {k/16:.4f} /CA {k/16:.4f} >>".encode()) for k in range(1, 17)]
band_resources = b"<< /ExtGState << " + b" ".join(f"/A{k} ".encode() + ref(gid) for k, gid in enumerate(alpha_gs_ids, 1)) + b" >> >>"
band_content = b"".join(f"{k/16:.5f} g {50 + (k-1)*495/16:.5f} 400 {495/16:.5f} 350 re f\n".encode() for k in range(1, 17))
mask_form = stream_obj(b"<< /Type /XObject /Subtype /Form /BBox [50 400 545 750] /Resources " + band_resources + b" ",
                       band_content)
softmask_gs = add(b"<< /Type /ExtGState /SMask << /S /Luminosity /G " + ref(mask_form) + b" >> >>")
half_alpha_gs = add(b"<< /Type /ExtGState /ca 0.5 /CA 0.5 >>")

# 4: Transparency group Form XObject
group_content = (b"/GS0 gs 0.9 0.1 0.2 rg 0 0 100 100 re f "
                 b"0.1 0.2 0.9 rg 40 0 100 100 re f\n")
group_form = stream_obj(b"<< /Type /XObject /Subtype /Form /BBox " + arr([0, 0, 140, 100]) +
                        b" /Group << /S /Transparency /CS /DeviceRGB >> "
                        b"/Resources << /ExtGState << /GS0 " + ref(half_alpha_gs) + b" >> >> ", group_content)

# 5: Annotation appearance stream
annot_ap = stream_obj(b"<< /Type /XObject /Subtype /Form /BBox " + arr([0, 0, 100, 100]) +
                      b" /Resources << >> ",
                      b"0.1 0.6 0.2 rg 0 0 100 100 re f 1 0.9 0.1 rg 15 15 70 70 re f\n")

# Page contents
c0 = (b"q 0.95 0.95 0.95 rg 0 0 595 842 re f Q\n"
      b"q 50 400 495 350 re W n /Sh0 sh Q\n"
      b"q 150 80 300 250 re W n /Sh1 sh Q\n")
c1 = b"0.95 0.95 0.95 rg 0 0 595 842 re f\n/Pattern cs /P1 scn 50 400 495 350 re f\n"
c2 = (b"0.2 0.35 0.8 rg 50 400 495 350 re f\n"
      b"/GS1 gs 0.9 0.1 0.15 rg 50 400 495 350 re f\n")
c3 = b"0.95 0.95 0.95 rg 0 0 595 842 re f\nq 1 0 0 1 100 400 cm /Fm0 Do Q\n"
pages_content = [stream_obj(b"<< ", c) for c in [c0, c1, c2, c3]]

page_ids = [add(b"") for _ in range(4)]
annot_id = add(b"<< /Type /Annot /Subtype /Stamp /Rect " + arr([350, 600, 450, 700]) +
               b" /AP << /N " + ref(annot_ap) + b" >> /F 4 >>")
pages_id = add(b"")
catalog_id = add(b"")

resources_common = (b"<< /Shading << /Sh0 " + ref(axial_sh) + b" /Sh1 " + ref(radial_sh) +
                    b" >> /Pattern << /P1 " + ref(tile) +
                    b" >> /ExtGState << /GS1 " + ref(softmask_gs) +
                    b" >> /XObject << /Fm0 " + ref(group_form) + b" >> >>")
for i, cid in enumerate(pages_content):
    annots = b" /Annots [" + ref(annot_id) + b"]" if i == 3 else b""
    objects[page_ids[i] - 1] = (b"<< /Type /Page /Parent " + ref(pages_id) +
                                b" /MediaBox [0 0 595 842] /Resources " + resources_common +
                                b" /Contents " + ref(cid) + annots + b" >>")

objects[pages_id - 1] = (b"<< /Type /Pages /Kids [" + b" ".join(ref(p) for p in page_ids) +
                         b"] /Count 4 >>")
objects[catalog_id - 1] = b"<< /Type /Catalog /Pages " + ref(pages_id) + b" >>"

out = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
offsets = [0]
for idx, body in enumerate(objects, 1):
    offsets.append(len(out))
    out += f"{idx} 0 obj\n".encode() + body + b"\nendobj\n"
xref_at = len(out)
out += f"xref\n0 {len(objects) + 1}\n".encode()
out += b"0000000000 65535 f \n"
for off in offsets[1:]:
    out += f"{off:010d} 00000 n \n".encode()
out += (f"trailer\n<< /Size {len(objects) + 1} /Root {catalog_id} 0 R >>"
        f"\nstartxref\n{xref_at}\n%%EOF\n").encode()
OUT.write_bytes(out)
print(f"Wrote {OUT} ({len(out)} bytes, {len(objects)} objects)")
