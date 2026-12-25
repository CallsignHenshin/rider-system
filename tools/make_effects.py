"""Makes R-CATS's own effect meshes. The shapes are all computed here, so they are original work.

    python tools/make_effects.py        writes res/Meshes/R-CATS/FX/*.nif

Each effect is a list of layers, which add light unless they say covers. A layer is a shape with a texture (ours, or one
of Fallout 4's own), a color, and how its size, turn, place and opacity change over time.
"""
import math
import pathlib
import random
import struct

SOFT = "textures\\Effects\\GlowSoft01.dds"  # vanilla: a soft round spot
WISP = "textures\\R-CATS\\Wisp.dds"  # make_textures.py
SMOKE = "textures\\R-CATS\\Smoke.dds"  # make_textures.py
IDENTITY = (1, 0, 0, 0, 1, 0, 0, 0, 1)
BIG = 3.4028234663852886e38
HIPS = 70.0  # height above the ground


# --- shapes: ([(x, y, z, u, v)], [(a, b, c)])

def quad(half_width, half_height, x=0, y=0):
    return ([(x - half_width, y - half_height, 0, 0, 1), (x + half_width, y - half_height, 0, 1, 1), (x + half_width, y + half_height, 0, 1, 0), (x - half_width, y + half_height, 0, 0, 0)],
            [(0, 1, 2), (0, 2, 3)])


def arc(radius, degrees, width, rise, steps=20):
    """A band around the z axis that climbs and twists on its way."""
    vertices = []
    for i in range(steps + 1):
        u = i / steps
        a, lean = math.radians(degrees) * (u - 0.5), 1.1 * (u - 0.5)
        for v, side in ((0, -0.5), (1, 0.5)):
            r = radius + side * width * math.sin(lean)
            vertices.append((r * math.cos(a), r * math.sin(a), rise * (u - 0.5) + side * width * math.cos(lean), u, v))
    return vertices, [t for i in range(steps) for t in ((2 * i, 2 * i + 2, 2 * i + 1), (2 * i + 1, 2 * i + 2, 2 * i + 3))]


def sparks(seed, count, near, far, length, width):
    """Slivers pointing away from the middle, each made of two crossed quads. Growing it throws them out."""
    rng, vertices, triangles = random.Random(seed), [], []
    for _ in range(count):
        z, a = rng.uniform(-0.35, 1), rng.uniform(0, math.tau)
        flat = math.sqrt(1 - z * z)
        out = (flat * math.cos(a), flat * math.sin(a), z)
        one = (-math.sin(a), math.cos(a), 0)
        two = tuple(out[i - 2] * one[i - 1] - out[i - 1] * one[i - 2] for i in range(3))
        r, size = rng.uniform(near, far), rng.uniform(0.6, 1.4)
        for side in (one, two):
            base = len(vertices)
            for du, dv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                point = (out[i] * (r + du * length * size / 2) + side[i] * dv * width * size / 2 for i in range(3))
                vertices.append((*point, (du + 1) / 2, (dv + 1) / 2))
            triangles += [(base, base + 1, base + 2), (base, base + 2, base + 3)]
    return vertices, triangles


# --- time

def eased(seconds, start, end, rate=5.0, steps=10):
    """Fast at first, then slowing down."""
    return [(seconds * i / steps, start + (end - start) * (1 - math.exp(-rate * i / steps)) / (1 - math.exp(-rate))) for i in range(steps + 1)]


def layer(name, shape, texture, color, brightness, size, opacity, turn=(), move=(), place=(0, 0, 0), tilt=IDENTITY, faces_camera=False, covers=False):
    """size, opacity: [(time, value)]; turn: [(time, degrees around z)]; move: [(time, (x, y, z))]"""
    return dict(locals())


def tilted(x, y):
    """A turn by x degrees around the x axis, then y around the y axis, as a matrix."""
    a, b = math.radians(x), math.radians(y)
    ca, sa, cb, sb = math.cos(a), math.sin(a), math.cos(b), math.sin(b)
    return (cb, sb * sa, sb * ca, 0, ca, -sa, -sb, cb * sa, cb * ca)


def glint():
    """A thin flash of light right across the body, like a flare in a lens."""
    line = [(0, 0.05), (0.08, 1), (0.22, 0.8), (0.4, 0.3)]
    seen = [(0, 0), (0.04, 1), (0.12, 0.8), (0.22, 0.25), (0.32, 0.06), (0.4, 0)]
    front = dict(place=(0, 0, 35), faces_camera=True)
    return 0.4, [
        layer("Line", quad(230, 2.2), SOFT, (1, 0.96, 0.92), 5, line, seen, **front),
        layer("Core", quad(55, 7), SOFT, (1, 0.94, 0.86), 4, line, seen, **front),
    ]


