#!/usr/bin/env python3
"""Compares the filter with Pillow on real pictures (development tool, never part of the build).

usage: corpus.py <arken-fmt-imagefx-imagefx_tests> <picture directory> [limit]
Pictures are decoded by Pillow, handed over as PAM, and each result is compared with reference.py."""
import collections
import pathlib
import random
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageOps

import reference

tool, corpus = sys.argv[1], pathlib.Path(sys.argv[2])
limit = int(sys.argv[3]) if len(sys.argv) > 3 else 300
Image.MAX_IMAGE_PIXELS = 1 << 24
work = pathlib.Path(tempfile.mkdtemp(prefix="imagefx-"))
stats, failures, psnrs = collections.Counter(), [], collections.defaultdict(list)


def header(w, h):
    return b"P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n" % (w, h)


def run(size, **options):
    done = subprocess.run([tool, "--convert", work / "in.pam", work / "out.pam", *("%s=%s" % o for o in options.items())], capture_output=True)
    if done.returncode:
        raise RuntimeError("%s: %s" % (options, done.stderr.decode()))
    data = (work / "out.pam").read_bytes()
    assert data.startswith(header(*size)), (options, data[:60], size)
    return np.frombuffer(data[len(header(*size)):], np.uint8).reshape(size[1], size[0], 4)


def expect(what, got, wanted):
    stats[what + " cases"] += 1
    if (got != wanted).any():
        failures.append((path.name, what, int((got != wanted).any(axis=2).sum())))


def compare(path, rgba):
    h, w = rgba.shape[:2]
    (work / "in.pam").write_bytes(header(w, h) + rgba.tobytes())
    chosen = random.Random(path.name)
    for name in reference.FILTERS:
        sizes = [(chosen.randint(1, max(1, w)), chosen.randint(1, max(1, h)), "stretch"),
                 (chosen.randint(1, 500), chosen.randint(1, 500), "cover")]
        if w * h < 1 << 18:
            sizes.append((min(1500, w * 2 + 1), min(1500, h * 3 - 1), "stretch"))
        for tw, th, fit in sizes:
            got = run((tw, th), width=tw, height=th, fit=fit, resize_filter=name)
            if (tw, th) == (w, h):
                continue
            axes = reference.cover_axes(w, h, tw, th) if fit == "cover" else ((w, tw, 0), (h, th, 0))
            unscaled = [p == q for p, q, _ in axes]
            if fit == "cover" and any(unscaled):  # whole-sample crop here, half-sample blur in Pillow
                stats["unscaled crops not compared"] += 1
                continue
            box = reference.cover_box(w, h, tw, th) if fit == "cover" else None
            wanted = reference.resize(rgba, (tw, th), name, box)
            if name == "nearest":
                exact, tie = reference.exact_nearest(rgba, axes, (tw, th))
                expect("nearest against exact integers", got, exact)
                expect("nearest against Pillow outside ties", got * ~tie[..., None], wanted * ~tie[..., None])
                stats["nearest tie pixels"] += int(tie.sum())
                stats["nearest pixels"] += tw * th
                continue
            # Colour under alpha below 8/255 is ill-conditioned in Pillow's 24-bit floats.
            solid = (wanted[..., 3] >= 8) | (got[..., 3] >= 8)
            distance = np.abs(got.astype(int) - wanted.astype(int)).max(axis=2)
            if name == "box":
                tie = reference.box_ties(axes, (tw, th))
                stats["box tie pixels"] += int(tie.sum())
                solid &= ~tie
            stats[name + " cases"] += 1
            stats[name + " pixels"] += tw * th
            stats[name + " pixels one step away"] += int(((distance == 1) & solid).sum())
            if (distance * solid).max(initial=0) > 1:
                failures.append((path.name, name, (w, h), (tw, th), fit, int((distance * solid).max()), int(((distance > 1) & solid).sum())))
            if (rgba[..., 3] == 255).all() and fit == "stretch" and tw * th > 4096:  # against everyday 8-bit Pillow (not linear)
                plain = np.asarray(Image.fromarray(rgba[..., :3], "RGB").resize((tw, th), reference.FILTERS[name])).astype(float)
                error = ((plain - got[..., :3]) ** 2).mean()
                psnrs[name].append(99.0 if error == 0 else 10 * np.log10(255 ** 2 / error))
    for n in (2, 3, 5):  # integer box reduction of the part that divides evenly
        tw, th = w // n, h // n
        if tw and th and (w % n, h % n) == (0, 0):
            got = run((tw, th), width=tw, height=th, fit="stretch", resize_filter="box")
            expect("integer box against exact averages", got, reference.reduce(rgba, n))
            low, high = (reference.resize(rgba, (tw, th), "box", lean=1 + e) for e in (-1e-6, 1e-6))
            expect("integer box against Pillow within its precision", np.clip(got, low, high), got)
    image = Image.fromarray(rgba, "RGBA")
    turns = {0: image, 90: image.transpose(Image.Transpose.ROTATE_270), 180: image.transpose(Image.Transpose.ROTATE_180), 270: image.transpose(Image.Transpose.ROTATE_90)}
    for angle, turned in turns.items():
        expect("rotate", run(turned.size, rotate=angle), np.asarray(turned))
    expect("rotate and flip", run((h, w), rotate=90, flip="horizontal"), np.asarray(ImageOps.mirror(turns[90])))
    expect("flip", run((w, h), flip="vertical"), np.asarray(ImageOps.flip(image)))
    alpha = rgba[..., 3:].astype(int)
    flat = np.dstack([(rgba[..., :3] * alpha + np.array([18, 52, 86]) * (255 - alpha) + 127) // 255, np.full((h, w), 255)]).astype(np.uint8)
    expect("flatten", run((w, h), background="#123456"), flat)
    luma = reference.encoded(reference.linear(rgba[..., :3]) @ np.array([0.2126, 0.7152, 0.0722]))
    expect("grayscale", run((w, h), grayscale="true"), np.dstack([luma, luma, luma, rgba[..., 3]]))


paths = sorted(p for p in corpus.rglob("*") if p.suffix.lower() in {".png", ".jpg", ".jpeg", ".webp", ".gif", ".bmp", ".tif", ".tiff", ".ppm", ".tga"} and p.is_file())
random.Random(1).shuffle(paths)
for path in paths:
    if stats["pictures"] >= limit:
        break
    try:
        with Image.open(path) as opened:
            if opened.width * opened.height > 6_000_000:
                stats["too large for this run"] += 1
                continue
            rgba = np.asarray(opened.convert("RGBA"))
    except Exception:
        stats["not decodable by Pillow"] += 1
        continue
    stats["pictures"] += 1
    stats["pictures with transparency"] += int((rgba[..., 3] != 255).any())
    compare(path, rgba)
for key in sorted(stats):
    print("%-40s %d" % (key, stats[key]))
for name, values in psnrs.items():
    print("PSNR against 8-bit gamma-space Pillow, %-9s min %.1f median %.1f dB (%d pictures)" % (name, min(values), np.median(values), len(values)))
print("failures: %d" % len(failures))
for failure in failures[:40]:
    print("  ", *failure)
sys.exit(bool(failures))
