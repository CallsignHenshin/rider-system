"""Makes R-CATS's own effect textures. Everything is computed here, so it is all original work.

    python tools/make_textures.py        writes res/Textures/R-CATS/*.dds

They are grey on purpose: a [Body] look in R-CATS_Effects.ini gives them their color.
"""
import math
import pathlib
import random
import struct

SIZE = 256


def wave_field(seed, waves, highest):
    """Smooth noise from sines with whole-number frequencies, so the edges meet when tiled."""
    rng = random.Random(seed)
    parts = []
    for _ in range(waves):
        fx, fy = rng.randint(-highest, highest), rng.randint(-highest, highest)
        if fx or fy:
            parts.append((fx, fy, rng.random() * math.tau, 1.0 / math.hypot(fx, fy)))
    total = sum(p[3] for p in parts)
    return lambda x, y: sum(a * math.sin(math.tau * (fx * x + fy * y) + p) for fx, fy, p, a in parts) / total


def body_flow():
    """Wide ragged bands of light across a black sheet, to be scrolled over a body."""
    warp, detail = wave_field(7, 10, 3), wave_field(11, 24, 9)
    rows = []
    for j in range(SIZE):
        for i in range(SIZE):
            x, y = i / SIZE, j / SIZE
            band = 0.5 + 0.5 * math.sin(math.tau * (y + 0.45 * warp(x, y)))
            light = band ** 5 * (0.75 + 1.1 * detail(x, y))
            rows.append(min(1.0, max(0.0, light - 0.03)))
    return rows


def write_dds(path, grey):
    """Uncompressed B8G8R8A8 with mips, the format of vanilla's small gradient textures."""
    levels, size, data, count = grey, SIZE, b"", 0
    while True:
        data += b"".join(bytes((v, v, v, 255)) for v in (round(g * 255) for g in levels))
        count += 1
        if size == 1:
            break
        half = size // 2
        levels = [(levels[2 * j * size + 2 * i] + levels[2 * j * size + 2 * i + 1] + levels[(2 * j + 1) * size + 2 * i]
                   + levels[(2 * j + 1) * size + 2 * i + 1]) / 4 for j in range(half) for i in range(half)]
        size = half
    header = struct.pack("<7I44x", 124, 0x2100F, SIZE, SIZE, SIZE * 4, 0, count)
    pixel_format = struct.pack("<8I", 32, 0x41, 0, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000)
    path.write_bytes(b"DDS " + header + pixel_format + struct.pack("<5I", 0x401008, 0, 0, 0, 0) + data)


if __name__ == "__main__":
    out = pathlib.Path(__file__).resolve().parent.parent / "res" / "Textures" / "R-CATS"
    out.mkdir(parents=True, exist_ok=True)
    write_dds(out / "BodyFlow.dds", body_flow())