def ribbons():
    """Torn streaks of red energy that sweep in a wide circle around the body."""
    rng, layers = random.Random(21), []
    for i in range(6):
        late, start = 0.04 * i, 60 * i + rng.uniform(-20, 20)
        way = 1 if i % 3 else -1
        layers.append(layer(
            f"Ribbon{i}", arc(rng.uniform(100, 165), rng.uniform(50, 85), rng.uniform(34, 60), rng.uniform(-60, 80)), WISP, (1, 0.2, 0.07), 2.6,
            eased(1.0, 0.45, 1.15), [(0, 0), (late, 0), (late + 0.15, 1), (0.5 + late, 0.8), (0.75 + late, 0), (1.0, 0)],
            turn=[(0, start), (1.0, start + way * rng.uniform(110, 170))], tilt=tilted(rng.choice((-1, 1)) * rng.uniform(25, 75), rng.uniform(-50, 50)), place=(0, 0, rng.uniform(15, 55))))
    return 1.0, layers


def burst():
    """The blow: a short red flash, and white sparks thrown out that slow down and sink."""
    white = (1, 0.95, 0.85)
    fall = [(1.2 * i / 8, (0, 0, -60 * (i / 8) ** 2)) for i in range(9)]

    def fizzle(end):
        # They are drawn far brighter than white, so an even fade would look like no fade, then a cut.
        return [(0, 0), (0.03, 1), (0.4 * end, 0.8), (0.6 * end, 0.3), (0.8 * end, 0.1), (end, 0)] + ([(1.2, 0)] if end < 1.2 else [])

    def shell(name, seed, count, near, far, length, width, start, grown, end):
        return layer(name, sparks(seed, count, near, far, length, width), SOFT, white, 5, eased(1.2, start, grown), fizzle(end), move=fall, place=(0, 35, 0))

    return 1.2, [
        layer("Flash", quad(110, 110), SOFT, (1, 0.12, 0.06), 0.9, [(0, 0.3), (0.1, 1), (0.35, 1.2), (1.2, 1.2)], [(0, 0), (0.05, 1), (0.35, 0), (1.2, 0)], place=(0, 35, 0), faces_camera=True),
        # Groups that go out one after another, so they fizzle instead of vanishing together.
        shell("Near1", 1, 9, 40, 110, 8, 3, 0.1, 1.05, 0.5),
        shell("Near2", 2, 7, 40, 120, 8, 3, 0.1, 1.0, 0.85),
        shell("Middle1", 3, 10, 90, 180, 10, 4, 0.08, 1.1, 0.65),
        shell("Middle2", 4, 8, 90, 180, 10, 4, 0.08, 1.05, 1.0),
        shell("Far1", 5, 8, 150, 250, 13, 5, 0.06, 1.15, 0.75),
        shell("Far2", 6, 6, 150, 250, 13, 5, 0.06, 1.1, 1.2),
    ]


def cover():
    """Black smoke that closes in front of the body, hides it completely from 0.55 to 1.4 s, and is gone at 1.6.

    For changing clothes behind. The puffs hang between the body and the camera, which has to be
    more than 60 away; 30 up from the hips, so chest and head are in the middle.
    """
    rng, layers = random.Random(4), []
    for i in range(7):  # the first is the middle one, the rest close in around it
        a = math.tau * i / 6
        x, y, half = (0, 30, 150) if i == 0 else (55 * math.cos(a), 30 + 45 * math.sin(a), rng.uniform(95, 115))
        start = 0.03 * (i * 5 % 7)
        size = [(0, 0.04), (start + 0.06, 0.06), (start + 0.16, 0.24), (start + 0.3, 0.7), (start + 0.4, 1), (1.6, 1.2)]
        layers.append(layer(f"Puff{i}", quad(half, half, x, y), SMOKE, (0, 0, 0), 1, size,
                            [(0, 0), (start + 0.06, 0), (start + 0.2, 0.75), (start + 0.35, 1), (1.4, 1), (1.47, 0.55 if i % 2 else 0.8), (1.54, 0.12 if i % 2 else 0.3), (1.6, 0)],
                            turn=[(0, rng.uniform(-14, 14)), (1.6, rng.uniform(-14, 14))], place=(0, 0, 38 + 2 * i), faces_camera=True, covers=True))
    return 1.6, layers


