#!/usr/bin/env python3
"""Manual oracle, not part of the build. Cross-checks the capsule with Pillow and FFmpeg.

    python3 -I pillow.py REFERENCE_TOOL SCRATCH_DIR FILE...

REFERENCE_TOOL is the program built from reference.cpp. For a .qoi FILE the capsule's pixels are
compared with Pillow's and FFmpeg's. Any other picture is written as QOI by Pillow, by FFmpeg and by
the capsule: all three files must decode to the same pixels with the capsule, and Pillow and FFmpeg
must read the capsule's file.
"""
import collections
import os
import subprocess
import sys
from PIL import Image

tool, scratch, files = sys.argv[1], sys.argv[2], sys.argv[3:]
counts = collections.Counter()


def path(name):
    return os.path.join(scratch, name)


def ours(name):
    """(size, RGBA) or the capsule's error code."""
    run = subprocess.run([tool, "decode", name, path("out.rgba")], capture_output=True, text=True)
    if run.returncode:
        return run.stderr.strip()
    with open(path("out.rgba"), "rb") as f:
        size = tuple(int(v) for v in f.readline().split())
        return size, f.read()


def pillow(name):
    try:
        with Image.open(name, formats=["QOI"]) as image:
            return image.size, image.convert("RGBA").tobytes()
    except Exception as error:
        return "pillow: %s" % type(error).__name__


def ffmpeg(name, size):
    run = subprocess.run(["ffmpeg", "-v", "error", "-c:v", "qoi", "-f", "image2", "-i", name, "-f", "rawvideo",
                          "-pix_fmt", "rgba", "-"], capture_output=True)
    return (size, run.stdout) if run.returncode == 0 else "ffmpeg: failed"


def expect(what, name, left, right):
    counts[what] += 1
    if left != right:
        counts["FAILURES"] += 1
        print("MISMATCH", what, name, *(v if isinstance(v, str) else v[0] for v in (left, right)))


for name in files:
    if name.lower().endswith(".qoi"):
        mine = ours(name)
        if isinstance(mine, str):
            counts["rejected " + mine] += 1
            print("rejected", mine, name, "|", pillow(name) if isinstance(pillow(name), str) else "Pillow reads it")
            continue
        expect("qoi file = Pillow", name, mine, pillow(name))
        expect("qoi file = FFmpeg", name, mine, ffmpeg(name, mine[0]))
        continue
    try:
        with Image.open(name) as image:
            alpha = "A" in image.getbands() or "transparency" in image.info
            image = image.convert("RGBA" if alpha else "RGB")
        pixels = image.convert("RGBA").tobytes()
    except Exception:
        counts["skipped, Pillow cannot read"] += 1
        continue
    truth = image.size, pixels
    image.save(path("pillow.qoi"))
    expect("written by Pillow, read here", name, ours(path("pillow.qoi")), truth)
    raw = image.tobytes()
    subprocess.run(["ffmpeg", "-y", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgba" if alpha else "rgb24",
                    "-s", "%dx%d" % image.size, "-i", "-", "-f", "image2", "-update", "1", "-c:v", "qoi", path("ffmpeg.qoi")],
                   input=raw, check=True)
    expect("written by FFmpeg, read here", name, ours(path("ffmpeg.qoi")), truth)
    with open(path("in.rgba"), "wb") as f:
        f.write(pixels)
    subprocess.run([tool, "encode", *map(str, image.size), path("in.rgba"), path("ours.qoi")], check=True)
    expect("written here, read by Pillow", name, pillow(path("ours.qoi")), truth)
    expect("written here, read by FFmpeg", name, ffmpeg(path("ours.qoi"), image.size), truth)
    with open(path("ours.qoi"), "rb") as a, open(path("ffmpeg.qoi"), "rb") as b, open(path("pillow.qoi"), "rb") as c:
        mine, theirs, third = a.read(), b.read(), c.read()
    counts["pictures with transparency"] += mine[12] == 4
    if mine[12] == theirs[12]:  # both writers above keep an opaque alpha channel; the capsule does not
        # Pillow marks its files linear unless told otherwise, so the colorspace byte is left out.
        expect("same bytes as FFmpeg", name, str(mine == theirs), "True")
        expect("same bytes as Pillow, colorspace byte aside", name, str(mine[:13] + mine[14:] == third[:13] + third[14:]), "True")
for what, count in sorted(counts.items()):
    print("%6d  %s" % (count, what))
sys.exit(counts["FAILURES"] != 0)
