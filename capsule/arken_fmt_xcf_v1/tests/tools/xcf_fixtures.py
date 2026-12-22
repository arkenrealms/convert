#!/usr/bin/env python3
"""Writes the XCF fixtures of xcf_tests.cpp and their expected composites.

The files come from the small XCF writer below; the expected pixels from an independent
float64 numpy compositor (reference()), which shares no code with the capsule. Usage:

  xcf_fixtures.py tests/fixtures.inc            regenerate the header
  xcf_fixtures.py --dump DIR                    also write name.xcf / name.rgba for other tools
"""
import os
import struct
import sys
import zlib

import numpy as np

W, H = 8, 6
MODES = {0: "normal", 3: "multiply", 4: "screen", 5: "softlight", 6: "difference", 7: "addition", 8: "subtract",
         9: "darken", 10: "lighten", 11: "hue", 12: "saturation", 13: "color", 14: "value", 15: "divide", 16: "dodge",
         17: "burn", 18: "hardlight", 19: "softlight", 20: "extract", 21: "merge", 23: "overlay", 28: "normal",
         30: "multiply", 31: "screen", 32: "difference", 33: "addition", 34: "subtract", 35: "darken", 36: "lighten",
         37: "hue", 38: "saturation", 39: "color", 40: "value", 41: "divide", 42: "dodge", 43: "burn", 44: "hardlight",
         45: "softlight", 46: "extract", 47: "merge", 48: "vivid", 49: "pin", 50: "linearlight", 51: "hardmix",
         52: "exclusion", 53: "linearburn", 54: "lumadarken", 55: "lumalighten", 56: "luminance", 61: "normal"}
LINEAR_BLEND = {30, 33, 34, 41, 54, 55, 56, 35, 36}


# ---- Writer ----
def rle(plane):
    out, i, n = bytearray(), 0, len(plane)
    while i < n:
        run = 1
        while i + run < n and plane[i + run] == plane[i]:
            run += 1
        if run >= 2 or i == n - 1:
            if run <= 127:
                out += bytes([run - 1, plane[i]])
            else:
                out += bytes([127, run >> 8, run & 255, plane[i]])
            i += run
            continue
        j = i
        while j < n and not (j + 1 < n and plane[j] == plane[j + 1]):
            j += 1
        count = j - i
        out += bytes([256 - count]) if count <= 127 else bytes([128, count >> 8, count & 255])
        out += plane[i:j]
        i = j
    return bytes(out)


class Writer:
    def __init__(self, version, compression):
        self.b, self.version, self.compression = bytearray(), version, compression
        self.wide = version >= 11

    def u32(self, *v):
        for x in v:
            self.b += struct.pack(">I", x & 0xffffffff)

    def offset(self, v=0):
        self.b += struct.pack(">Q" if self.wide else ">I", v)
        return len(self.b) - (8 if self.wide else 4)

    def patch(self, at):
        self.b[at:at + (8 if self.wide else 4)] = struct.pack(">Q" if self.wide else ">I", len(self.b))

    def prop(self, kind, payload=b""):
        self.u32(kind, len(payload))
        self.b += payload

    def string(self, s):
        self.u32(len(s) + 1)
        self.b += s.encode() + b"\0"

    def hierarchy(self, raw):  # raw: (height, width, bytes per pixel) uint8
        h, w, bpp = raw.shape
        self.u32(w, h, bpp)
        level = self.offset()
        self.offset()
        self.patch(level)
        self.u32(w, h)
        tiles = [(x, y) for y in range(0, h, 64) for x in range(0, w, 64)]
        slots = [self.offset() for _ in tiles]
        self.offset()
        for (x, y), slot in zip(tiles, slots):
            t = raw[y:y + 64, x:x + 64].reshape(-1, bpp)
            self.patch(slot)
            if self.compression == 0:
                self.b += t.tobytes()
            elif self.compression == 1:
                for p in range(bpp):
                    self.b += rle(t[:, p].tobytes())
            else:
                self.b += zlib.compress(t.tobytes())


def store(values, code, version):  # values 0..1 as (h, w, channels) -> bytes per sample last
    order = ">" if version >= 12 else "<"
    kind = code // 100
    dtype, top = {1: ("u1", 255), 2: ("u2", 65535), 3: ("u4", 4294967295), 5: ("f2", None), 6: ("f4", None), 7: ("f8", None)}[kind]
    a = values if top is None else np.floor(np.clip(values, 0, 1) * top + 0.5)
    a = a.astype(order + dtype)
    return np.frombuffer(a.tobytes(), np.uint8).reshape(a.shape[0], a.shape[1], -1), a.astype(np.float64) / (top or 1)


