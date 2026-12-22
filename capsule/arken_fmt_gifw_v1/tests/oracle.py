"""Independent check of the GIF writer: Pillow and FFmpeg must open every output.

oracle.py ENCODER [CORPUS_DIRECTORY]
"""
import json, os, shutil, struct, subprocess, sys, tempfile, warnings
import numpy as np
from PIL import Image

warnings.simplefilter("ignore")
encoder = sys.argv[1]
ffmpeg = shutil.which("ffmpeg")
counts = {"exact": 0, "quantized": 0, "ffmpeg": 0}


def psnr(a, b, mask):
    d = a[mask][:, :3].astype(float) - b[mask][:, :3]
    e = float((d * d).mean()) if d.size else 0.0
    return 99.0 if e == 0 else 10 * np.log10(255 * 255 / e)


def check(name, rgba, work, colors=256, dither=0, threshold=128, bound=None):
    height, width = rgba.shape[:2]
    source, output = os.path.join(work, "in.rgba"), os.path.join(work, "out.gif")
    with open(source, "wb") as f:
        f.write(struct.pack("<II", width, height) + rgba.tobytes())
    run = subprocess.run([encoder, "--encode", source, output, str(colors), str(dither), str(threshold)],
                         capture_output=True, text=True)
    assert run.returncode == 0, (name, run.stderr)
    info = json.loads(run.stdout)
    want = rgba.copy()
    opaque = rgba[..., 3] >= threshold
    want[~opaque] = 0
    want[opaque, 3] = 255
    distinct = len(np.unique(rgba[opaque][:, :3].astype(np.uint32) @ np.array([65536, 256, 1], np.uint32)))
    assert info["before"] == distinct, (name, info, distinct)
    assert info["quantized"] == (distinct + (not opaque.all()) > colors), (name, info)
    with Image.open(output) as im:
        assert im.format == "GIF" and im.size == (width, height) and im.n_frames == 1, name
        got = np.asarray(im.convert("RGBA"))
    assert (got[..., 3] == want[..., 3]).all(), (name, "alpha differs in Pillow")
    if info["quantized"]:
        counts["quantized"] += 1
        value = psnr(want, got, opaque)
        if bound is not None:
            assert value >= bound, (name, value, bound)
    else:
        counts["exact"] += 1
        value = 99.0
        assert (got[opaque] == want[opaque]).all(), (name, "pixels differ in Pillow")
    if ffmpeg and width <= 16384 and height <= 16384:
        run = subprocess.run([ffmpeg, "-v", "error", "-xerror", "-i", output, "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "rgba", "-"],
                             capture_output=True)
        assert run.returncode == 0 and not run.stderr, (name, run.stderr[:300])
        raw = np.frombuffer(run.stdout, np.uint8).reshape(height, width, 4)
        assert (raw[..., 3] == got[..., 3]).all() and (raw[opaque] == got[opaque]).all(), (name, "FFmpeg disagrees with Pillow")
        counts["ffmpeg"] += 1
    return info, value, os.path.getsize(output)


def generated(work):
    rng = np.random.default_rng(7)
    for colours in (1, 2, 3, 4, 5, 16, 17, 100, 255, 256):
        table = rng.integers(0, 256, (colours, 4), np.uint8)
        table[:, 3] = 255
        for shape in ((1, 1), (1, 7), (33, 1), (120, 161)):
            image = table[rng.integers(0, colours, shape)]
            check(f"exact-{colours}-{shape}", image, work)
            image = image.copy()
            image[rng.random(shape) < 0.2, 3] = 0
            check(f"holes-{colours}-{shape}", image, work)
    y, x = np.mgrid[0:240, 0:320]
    smooth = np.stack([x * 255 // 319, y * 255 // 239, (x + y) * 255 // 558, np.full_like(x, 255)], -1).astype(np.uint8)
    wave = np.stack([127 + 120 * np.sin(x / 31), 127 + 120 * np.cos(y / 17), 127 + 120 * np.sin((x + y) / 53), 128 + 120 * np.sin(x * y / 9000)], -1).astype(np.uint8)
    for name, image, bounds in (("smooth", smooth, (31, 25, 14, 9)), ("wave", wave, (27, 22, 12, 7))):
        for colors, bound in zip((256, 64, 8, 2), bounds):
            for dither in (0, 1):
                for threshold in (0, 128, 255):
                    check(f"{name}-{colors}-{dither}-{threshold}", image, work, colors, dither, threshold, bound - 3 * dither)
    edge = np.zeros((1, 65535, 4), np.uint8)
    edge[..., 3] = 255
    edge[0, :, 0] = np.arange(65535) % 251
    check("wide", edge, work)
    check("tall", edge.reshape(65535, 1, 4), work)


def corpus(root, work):
    rows, skipped = [], 0
    for folder, folders, files in os.walk(root):
        folders[:] = sorted(d for d in folders if d != ".git")
        for file in sorted(files):
            path = os.path.join(folder, file)
            try:
                with Image.open(path) as im:
                    if im.width * im.height > 20_000_000:
                        raise ValueError("large")
                    rgb = im.convert("RGB")
                    rgba = np.asarray(im.convert("RGBA"))
            except Exception:
                skipped += 1
                continue
            info, plain, size = check(path, rgba, work)
            _, dithered, _ = check(path, rgba, work, 256, 1)
            check(path, rgba, work, 16)
            if info["quantized"] and (rgba[..., 3] >= 128).all():
                reference = np.asarray(rgb.quantize(256, Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).convert("RGBA"))
                rows.append((plain, dithered, psnr(rgba, reference, np.ones(rgba.shape[:2], bool)), size, path))
    print(f"corpus: {sum(counts.values()) - counts['ffmpeg']} encodes, {skipped} files Pillow could not open")
    if rows:
        array = np.array([r[:3] for r in rows])
        print("mean PSNR plain/dithered/Pillow median cut:", array.mean(0).round(2), "minimum:", array.min(0).round(2))
        behind = sorted((r[0] - r[2], r[4]) for r in rows)
        print("worst against Pillow:", [(round(float(d), 2), os.path.basename(p)) for d, p in behind[:5]], f"behind in {sum(d < 0 for d, _ in behind)}/{len(rows)}")


with tempfile.TemporaryDirectory() as work:
    corpus(sys.argv[2], work) if len(sys.argv) > 2 else generated(work)
print(f"GIF writer oracle passed: {counts['exact']} exact, {counts['quantized']} quantised, {counts['ffmpeg']} also read by FFmpeg")