def veil():
    """Black smoke around the body only, for changing clothes in the game's own camera: hides it from 0.4 to 1.3 s, gone at 2.2.

    It always hangs on the camera's side of the body. Smoke that starts inside the body leaves the
    back and head sticking out, as they are nearer to a camera that looks down from behind.
    """
    rng, layers = random.Random(8), []
    for i in range(9):  # the first is the middle one, the rest close in around it
        a = math.tau * i / 8
        x, y, wide, high = (0, 16, 88, 112) if i == 0 else (42 * math.cos(a), 16 + 58 * math.sin(a), rng.uniform(46, 56), rng.uniform(46, 56))
        start, thin = 0.02 * (i * 5 % 9), 1.3 + 0.05 * (i * 4 % 9)
        layers.append(layer(f"Puff{i}", quad(wide, high, x, y), SMOKE, (0, 0, 0), 1, [(0, 0.3), (start + 0.2, 0.85), (start + 0.24, 1), (2.2, 1.25)],
                            [(0, 0), (start, 0), (start + 0.12, 0.7), (start + 0.22, 1), (thin, 1), (thin + 0.25, 0.45), (2.2, 0)],
                            turn=[(0, rng.uniform(-10, 10)), (2.2, rng.uniform(-10, 10))], place=(0, 0, 44 + 1.5 * i), faces_camera=True, covers=True))
    return 2.2, layers


# --- the file