def write(image):
    version, code = image["version"], image.get("precision", 150)
    w = Writer(version, image.get("compression", 1))
    w.b += b"gimp xcf " + (b"file" if version == 0 else b"v%03d" % version) + b"\0"
    w.u32(image["w"], image["h"], image["base"])
    if version >= 4:
        w.u32(image.get("stored_precision", code))
    if image["base"] == 2:
        pal = image["palette"]
        w.prop(1, struct.pack(">I", len(pal)) + np.array(pal, np.uint8).tobytes())
    w.prop(17, bytes([w.compression]))
    w.prop(0)
    flat = []

    def walk(layers, path):
        for i, l in enumerate(layers):
            flat.append((l, path + [i]))
            walk(l.get("children", []), path + [i])
    walk(image["layers"], [])
    slots = [w.offset() for _ in flat]
    w.offset()
    w.offset()  # no channels
    if version >= 18:
        w.offset()  # no paths
    for (l, path), slot in zip(flat, slots):
        w.patch(slot)
        group = "children" in l
        lw, lh = l["size"]
        w.u32(lw, lh, image["base"] * 2 + (1 if l.get("alpha", True) else 0))
        w.string(l.get("name", "layer"))
        if group:
            w.prop(29)  # GIMP replaces the layer object here, so it has to come first
        w.prop(6, struct.pack(">I", int(l.get("opacity", 1) * 255 + 0.5)))
        if version >= 10:
            w.prop(33, struct.pack(">f", l.get("opacity", 1)))
        w.prop(8, struct.pack(">I", int(l.get("visible", True))))
        w.prop(11, struct.pack(">I", int(l.get("apply_mask", True))))
        w.prop(15, struct.pack(">ii", *l.get("at", (0, 0))))
        w.prop(7, struct.pack(">I", l["mode"]))
        for kind, key in ((35, "region"), (36, "composite"), (37, "blend")):
            if key in l:
                w.prop(kind, struct.pack(">i", l[key]))
        if len(path) > 1:  # GIMP stores no path for top-level items
            w.prop(30, struct.pack(">%dI" % len(path), *path))
        w.prop(0)
        pixels, mask = w.offset(), None
        mask = w.offset()
        if version >= 20:
            w.offset()  # no filters
        channels = ({0: 3, 1: 1, 2: 1}[image["base"]]) + (1 if l.get("alpha", True) else 0)
        w.patch(pixels)
        w.hierarchy(l["raw"] if not group else np.zeros((lh, lw, channels * (code // 100 in (1,) or 1)), np.uint8))
        if "mask" in l:
            w.patch(mask)
            w.u32(lw, lh)
            w.string("mask")
            w.prop(0)
            m = w.offset()
            w.patch(m)
            w.hierarchy(l["mask_raw"])
    return bytes(w.b)


# ---- Independent compositor (float64, straight alpha) ----
def lin(v):
    return np.where(v > 0.04045, (np.maximum(v + 0.055, 0) / 1.055) ** 2.4, v / 12.92)


def per(v):
    return np.where(v > 0.0031308, 1.055 * np.maximum(v, 1e-30) ** (1 / 2.4) - 0.055, v * 12.92)


def to(v, a, b):
    return v if a == b else lin(v) if b == 1 else per(v)


def divide(a, b):
    with np.errstate(all="ignore"):
        q = np.where(b == 0, np.copysign(1e6, a), a / np.where(b == 0, 1, b))
    return np.where(np.abs(a) <= 1e-6, 0, np.clip(q, -1e6, 1e6))


def with_sat_val(hue_source, s, v, grey_is_red):
    mx, mn = hue_source.max(2), hue_source.min(2)
    d = mx - mn
    frac = (mx[..., None] - hue_source) / np.where(d == 0, 1, d)[..., None]
    grey = np.zeros_like(hue_source)
    if grey_is_red:
        grey[..., 1:] = 1
    frac = np.where((d <= 1e-6)[..., None], grey, frac)
    return v[..., None] * (1 - s[..., None] * frac)


def blend(op, b, s, old):
    mid = 128 / 255 if old else 0.5
    smax, smin, bmax, bmin = s.max(2), s.min(2), b.max(2), b.min(2)
    sat = lambda mx, mn: np.where(mx > 0, (mx - mn) / np.where(mx > 0, mx, 1), 0)
    luma = lambda p: (p @ np.array([0.2224884, 0.71690369, 0.06060791]))[..., None]
    if op == "hue":
        r = np.where((smax - smin <= 1e-6)[..., None], b, with_sat_val(s, sat(bmax, bmin), bmax, False))
    elif op == "saturation":
        r = with_sat_val(b, sat(smax, smin), bmax, old)
    elif op == "value":
        r = with_sat_val(b, sat(bmax, bmin), smax, False)
    elif op == "color":
        l, own = (bmax + bmin) / 2, (smax + smin) / 2
        room, had = np.minimum(l, 1 - l), np.minimum(own, 1 - own)
        r = l[..., None] + (s - own[..., None]) * np.where(had > 1e-6, room / np.where(had > 1e-6, had, 1), 0)[..., None]
    elif op == "divide":
        r = divide(b, s)
    elif op == "dodge":
        r = divide(b, 1 - s)
    elif op == "burn":
        r = 1 - divide(1 - b, s)
    else:
        r = {"multiply": lambda: b * s, "screen": lambda: b + s - b * s, "difference": lambda: abs(b - s),
             "addition": lambda: b + s, "subtract": lambda: b - s, "darken": lambda: np.minimum(b, s),
             "lighten": lambda: np.maximum(b, s), "softlight": lambda: b * (b + 2 * s * (1 - b)),
             "overlay": lambda: np.where(b < 0.5, 2 * b * s, 1 - 2 * (1 - s) * (1 - b)),
             "hardlight": lambda: np.minimum(1, np.where(s > mid, 1 - (1 - b) * (1 - 2 * (s - mid)), 2 * b * s)),
             "extract": lambda: b - s + mid, "merge": lambda: b + s - mid, "exclusion": lambda: b + s - 2 * b * s,
             "linearburn": lambda: b + s - 1, "linearlight": lambda: b + 2 * s - 1,
             "hardmix": lambda: (b.astype(np.float32) + s.astype(np.float32) >= 1).astype(float),
             "pin": lambda: np.where(s > 0.5, np.maximum(b, 2 * s - 1), np.minimum(b, 2 * s)),
             "vivid": lambda: np.where(s <= 0.5, np.maximum(0, 1 - divide(1 - b, 2 * s)), np.minimum(1, divide(b, 2 - 2 * s))),
             "lumadarken": lambda: np.where(luma(b) <= luma(s), b, s), "lumalighten": lambda: np.where(luma(b) >= luma(s), b, s),
             "luminance": lambda: b * divide(luma(s), luma(b))}[op]()
    return np.clip(np.nan_to_num(r), 0, 1) if old else r


def reference(image):
    h, w = image["h"], image["w"]
    code = image.get("precision", 150)
    native = 1 if code % 100 == 0 else 2

    def stack(layers):
        rgb, a, first = np.zeros((h, w, 3)), np.zeros((h, w)), True  # rgb perceptual
        for l in reversed(layers):
            if not l.get("visible", True):
                continue
            mode, op = l["mode"], MODES[l["mode"]]
            old = mode < 23
            comp_space = 2 if old else abs(l.get("composite", 0)) or 1
            blend_space = 2 if old else abs(l.get("blend", 0)) or (1 if mode in LINEAR_BLEND else 2)
            if mode in (35, 36) and not l.get("blend"):
                blend_space = comp_space
            region = (0 if old else abs(l.get("region", 0))) or (1 if op == "normal" else 2)
            if first:
                op, region, old = "normal", 1, False
            first = False
            S, sa = np.zeros((h, w, 3)), np.zeros((h, w))
            if "children" in l:
                S, sa = stack(l["children"])
                S, cover = np.clip(S, 0, 1), np.ones((h, w))
                if "mask" in l and l.get("apply_mask", True):
                    cover = np.zeros((h, w))
            else:
                cover = np.zeros((h, w))
            x, y = l.get("at", (0, 0))
            for j in range(l["size"][1]):
                for i in range(l["size"][0]):
                    cx, cy = x + i, y + j
                    if not (0 <= cx < w and 0 <= cy < h):
                        continue
                    if "children" not in l:
                        p = l["value"][j, i]
                        S[cy, cx], sa[cy, cx] = p[:3], p[3]
                        cover[cy, cx] = 1
                    if "mask" in l and l.get("apply_mask", True):
                        cover[cy, cx] = l["mask"][j, i]
            if "children" not in l:
                S = to(S, native, 2)
            cover = cover * float(np.float32(l.get("opacity", 1)) if image["version"] >= 10 else int(l.get("opacity", 1) * 255 + .5) / 255)
            B = to(rgb, 2, comp_space)
            S = to(S, 2, comp_space)
            if op == "normal":
                M = S
            else:
                M = to(blend(op, to(B, comp_space, blend_space), to(S, comp_space, blend_space), old), blend_space, comp_space)
            if old and op != "normal":
                k = np.minimum(a, sa) * cover
                t = a + (1 - a) * k
                k = np.where(t > 0, k / np.where(t > 0, t, 1), 0)[..., None]
                out, oa = B * (1 - k) + M * k, a
            else:
                q = sa * cover
                # Porter-Duff areas: both, layer only, backdrop only
                both, top, under = q * a, q * (1 - a), (1 - q) * a
                if region in (2, 4):
                    top = top * 0
                if region in (3, 4):
                    under = under * 0
                oa = both + top + under
                out = (M * both[..., None] + S * top[..., None] + B * under[..., None]) / np.where(oa > 0, oa, 1)[..., None]
            rgb, a = to(out, comp_space, 2), oa
        return rgb, a
    rgb, a = stack(image["layers"])
    q = lambda v: np.floor(np.clip(v, 0, 1) * 255 + 0.5)
    alpha = q(a)
    return np.dstack([q(rgb) * (alpha > 0)[..., None], alpha]).astype(np.uint8)


# ---- Fixtures ----
rng = np.random.default_rng(20240607)


def finish(image):
    code, version = image.get("precision", 150), image["version"]

    def visit(l):
        lw, lh = l["size"]
        if "children" in l:
            for c in l["children"]:
                visit(c)
        else:
            alpha = l.get("alpha", True)
            if image["base"] == 2:
                index = rng.integers(0, len(image["palette"]), (lh, lw))
                sa = rng.choice([0, 255], (lh, lw), p=[.2, .8]) if alpha else np.full((lh, lw), 255)
                raw = np.dstack([index, sa]).astype(np.uint8)
                l["raw"] = raw if alpha else raw[..., :1]
                l["value"] = np.dstack([np.array(image["palette"])[index] / 255, sa / 255])
            else:
                n = 3 if image["base"] == 0 else 1
                v = rng.random((lh, lw, n + 1))
                v[rng.random((lh, lw, n + 1)) < .12] = 0
                v[rng.random((lh, lw, n + 1)) < .12] = 1
                v[..., n] = np.where(rng.random((lh, lw)) < .3, 1, v[..., n])
                if l.get("flat"):
                    v[:] = v[0, 0]
                if not alpha:
                    v = v[..., :n]
                l["raw"], back = store(v, code, version)
                if not alpha:
                    back = np.dstack([back, np.ones((lh, lw))])
                l["value"] = back if n == 3 else np.dstack([back[..., :1]] * 3 + [back[..., 1:]])
        if "mask" in l:
            m = rng.random((lh, lw, 1))
            m[rng.random((lh, lw, 1)) < .2] = 0
            m[rng.random((lh, lw, 1)) < .3] = 1
            l["mask_raw"], back = store(m, code, version)
            l["mask"] = back[..., 0]
    for l in image["layers"]:
        visit(l)
    return image


def two(mode, version, **top):
    return dict(version=version, w=W, h=H, base=0, layers=[
        dict(mode=mode, size=(7, 6), at=(2, -1), opacity=0.8, mask=1, **top), dict(mode=mode, size=(W, H))])


def fixtures():
    for mode in sorted(MODES):
        if mode != 61:
            # GIMP 2.10 compared luma in the perceptual space and 3.x in the linear one; files record which.
            yield "mode_%02d" % mode, two(mode, 2 if mode < 23 else 10, **({"blend": -2} if mode in (54, 55) else {}))
    yield "mode_54_linear", two(54, 10)
    for base in (0, 1):
        for code in (100, 150, 175, 200, 250, 275, 300, 350, 375, 500, 550, 575, 600, 650, 675, 700, 750, 775):
            version = 12 if code % 200 else 7
            yield "precision_%d_%s" % (code, "rgb" if base == 0 else "gray"), dict(
                version=version, w=W, h=H, base=base, precision=code, compression=code // 100 % 3 % 2 if version < 8 else 2, layers=[
                    dict(mode=28, size=(5, 4), at=(-1, 1), opacity=0.5), dict(mode=28, size=(W, H), alpha=False)])
    for stored, code in ((0, 150), (1, 250), (2, 300), (3, 500), (4, 600)):
        yield "precision_v4_%d" % stored, dict(version=4, w=W, h=H, base=0, precision=code, stored_precision=stored, compression=0,
                                               layers=[dict(mode=28, size=(W, H))])
    for stored, code in ((100, 100), (350, 350), (400, 500), (450, 550), (500, 600), (550, 650)):
        yield "precision_v5_%d" % stored, dict(version=5, w=W, h=H, base=1, precision=code, stored_precision=stored, compression=1,
                                               layers=[dict(mode=28, size=(W, H))])
    pal = [(255, 0, 0), (0, 128, 255), (17, 34, 51), (250, 250, 210), (0, 0, 0)]
    yield "indexed", dict(version=1, w=W, h=H, base=2, palette=pal, layers=[
        dict(mode=0, size=(6, 3), at=(1, 1), opacity=0.4), dict(mode=0, size=(W, H), alpha=False)])
    yield "gray_legacy", dict(version=0, w=W, h=H, base=1, compression=0, layers=[
        dict(mode=5, size=(6, 5), at=(1, 1), opacity=0.6), dict(mode=0, size=(W, H))])
    for region in (1, 2, 3, 4):
        yield "region_%d_multiply" % region, two(30, 10, region=region)
        yield "region_%d_normal" % region, two(28, 10, region=region)
    yield "space_perceptual", two(28, 10, composite=2)
    yield "space_swapped", two(30, 10, composite=2, blend=2)
    yield "space_linear_screen", two(31, 13, blend=1)
    yield "space_auto_recorded", two(23, 13, composite=-1, blend=-2, region=-2)
    leaf = lambda mode, size, at, **k: dict(mode=mode, size=size, at=at, **k)
    yield "groups_old", dict(version=3, w=W, h=H, base=0, layers=[
        leaf(0, (4, 4), (3, 1), opacity=0.7),
        dict(mode=3, size=(7, 6), at=(0, 0), opacity=0.9, children=[
            leaf(4, (5, 3), (1, 1)), leaf(0, (3, 3), (0, 0), visible=False), leaf(0, (7, 6), (0, 0))]),
        leaf(0, (W, H), (0, 0), alpha=False)])
    yield "groups_nested_masked", dict(version=13, w=W, h=H, base=0, compression=2, layers=[
        dict(mode=28, size=(6, 5), at=(1, 0), opacity=0.6, mask=1, children=[
            dict(mode=31, size=(5, 4), at=(2, 1), mask=1, children=[leaf(30, (4, 4), (3, 1)), leaf(28, (5, 4), (2, 1))]),
            leaf(28, (6, 5), (1, 0), mask=1, apply_mask=False)]),
        leaf(28, (W, H), (0, 0))])
    yield "pass_through_normal", dict(version=10, w=W, h=H, base=0, layers=[
        dict(mode=61, size=(6, 5), at=(1, 0), children=[leaf(28, (4, 4), (3, 1), opacity=0.5), leaf(28, (6, 5), (1, 0))]),
        leaf(28, (W, H), (0, 0), alpha=False)])
    yield "outside_and_hidden", dict(version=20, w=W, h=H, base=0, layers=[
        leaf(28, (4, 4), (20, 20)), leaf(28, (4, 4), (-4, 0)), leaf(30, (W, H), (0, 0), visible=False), leaf(28, (5, 5), (-2, -2))])
    yield "bottom_mode_is_normal", dict(version=10, w=W, h=H, base=0, layers=[leaf(30, (6, 4), (1, 1), opacity=0.5)])
    yield "no_layers_visible", dict(version=2, w=W, h=H, base=0, layers=[leaf(0, (W, H), (0, 0), visible=False)])


def main():
    out, dump = [], None
    args = sys.argv[1:]
    if args and args[0] == "--dump":
        dump = args[1]
        args = args[2:]
        os.makedirs(dump, exist_ok=True)
    total = 0
    for name, image in fixtures():
        finish(image)
        data, want = write(image), reference(image).tobytes()
        total += len(data)
        if dump:
            open(os.path.join(dump, name + ".xcf"), "wb").write(data)
            open(os.path.join(dump, name + ".rgba"), "wb").write(want)
        out.append((name, image["w"], image["h"], data.hex(), want.hex()))
    if args:
        with open(args[0], "w") as f:
            f.write("// Generated by tests/tools/xcf_fixtures.py; do not edit. name, width, height, file, expected RGBA8.\n")
            for name, w, h, data, want in out:
                lines = lambda s: "\n    ".join('"%s"' % s[i:i + 200] for i in range(0, len(s), 200))
                f.write('{"%s", %d, %d,\n    %s,\n    %s},\n' % (name, w, h, lines(data), lines(want)))
    print(len(out), "fixtures,", total, "bytes")


main()
