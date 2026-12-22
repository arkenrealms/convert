#!/usr/bin/env python3
"""Compare the capsule with Pillow and psd-tools over a directory of PSD/PSB files.

Not part of CTest. Needs numpy, Pillow (with LittleCMS) and psd-tools:
  python3 -I oracle_compare.py <arken-fmt-psd-psd_tests> <directory>
Pillow: 8-bit RGB, gray and CMYK colour samples as stored (alpha ignored, no matte removal),
with the embedded profile applied by LittleCMS when there is one. psd-tools: the merged image
data of every mode and depth, with its alpha and matte removal.
"""
import collections, io, logging, os, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageCms
from psd_tools import PSDImage

logging.disable(logging.CRITICAL)
Image.MAX_IMAGE_PIXELS = None
tool, root = sys.argv[1:3]
output = os.path.join(tempfile.mkdtemp(), "out.rgba")

def ours(policy, path):
    done = subprocess.run([tool, "--decode", policy, path, output], capture_output=True, text=True)
    line = done.stdout.strip()
    if done.returncode:
        return line or "exit %d" % done.returncode, None
    width, height = map(int, line.split()[1:3])
    return line, np.fromfile(output, np.uint8).reshape(height, width, 4)

def to_rgb(image, icc):
    if icc:
        profile = ImageCms.ImageCmsProfile(io.BytesIO(icc))

        return ImageCms.profileToProfile(image, profile, ImageCms.createProfile("sRGB"), outputMode="RGB",
            flags=ImageCms.Flags.NOOPTIMIZE)
    return image.convert("RGB")

def difference(a, b):
    d = np.abs(a.astype(int) - b.astype(int))
    return int(d.max(initial=0)), float(d.mean()) if d.size else 0.0

totals = collections.Counter()
worst = collections.defaultdict(list)
for folder, _, names in sorted(os.walk(root)):
    for name in sorted(names):
        if not name.lower().endswith((".psd", ".psb")):
            continue
        path = os.path.join(folder, name)
        short = os.path.relpath(path, root)
        line, raw = ours("ignore", path)
        totals["files"] += 1
        if raw is None:
            totals["rejected " + line.split()[0]] += 1
            print("REJECT", short, line)
            continue
        totals["decoded"] += 1
        fields = dict(f.split("=") for f in line.split()[3:])
        for key in ("known=0", "declared=0"):
            totals[key] += key in line
        totals["trailing"] += fields["trailing"] != "0"
        totals["profile=" + fields["profile"]] += 1
        try:
            image = Image.open(path)
            image.load()
        except Exception:
            totals["pillow cannot read"] += 1
            image = None
        if image is not None and fields["depth"] == "8" and fields["mode"] in ("rgb", "grayscale", "cmyk"):
            icc = image.info.get("icc_profile") if fields["profile"] == "1" else None
            if image.mode == "RGBA":
                image = image.convert("RGB")
            peak, mean = difference(raw[..., :3], np.asarray(to_rgb(image, icc)))
            worst["pillow " + fields["mode"] + (" icc" if icc else "")].append((peak, round(mean, 3), short))
        line, full = ours("first", path)
        try:
            document = PSDImage.open(path)
            reference = document.topil(apply_icc=False) if document.topil else None
        except Exception as error:
            totals["psd-tools cannot read"] += 1
            print("PSD-TOOLS", short, repr(error)[:100])
            continue
        if reference is None:
            totals["psd-tools gives nothing"] += 1
            continue
        alpha = np.asarray(reference.getchannel("A")) if "A" in reference.getbands() and reference.mode != "LAB" else None
        icc = document.image_resources.get_data(1039) if fields["profile"] == "1" else None
        base = reference.convert("L" if reference.mode == "LA" else "RGB") if alpha is not None or reference.mode in ("P", "1") else reference
        if fields["mode"] == "lab":
            base = ImageCms.profileToProfile(base, ImageCms.createProfile("LAB"), ImageCms.createProfile("sRGB"), outputMode="RGB",
            flags=ImageCms.Flags.NOOPTIMIZE)
            icc = None
        key = "psd-tools %s %s%s" % (fields["mode"], fields["depth"], " icc" if icc else "")
        if fields["depth"] == "32":
            # Linear light: psd-tools' own samples through the sRGB curve. The corpus' 32-bit
            # profiles have sRGB primaries, so the profile changes nothing else.
            linear = np.clip(np.nan_to_num(document.numpy("color")), 0, 1)
            encoded = np.where(linear <= 0.0031308, linear * 12.92, 1.055 * linear ** (1 / 2.4) - 0.055)
            expected = np.floor(np.broadcast_to(encoded, full.shape[:2] + (3,)) * 255 + 0.5)
            peak, mean = difference(full[..., :3][full[..., 3] > 32], expected[full[..., 3] > 32])
            worst[key].append((peak, round(mean, 3), short))
        else:
            seen = full[..., 3] > 32 if alpha is not None else np.ones(full.shape[:2], bool)
            peak, mean = difference(full[..., :3][seen], np.asarray(to_rgb(base, icc))[seen])
            worst[key].append((peak, round(mean, 3), short))
        source = "alpha=" + fields.get("alpha", "")
        alpha_mode = line.split("alpha=")[1].split()[0]
        if alpha is not None:
            peak, _ = difference(full[..., 3], alpha)
            worst["psd-tools alpha channel"].append((peak, 0, short))
        elif alpha_mode != "0":
            totals["alpha ours only (source %s)" % alpha_mode] += 1
            print("ALPHA-ONLY-OURS", short, line)
for key, value in sorted(totals.items()):
    print("%-44s %d" % (key, value))
for key, rows in sorted(worst.items()):
    rows.sort(reverse=True)
    exact = sum(r[0] == 0 for r in rows)
    near = sum(r[0] <= 2 for r in rows)
    print("%-28s files %4d exact %4d within 2: %4d worst %s" % (key, len(rows), exact, near, rows[:4]))