def write_nif(path, title, bone, height, length, layers):
    strings, types, blocks = [], [], []

    def s(text):
        if text not in strings:
            strings.append(text)
        return strings.index(text)

    def add(kind, data):
        if kind not in types:
            types.append(kind)
        blocks.append((types.index(kind), data))
        return len(blocks) - 1

    def text32(value):
        return struct.pack("<I", len(value)) + value.encode()

    def av(name, controller, flags, offset=(0, 0, 0), scale=1.0, extra=(), rotation=IDENTITY):
        return struct.pack(f"<iI{len(extra)}iiI3f9ffi", s(name), len(extra), *extra, controller, flags, *offset, *rotation, scale, -1)

    def children(*refs):
        return struct.pack(f"<I{len(refs)}i", len(refs), *refs)

    def keys(points):  # straight lines between keys
        if not points:
            return struct.pack("<I", 0)
        flat = [(t, *(v if isinstance(v, tuple) else (v,))) for t, v in points]
        return struct.pack("<II", len(flat), 1) + b"".join(struct.pack(f"<{len(k)}f", *k) for k in flat)

    n = len(layers)
    # Block numbers, in the order they are added below.
    ROOT, BSX, ATTACH, GRAPH, MANAGER, TARGETS, SEQUENCE, TEXTKEYS, PALETTE, OFFSET, FIRST = range(11)
    holder, node, tdata, tinterp, shape, shader, alpha, control, blend, finterp, fdata, PER = range(12)
    ref = lambda i, part: FIRST + PER * i + part

    add("NiNode", av(title, MANAGER, 0x8000E, extra=(GRAPH, BSX, ATTACH)) + children(OFFSET))
    add("BSXFlags", struct.pack("<iI", s("BSX"), 1))
    add("NiStringsExtraData", struct.pack("<iI", s("AttachT"), 1) + text32("NamedNode&" + bone))
    # What makes the engine play the sequence named autoPlay.
    add("BSBehaviorGraphExtraData", struct.pack("<iiB", s("BGED"), s("GenericBehaviors\\Autoplay\\Autoplay.hkx"), 0))
    add("NiControllerManager", struct.pack("<iH4fiBIii", TARGETS, 0x4C, 1, 0, BIG, -BIG, ROOT, 0, 1, SEQUENCE, PALETTE))
    add("NiMultiTargetTransformController", struct.pack(f"<iH4fiH{n}i", -1, 0x6C, 1, 0, BIG, -BIG, ROOT, n, *(ref(i, node) for i in range(n))))
    body = struct.pack("<iII", s("autoPlay"), 2 * n, 1)
    for i, l in enumerate(layers):
        body += struct.pack("<iiB5i", ref(i, tinterp), TARGETS, 4, s(l["name"]), -1, s("NiTransformController"), -1, -1)
        body += struct.pack("<iiB5i", ref(i, finterp), ref(i, control), 4, s(l["name"] + ":0"), s("BSEffectShaderProperty"),
                            s("BSEffectShaderPropertyFloatController"), s("5"), -1)
    # weight, text keys, play once, speed, start, stop, manager, root, no notes
    add("NiControllerSequence", body + struct.pack("<fiIfffiiH", 1, TEXTKEYS, 2, 1, 0, length, MANAGER, s(title), 0))
    add("NiTextKeyExtraData", struct.pack("<iIfifi", -1, 2, 0, s("start"), length, s("end")))
    # Everything the sequence changes has to be listed here, the shapes too: the engine finds a shader's
    # fade through its shape's name, and skips it without a word if the name is missing.
    named = [(l["name"] + end, ref(i, part)) for i, l in enumerate(layers) for end, part in (("", node), (":0", shape))]
    add("NiDefaultAVObjectPalette", struct.pack("<iI", ROOT, len(named)) + b"".join(text32(name) + struct.pack("<i", block) for name, block in named))
    add("NiNode", av("Offset", -1, 0xE, (0, 0, height)) + children(*(ref(i, holder) for i in range(n))))

    for i, l in enumerate(layers):
        name, (points, triangles) = l["name"], l["shape"]
        assert l["size"][0][0] == l["opacity"][0][0] == 0 and l["size"][-1][0] == l["opacity"][-1][0] == length
        assert l["opacity"][0][1] == l["opacity"][-1][1] == 0 and all(a[0] <= b[0] for a, b in zip(l["opacity"], l["opacity"][1:]))
        facing = l["faces_camera"]
        # A billboard turns what is in it, so its place goes on the holder and what is toward the camera on the node.
        toward = (0, 0, l["place"][2]) if facing else (0, 0, 0)
        at = (*l["place"][:2], 0) if facing else l["place"]
        add("NiBillboardNode" if facing else "NiNode", av(name + "Holder", -1, 0x8008E, at, rotation=l["tilt"]) + children(ref(i, node)) + (struct.pack("<H", 2) if facing else b""))
        # Starts tiny, so nothing shows before the sequence runs.
        add("NiNode", av(name, TARGETS, 0x8008E, toward, 0.01) + children(ref(i, shape)))
        # Vanilla never leaves an axis without a key.
        turn = struct.pack("<II", 1, 4) + keys([(0, 0)]) * 2 + keys([(t, math.radians(d)) for t, d in l["turn"]]) if l["turn"] else struct.pack("<I", 0)
        # The game keeps a finished mesh for about 3 more seconds, so it ends as small as it began.
        *grown, (_, last) = l["size"]
        size = [k for k in grown if k[0] < length - 0.02] + [(length - 0.02, last), (length, 0.001)]
        add("NiTransformData", turn + keys(l["move"]) + keys(size))
        add("NiTransformInterpolator", struct.pack("<8fi", *[-BIG] * 8, ref(i, tdata)))
        vertices = b"".join(struct.pack("<4f2e", x, y, z, 0, u, v) + bytes((128, 128, 255, 255, 255, 128, 128, 128)) for x, y, z, u, v in points)
        # Both windings, so it can't be facing away.
        faces = b"".join(struct.pack("<6H", a, b, c, c, b, a) for a, b, c in triangles)
        reach = max(math.dist((0, 0, 0), p[:3]) for p in points)
        add("BSTriShape", av(name + ":0", -1, 0xC000E) + struct.pack("<4f3iQIHI", 0, 0, 0, reach * 1.05, -1, ref(i, shader), ref(i, alpha),
            0x0041B00000650407, 2 * len(triangles), len(points), len(vertices + faces)) + vertices + faces)
        add("BSEffectShaderProperty", struct.pack("<iIiII4f", -1, 0, ref(i, control), 0x80000008, 0, 0, 0, 1, 1) + text32(l["texture"]) +
            struct.pack("<I4f4fff", 3, 1, 0, 1, 0, *l["color"], 1, l["brightness"], 100) + text32("") * 4 + struct.pack("<f", 1))
        add("NiAlphaProperty", struct.pack("<iIiHB", -1, 0, -1, 0x10ED if l["covers"] else 0x100D, 0))
        add("BSEffectShaderPropertyFloatController", struct.pack("<iH4fiiI", -1, 0x6C, 1, 0, 0, length, ref(i, shader), ref(i, blend), 5))
        add("NiBlendFloatInterpolator", bytes.fromhex("010200000000ffff7fff"))
        add("NiFloatInterpolator", struct.pack("<fi", -BIG, ref(i, fdata)))
        add("NiFloatData", keys(l["opacity"]))
    assert len(blocks) == FIRST + PER * n

    out = b"Gamebryo File Format, Version 20.2.0.7\n" + struct.pack("<IBIII", 0x14020007, 1, 12, len(blocks), 130)
    out += b"\x01\x00" * 4  # author, process script, export script, file path: empty
    out += struct.pack("<H", len(types)) + b"".join(text32(t) for t in types)
    out += struct.pack(f"<{len(blocks)}H", *(k for k, _ in blocks)) + struct.pack(f"<{len(blocks)}I", *(len(d) for _, d in blocks))
    out += struct.pack("<II", len(strings), max(map(len, strings))) + b"".join(text32(t) for t in strings) + struct.pack("<I", 0)
    path.write_bytes(out + b"".join(d for _, d in blocks) + struct.pack("<Ii", 1, ROOT))


EFFECTS = {"ChargeGlint": glint, "ChargeRibbons": ribbons, "ChargeBurst": burst, "SmokeCover": cover, "SmokeVeil": veil}

if __name__ == "__main__":
    folder = pathlib.Path(__file__).resolve().parent.parent / "res" / "Meshes" / "R-CATS" / "FX"
    folder.mkdir(parents=True, exist_ok=True)
    for title, make in EFFECTS.items():
        write_nif(folder / (title + ".nif"), title, "Root", HIPS, *make())
