#!/usr/bin/env python3
"""Generate WinTools icon assets: a green rounded square with a white W.

The script draws each target size separately (small sizes use a thicker,
simplified W) and writes a multi-resolution ICO for the Windows executable
plus PNG files used by the Qt resource system at runtime.

Generated files are committed to the repository; the build does not require
Python or Pillow.
"""

from __future__ import annotations

import io
import struct
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
OUT_DIR = ROOT / "src" / "resources"

GREEN = (46, 160, 92, 255)
WHITE = (255, 255, 255, 255)

ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
PNG_SIZES = [16, 24, 32, 48, 256]

SUPERSAMPLE = 8


def _geometry(size: int) -> dict[str, float]:
    if size <= 24:
        # Small sizes: larger W, thicker strokes, slightly smaller corner radius.
        return {"x0": 16.0, "x1": 84.0, "ytop": 24.0, "ybottom": 78.0, "stroke": 15.0}
    return {"x0": 22.0, "x1": 78.0, "ytop": 30.0, "ybottom": 72.0, "stroke": 12.0}


def draw_icon(size: int) -> Image.Image:
    canvas = size * SUPERSAMPLE
    image = Image.new("RGBA", (canvas, canvas), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)

    margin = canvas * 0.03
    corner = canvas * (0.18 if size <= 24 else 0.22)
    draw.rounded_rectangle(
        [margin, margin, canvas - 1 - margin, canvas - 1 - margin],
        radius=corner,
        fill=GREEN,
    )

    geometry = _geometry(size)
    x0 = geometry["x0"]
    x1 = geometry["x1"]
    top = geometry["ytop"]
    bottom = geometry["ybottom"]
    middle = top + (bottom - top) * 0.55
    center = (x0 + x1) / 2.0

    def point(x: float, y: float) -> tuple[float, float]:
        return (x / 100.0 * canvas, y / 100.0 * canvas)

    points = [
        point(x0, top),
        point(center - 15.0, bottom),
        point(center, middle),
        point(center + 15.0, bottom),
        point(x1, top),
    ]

    stroke = max(1, int(geometry["stroke"] / 100.0 * canvas))
    draw.line(points, fill=WHITE, width=stroke, joint="curve")
    radius = stroke / 2.0
    for x, y in points:
        draw.ellipse([x - radius, y - radius, x + radius, y + radius], fill=WHITE)

    return image.resize((size, size), Image.LANCZOS)


def _png_bytes(image: Image.Image) -> bytes:
    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def write_ico(path: Path, images: list[tuple[int, Image.Image]]) -> None:
    """Write PNG-compressed frames, which Windows Vista and later support."""
    frames = [(size, _png_bytes(image)) for size, image in images]
    header = struct.pack("<HHH", 0, 1, len(frames))
    entries = bytearray()
    payload = bytearray()
    offset = 6 + 16 * len(frames)

    for size, data in frames:
        width = 0 if size >= 256 else size
        height = 0 if size >= 256 else size
        entries += struct.pack(
            "<BBBBHHII", width, height, 0, 0, 1, 32, len(data), offset
        )
        offset += len(data)
        payload += data

    path.write_bytes(header + bytes(entries) + bytes(payload))


def main() -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    ico_images = [(size, draw_icon(size)) for size in ICO_SIZES]
    write_ico(OUT_DIR / "app.ico", ico_images)

    for size, image in ico_images:
        if size in PNG_SIZES:
            image.save(OUT_DIR / f"app_{size}.png", format="PNG", optimize=True)

    print(f"Wrote app.ico ({len(ICO_SIZES)} sizes) and {len(PNG_SIZES)} PNGs to {OUT_DIR}")


if __name__ == "__main__":
    main()
