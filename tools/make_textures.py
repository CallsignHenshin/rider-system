"""Makes R-CATS's own effect textures. Everything is computed here, so it is all original work.

    python tools/make_textures.py        writes res/Textures/R-CATS/*.dds

They are grey on purpose: a [Body] look in R-CATS_Effects.ini, or the mesh, gives them their color.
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


def wisp():
    """One torn streak of energy: along u, fading at both ends and to both sides."""
    bend, tear = wave_field(3, 6, 2), wave_field(5, 40, 14)
    rows = []
    for j in range(SIZE):
        for i in range(SIZE):
            x, y = i / SIZE, j / SIZE
            across = (y - 0.5 - 0.16 * bend(x, 0.3)) / 0.17
            ends = math.sin(math.pi * x) ** 1.3
            strands = 0.55 + 1.3 * tear(0.35 * x, y)  # stretched along the streak
            edge = min(1.0, 8 * y, 8 * (1 - y))
            rows.append(min(1.0, max(0.0, math.exp(-across * across) * ends * strands * edge)))
    return rows


def smoke():
    """A puff that hides everything behind its middle, with a billowing edge."""
    lumps, curls = wave_field(21, 14, 4), wave_field(23, 40, 12)
    rows = []
    for j in range(SIZE):
        for i in range(SIZE):
            x, y = i / SIZE, j / SIZE
            r = 2 * math.hypot(x - 0.5, y - 0.5)
            reach = 0.84 + 0.35 * lumps(x, y) + 0.2 * curls(x, y)
            rows.append(min(1.0, max(0.0, min((reach - r) / 0.22, 5 * (1 - r)))))
    return rows


def smoke_puffs():
    """Four different soft puffs in a 2 x 2 grid, for particles that each show one quarter of the texture.

    Every puff ends before its quarter does: hundreds pile up, so even a faint edge would show as a square.
    """
    half, rows = SIZE // 2, [0.0] * (SIZE * SIZE)
    for n in range(4):
        lumps, curls = wave_field(31 + n, 12, 3), wave_field(41 + n, 40, 10)
        for j in range(half):
            for i in range(half):
                x, y = i / half, j / half
                r = 2 * math.hypot((i + 0.5) / half - 0.5, (j + 0.5) / half - 0.5)
                reach = 0.8 + 0.5 * lumps(x, y) + 0.35 * curls(x, y)
                soft = min(1.0, max(0.0, (reach - r) / 0.6)) * min(1.0, max(0.0, (0.94 - r) / 0.25))
                rows[(j + half * (n // 2)) * SIZE + i + half * (n % 2)] = soft * soft * (3 - 2 * soft)
    return rows


def write_dds(path, grey, as_alpha=False):
    """Uncompressed B8G8R8A8 with mips, the format of vanilla's small gradient textures. as_alpha: white, and grey is how solid it is."""
    levels, size, data, count = grey, SIZE, b"", 0
    while True:
        data += b"".join(bytes((255, 255, 255, v) if as_alpha else (v, v, v, 255)) for v in (round(g * 255) for g in levels))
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
    write_dds(out / "Wisp.dds", wisp())
    write_dds(out / "Smoke.dds", smoke(), as_alpha=True)
    write_dds(out / "SmokePuffs.dds", smoke_puffs(), as_alpha=True)
