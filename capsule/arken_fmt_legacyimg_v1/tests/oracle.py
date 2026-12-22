#!/usr/bin/env python3
"""Compares the capsule with Pillow, FFmpeg and small reference writers, pixel for pixel.

usage: oracle.py TEST_EXECUTABLE WORK_DIRECTORY [CORPUS_DIRECTORY]
Development tool only: needs Pillow, numpy, ffmpeg and ImageMagick 6. A corpus file is compared with every
independent reader that accepts it (and with a sibling NAME.reference.png when present).
"""
import os, re, struct, subprocess, sys
import numpy as np
from PIL import Image

exe, work = sys.argv[1:3]
os.makedirs(work, exist_ok=True)
rng = np.random.default_rng(20240601)
compared = failures = 0


def path(name):
    return os.path.join(work, name)


def convert(source, target, infile, outfile, *options):
    done = subprocess.run([exe, "--convert", source, target, infile, outfile, *options], capture_output=True, text=True)
    return None if done.returncode else done.stdout, done.stdout.strip() + done.stderr.strip()


def read_ff(name):
    data = open(name, "rb").read()
    w, h = struct.unpack(">II", data[8:16])
    return (np.frombuffer(data, ">u2", offset=16).reshape(h, w, 4) // 257).astype(np.uint8)


def ours(source, infile, *options):
    good, text = convert(source, "farbfeld", infile, path("ours.ff"), *options)
    return (read_ff(path("ours.ff")), text) if good is not None else (None, text)


def write_ff(name, rgba16):
    with open(name, "wb") as f:
        f.write(b"farbfeld" + struct.pack(">II", rgba16.shape[1], rgba16.shape[0]) + rgba16.astype(">u2").tobytes())


def write_wbmp(name, white):
    def mbi(v):
        out = [v & 127]
        while v > 127:
            v >>= 7
            out.insert(0, 128 | (v & 127))
        return bytes(out)
    with open(name, "wb") as f:
        f.write(b"\0\0" + mbi(white.shape[1]) + mbi(white.shape[0]) + np.packbits(white, axis=1).tobytes())


def pillow(name):
    try:
        with Image.open(name) as im:
            if im.format == "XBM":  # Pillow maps set bits to white; X11 and FFmpeg draw them black
                return 255 - np.asarray(im.convert("RGB")), im.format
            if im.format == "SUN" and open(name, "rb").read(16)[15] == 32:
                return None, "32-bit"  # Pillow takes the pad byte last; the format and FFmpeg put it first
            if im.format == "XPM" and len(re.findall(rb"c\s+None", open(name, "rb").read())) > 1:
                return None, "None"  # Pillow keeps one transparent key
            if im.format == "SGI" and open(name, "rb").read(4)[3] == 2:
                return None, "16-bit"  # Pillow keeps the high byte instead of rounding
            if im.format == "XPM" and re.search(rb"c\s+#([0-9a-fA-F]{3}|[0-9a-fA-F]{12})[\s\"]", open(name, "rb").read()):
                return None, "digits"  # Pillow reads 3 and 12 digits as if they were 6
            if im.mode.startswith("I;16"):
                return None, "mode"
            return np.asarray(im.convert("RGBA")), im.format
    except Exception as error:
        return None, type(error).__name__


def ffmpeg(name, codec=None):
    """RGBA at 16 bits, rounded to nearest; the native pixel format only gets widened."""
    probe = subprocess.run(["ffprobe", "-v", "error", *(["-f", "image2", "-c:v", codec] if codec else []), "-show_entries", "stream=width,height,pix_fmt",
                            "-of", "csv=p=0", name], capture_output=True, text=True).stdout.strip().split(",")
    if len(probe) != 3 or not probe[0].isdigit() or probe[0] == "0":
        return None
    w, h, fmt = int(probe[0]), int(probe[1]), probe[2]
    if "48" in fmt or "64" in fmt or "gray16" in fmt or "ya16" in fmt:
        out, dtype, div = {"gray16be": "gray16be", "gray16le": "gray16be"}.get(fmt, "rgba64be"), ">u2", 257
    elif fmt in ("gray", "monow", "monob"):
        out, dtype, div = "gray", "u1", 1
    else:
        out, dtype, div = "rgba", "u1", 1
    raw = subprocess.run(["ffmpeg", "-v", "error", *(["-f", "image2", "-c:v", codec] if codec else []), "-i", name, "-frames:v", "1", "-sws_flags", "neighbor+accurate_rnd",
                          "-f", "rawvideo", "-pix_fmt", out, "-"], capture_output=True).stdout
    channels = 1 if out.startswith("gray") else 4
    a = np.frombuffer(raw, dtype)
    if a.size != w * h * channels:
        return None
    a = a.reshape(h, w, channels).astype(np.uint32)
    if div == 257:
        a = (a * 255 + 32767) // 65535
    a = a.astype(np.uint8)
    return np.concatenate([a.repeat(3, 2), np.full((h, w, 1), 255, np.uint8)], 2) if channels == 1 else a


def magick(name, kind):
    """RGBA at 16 bits, rounded to nearest."""
    head = open(name, "rb").read(12)
    if kind == "sgi" and head[10:12] == b"\0\2":
        return None  # ImageMagick 6 treats the alpha channel of two-channel files as colour
    done = subprocess.run(["convert", f"{kind}:{name}[0]", "-depth", "16", "-alpha", "on", "-endian", "MSB", path("im.rgba")],
                          capture_output=True)
    size = subprocess.run(["identify", "-format", "%w %h", f"{kind}:{name}[0]"], capture_output=True, text=True).stdout.split()
    if done.returncode or len(size) != 2:
        return None
    a = np.fromfile(path("im.rgba"), ">u2").reshape(int(size[1]), int(size[0]), 4).astype(np.uint32)
    a = ((a * 255 + 32767) // 65535).astype(np.uint8)
    if kind == "xbm":
        a[..., 3] = 255  # ImageMagick 6 leaves the opacity of XBM pixels uninitialised
    return a


def same(a, b, what, tolerance=0):
    global compared, failures
    compared += 1
    n = min(a.shape[2], b.shape[2])
    a, b = a.astype(int), b.astype(int)
    good = a.shape[:2] == b.shape[:2]
    if good:
        differ = np.abs(a[..., :n] - b[..., :n]).max(2)
        if n == 4:  # colours under full transparency carry nothing
            differ[(a[..., 3] == 0) & (b[..., 3] == 0)] = 0
        good = differ.max() <= tolerance
    if not good:
        failures += 1
        print("DIFFERENT", what, a.shape, b.shape, f"max {differ.max()} in {(differ > 0).sum()} pixels" if a.shape[:2] == b.shape[:2] else "")
    return good


def opaque(rgb):
    return np.concatenate([rgb, np.full(rgb.shape[:2] + (1,), 255, np.uint8)], 2)


def generated():
    global compared, failures
    for w, h in ((1, 1), (2, 3), (7, 5), (16, 4), (17, 9), (127, 3), (131, 20), (300, 40)):
        noise = rng.integers(0, 256, (h, w, 3), dtype=np.uint8)
        flat = np.repeat(np.repeat(rng.integers(0, 256, (h // 4 + 1, w // 9 + 1, 3), dtype=np.uint8), 9, 1), 4, 0)[:h, :w]
        few = np.array([[0x80, 0x80, 0x80], [255, 0, 0], [1, 2, 3]], np.uint8)[rng.integers(0, 3, (h, w))]
        gray = np.repeat(rng.integers(0, 256, (h, w, 1), dtype=np.uint8), 3, 2)
        alpha = rng.integers(0, 256, (h, w, 1), dtype=np.uint8)
        alpha[0, 0] = 255
        bits = np.repeat(rng.integers(0, 2, (h, w, 1), dtype=np.uint8) * 255, 3, 2)
        for kind, rgb in (("noise", noise), ("flat", flat), ("few", few), ("gray", gray), ("alpha", noise), ("bits", bits)):
            rgba = opaque(rgb) if kind != "alpha" else np.concatenate([rgb, alpha], 2)
            tag = f"{kind} {w}x{h}"
            write_ff(path("in.ff"), rgba.astype(np.uint16) * 257)
            Image.fromarray(rgba if kind == "alpha" else rgb).save(path("in.png"))
            # our writers -> their readers
            targets = [("sgi", "sgi_rle=true"), ("sgi", "sgi_rle=false"), ("ras",)]
            if kind != "alpha":
                targets.append(("xpm",))
            if kind == "bits":
                targets += [("xbm",), ("wbmp",)]
            for target, *options in targets:
                out = path("out." + target)
                good, text = convert("farbfeld", target, path("in.ff"), out, *options)
                if good is None:
                    failures += 1
                    print("REFUSED", tag, target, text)
                    continue
                if target == "wbmp":
                    write_wbmp(path("ref.wbmp"), rgb[..., 0] > 0)
                    compared += 1
                    if open(out, "rb").read() != open(path("ref.wbmp"), "rb").read():
                        failures += 1
                        print("DIFFERENT wbmp bytes", tag)
                    continue
                seen = 0
                a = pillow(out)[0]
                if a is not None:
                    same(rgba if target != "ras" else rgb, a[..., :3] if target == "ras" else a, f"{tag} {target} by Pillow")
                    seen += 1
                a = ffmpeg(out)
                if a is not None:
                    same(rgba if target != "ras" else rgb, a[..., :3] if target == "ras" else a, f"{tag} {target} by FFmpeg")
                    seen += 1
                if not seen:
                    failures += 1
                    print("NO READER", tag, target)
            # their writers -> our readers
            made = []
            mode = {"alpha": "RGBA", "gray": "L"}.get(kind, "RGB")
            im = Image.fromarray(rgba).convert(mode)
            im.save(path("p.sgi"))
            made.append(("sgi", "p.sgi", rgba))
            pix = {"alpha": "rgba", "gray": "gray"}.get(kind, "rgb24")
            wide = {"alpha": "rgba64be", "gray": "gray16be"}.get(kind, "rgb48be")
            jobs = [("sgi", "f.sgi", pix, ["-c:v", "sgi"]), ("sgi", "fv.sgi", pix, ["-c:v", "sgi", "-rle", "0"])]
            if kind != "alpha":
                jobs += [("ras", "f.ras", pix, ["-c:v", "sunrast"]), ("ras", "fv.ras", pix, ["-c:v", "sunrast", "-rle", "0"])]
            if kind == "bits":
                jobs += [("ras", "b.ras", "monow", ["-c:v", "sunrast"]), ("ras", "bv.ras", "monow", ["-c:v", "sunrast", "-rle", "0"]), ("xbm", "f.xbm", "monow", ["-c:v", "xbm"])]
                Image.fromarray(255 - rgb[..., 0]).convert("1", dither=0).save(path("p.xbm"))
                made.append(("xbm", "p.xbm", rgba))
                write_wbmp(path("r.wbmp"), rgb[..., 0] > 0)
                made.append(("wbmp", "r.wbmp", rgba))
            # 16-bit samples go in raw so that no scaler touches them.
            planes = {"alpha": 4, "gray": 1}.get(kind, 3)
            samples = rgba[..., :planes].astype(np.uint32) * 257
            if kind in ("noise", "alpha", "gray"):
                samples = rng.integers(0, 65536, (h, w, planes), dtype=np.uint32)
            rounded = ((samples * 255 + 32767) // 65535).astype(np.uint8)
            rounded = rounded if planes == 4 else opaque(rounded.repeat(3, 2) if planes == 1 else rounded)
            for name, rle in (("f16.sgi", "1"), ("f16v.sgi", "0")):
                subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", wide, "-s", f"{w}x{h}", "-i", "-", "-c:v", "sgi", "-rle", rle,
                                "-f", "image2", "-update", "1", path(name)], check=True, input=samples.astype(">u2").tobytes())
                made.append(("sgi", name, rounded))
            for fmt, name, pixel, options in jobs:
                subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", path("in.png"), "-pix_fmt", pixel, *options, "-f", "image2", "-update", "1", path(name)], check=True)
                made.append((fmt, name, rgba))
            for fmt, name, expected in made:
                got, text = ours(fmt, path(name))
                if got is None:
                    failures += 1
                    print("REFUSED", tag, name, text)
                else:
                    same(expected, got, f"{tag} {name}")
        deep = rng.integers(0, 65536, (h, w, 4), dtype=np.uint32)
        write_ff(path("deep.ff"), deep)
        same(((deep * 255 + 32767) // 65535).astype(np.uint8), ours("farbfeld", path("deep.ff"))[0], f"farbfeld16 {w}x{h}")


KINDS = {"xbm": "xbm", "xpm": "xpm", "sgi": "sgi", "rgb": "sgi", "rgba": "sgi", "bw": "sgi", "ras": "ras", "sun": "ras",
         "im1": "ras", "im8": "ras", "im24": "ras", "wbmp": "wbmp", "ff": "farbfeld"}


def corpus(directory):
    counts = {}
    for name in sorted(os.listdir(directory)):
        kind = KINDS.get(name.rsplit(".", 1)[-1].lower())
        if not kind:
            continue
        full = os.path.join(directory, name)
        got, text = ours(kind, full)
        row = counts.setdefault(kind, {"files": 0, "read": 0, "verified": 0, "refused": 0})
        row["files"] += 1
        others = {}
        if os.path.exists(full + ".reference.png"):
            others["reference"] = ffmpeg(full + ".reference.png")
        if kind != "farbfeld":
            a = pillow(full)[0]
            if a is not None:
                others["Pillow"] = a
            a = ffmpeg(full, {"xbm": "xbm", "xpm": "xpm", "sgi": "sgi", "ras": "sunrast"}.get(kind)) if kind != "wbmp" else None
            if a is not None:
                others["FFmpeg"] = a
            a = magick(full, {"sgi": "sgi", "ras": "sun"}.get(kind, kind))
            if a is not None:
                others["ImageMagick"] = a
        if got is None:
            row["refused"] += 1
            print("refused", name, "|", text, "| read by", list(others) or "nobody")
            continue
        row["read"] += 1
        if others:
            row["verified"] += all([same(other, got, f"{name} by {who}", 0) for who, other in others.items()])
        else:
            print("unverified", name, "|", text)
    print(counts)


generated()
print("generated:", compared, "comparisons,", failures, "failures")
if len(sys.argv) > 3:
    corpus(sys.argv[3])
    print("total:", compared, "comparisons,", failures, "failures")
sys.exit(1 if failures else 0)
