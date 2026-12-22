"""Independent oracle for arken_fmt_pnm_v1 (manual tool, not a CTest).

usage: python3 -I oracle.py <arken-fmt-pnm-pnm_tests> <scratch dir> [corpus dir]...

1. Generated files: Pillow, FFmpeg and (when installed) Netpbm read what the capsule writes, and the
   capsule reads what they write. Every pixel must be equal.
2. Corpus: each *.pbm, *.pgm, *.ppm, *.pnm, *.pam and *.pfm is read by the capsule, by the small
   numpy reader below (binary variants), and by Pillow, FFmpeg and Netpbm where they can.
"""
import collections, os, re, shutil, subprocess, sys, warnings
import numpy as np
from PIL import Image
warnings.simplefilter("ignore")
Image.MAX_IMAGE_PIXELS = None
tool, scratch, roots = sys.argv[1], sys.argv[2], sys.argv[3:]
os.makedirs(scratch, exist_ok=True)
netpbm = shutil.which("pamdepth")
bad = []
tally = collections.Counter()

def path(name): return os.path.join(scratch, name)
def capsule(source, kind, target, to, *options):
    return subprocess.run([tool, "--convert", kind, to, source, target, *options], capture_output=True, text=True, check=True).stdout.strip()
def write(name, data):
    with open(path(name), "wb") as f: f.write(data)
    return path(name)
def pam(pixels):
    h, w, d = pixels.shape
    t = {1: "GRAYSCALE", 2: "GRAYSCALE_ALPHA", 3: "RGB", 4: "RGB_ALPHA"}[d]
    return f"P7\nWIDTH {w}\nHEIGHT {h}\nDEPTH {d}\nMAXVAL 255\nTUPLTYPE {t}\nENDHDR\n".encode() + pixels.tobytes()
def rgba(a):
    if a.ndim == 2: a = a[..., None]
    if a.shape[2] <= 2: a = np.concatenate([a[..., :1]] * 3 + [a[..., 1:]], 2)
    return a if a.shape[2] == 4 else np.concatenate([a, np.full(a.shape[:2] + (1,), 255, a.dtype)], 2)
def srgb(v): return np.where(v <= 0.0031308, v * 12.92, 1.055 * np.maximum(v, 1e-9) ** (1 / 2.4) - 0.055)
def scale(v, maxval): return ((v.astype(np.int64) * 255 + maxval // 2) // maxval).astype(np.uint8)
def own(data):
    """(pixels, raw samples, maxval) of the first picture, for headers without oddities; else None."""
    if data[:2] == b"P7":
        head, body = data.split(b"ENDHDR\n", 1)
        f = dict(l.split(None, 1) for l in head.split(b"\n")[1:] if l.strip() and l[:1] != b"#")
        w, h, d, m = (int(f[k]) for k in (b"WIDTH", b"HEIGHT", b"DEPTH", b"MAXVAL"))
    else:
        space = rb"(?:\s+(?:#[^\r\n]*[\r\n]\s*)*|(?:#[^\r\n]*[\r\n]\s*)+)"
        fields = {b"P4": 2, b"P5": 3, b"P6": 3, b"Pf": 3, b"PF": 3}.get(data[:2])
        if not fields: return None
        g = re.match(data[:2] + (space + rb"([-+.\deE]+)") * fields + rb"\s", data)
        if not g: return None
        w, h = int(g[1]), int(g[2]); body = data[g.end():]
        if data[:2] == b"P4":
            return rgba(255 - 255 * np.unpackbits(np.frombuffer(body, np.uint8, (w + 7) // 8 * h).reshape(h, -1), 1)[:, :w]), None, 1
        d = 3 if data[:2] in (b"P6", b"PF") else 1
        if data[:2] in (b"Pf", b"PF"):
            v = np.frombuffer(body, "<f4" if float(g[3]) < 0 else ">f4", w * h * d).reshape(h, w, d)[::-1].astype(np.float64)
            return rgba(np.floor(srgb(np.clip(np.nan_to_num(v), 0, 1)) * 255 + .5).astype(np.uint8)), v, 0
        m = int(g[3])
    v = np.frombuffer(body, ">u2" if m > 255 else np.uint8, w * h * d).reshape(h, w, d)
    return rgba(scale(v, m)), v, m
def ffmpeg(source, codec=None):
    r = subprocess.run(["ffmpeg", "-v", "error", *(["-c:v", codec] if codec else []), "-i", source, "-frames:v", "1", "-pix_fmt", "rgba", "-f", "rawvideo", "-"], capture_output=True)
    return np.frombuffer(r.stdout, np.uint8) if r.returncode == 0 and r.stdout else None
def pillow(source):
    try:
        im = Image.open(source); im.load()
        return np.asarray(im.convert("RGBA")) if im.mode in ("1", "L", "RGB") else np.asarray(im)
    except Exception: return None
def pamtool(source):
    """First picture reduced to 8 bits by Netpbm itself, as raw samples."""
    if not netpbm: return None
    r = subprocess.run(["pamdepth", "255", source], capture_output=True)
    if r.returncode or not r.stdout: return None
    got = own(r.stdout)
    return got[0] if got else None
def same(name, got, want):
    if got is None: tally[name + " unreadable"] += 1; return
    ok = np.array_equal(np.asarray(got).reshape(-1), np.asarray(want).reshape(-1))
    tally[name + (" equal" if ok else " DIFFERENT")] += 1
    if not ok: bad.append(name)

rng = np.random.default_rng(1)
for w, h in ((1, 1), (7, 5), (8, 3), (33, 9), (129, 40)):
    gray = rng.integers(0, 256, (h, w, 1), np.uint8); color = rng.integers(0, 256, (h, w, 3), np.uint8)
    bits = rng.integers(0, 2, (h, w, 1), np.uint8) * 255; alpha = rng.integers(0, 256, (h, w, 1), np.uint8)
    for name, base in (("bits", bits), ("gray", gray), ("color", color)):
        full = rgba(base); source = write("in.pam", pam(base))
        for to in {"bits": ("pbm", "pgm", "ppm", "pnm", "pam"), "gray": ("pgm", "ppm", "pnm", "pam"), "color": ("ppm", "pnm", "pam")}[name]:
            for ascii in ((False,) if to == "pam" else (False, True)):
                out = path("out." + to)
                assert capsule(source, "pam", out, to, *(["ascii=true"] if ascii else [])).startswith("ok"), (name, to)
                if to != "pam": same(f"written {'plain' if ascii else 'binary'} -> Pillow", pillow(out), full)
                if not ascii: same(f"written {'pam' if to == 'pam' else 'binary'} -> FFmpeg", ffmpeg(out), full)
                same("written -> Netpbm", pamtool(out), full)
        out = path("out.pfm"); assert capsule(source, "pam", out, "pfm", "transfer=linear").startswith("ok")
        same("written pfm -> Pillow" , np.floor(np.asarray(Image.open(out)) * 255 + .5) if name != "color" else np.floor(own(open(out, "rb").read())[1] * 255 + .5), base)
        got = subprocess.run(["ffmpeg", "-v", "error", "-i", out, "-pix_fmt", "gbrpf32le" if name == "color" else "grayf32le", "-f", "rawvideo", "-"], capture_output=True).stdout
        planes = np.frombuffer(got, "<f4").reshape(-1, h, w)
        same("written pfm -> FFmpeg", np.floor((np.stack([planes[2], planes[0], planes[1]], 2) if name == "color" else planes[0]) * 255 + .5), base)
        # The other direction: files written by Pillow, FFmpeg and Netpbm.
        im = Image.fromarray(base[..., 0] if base.shape[2] == 1 else base)
        for mode, ext in {"bits": (("1", "pbm"), ("L", "pgm")), "gray": (("L", "pgm"),), "color": (("RGB", "ppm"),)}[name]:
            src = path("pillow." + ext); im.convert(mode, dither=0).save(src); capsule(src, ext, path("back.pam"), "pam")
            same("Pillow -> read", own(open(path("back.pam"), "rb").read())[0] if name != "bits" else own(open(path("back.pam"), "rb").read())[0], full)
        for fmt, data in (("gray", gray), ("ya8", np.concatenate([gray, alpha], 2)), ("rgb24", color), ("rgba", np.concatenate([color, alpha], 2)), ("monob", None)):
            raw = np.packbits(bits[..., 0] // 255, 1).tobytes() if data is None else data.tobytes()
            for ext in ("pam",) + (("pgm",) if fmt == "gray" else ("ppm",) if fmt == "rgb24" else ()):
                src = path("ff." + ext)
                subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", fmt, "-s", f"{w}x{h}", "-i", "-", "-frames:v", "1", "-update", "1", src], input=raw, check=True)
                capsule(src, ext, path("back.pam"), "pam"); same(f"FFmpeg {fmt} {ext} -> read", own(open(path("back.pam"), "rb").read())[0], rgba(bits if data is None else data))
        for fmt, d in (("gray16be", 1), ("ya16be", 2), ("rgb48be", 3), ("rgba64be", 4)):
            deep = rng.integers(0, 65536, (h, w, d)).astype(">u2"); src = path("deep.pam")
            subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", fmt, "-s", f"{w}x{h}", "-i", "-", "-frames:v", "1", "-update", "1", src], input=deep.tobytes(), check=True)
            capsule(src, "pam", path("back.pam"), "pam"); same("FFmpeg 16-bit pam -> read", own(open(path("back.pam"), "rb").read())[0], rgba(scale(deep, 65535)))
        if name == "gray":
            v = (rng.random((h, w)) * 1.5 - .25).astype(np.float32); Image.fromarray(v).save(path("p.pfm"))
            capsule(path("p.pfm"), "pfm", path("back.pam"), "pam", "transfer=linear")
            same("Pillow pfm -> read", own(open(path("back.pam"), "rb").read())[0], rgba(np.floor(np.clip(v.astype(np.float64), 0, 1) * 255 + .5).astype(np.uint8)))
        if netpbm:
            for m in (1, 3, 31, 100, 1000, 4095):
                v = rng.integers(0, m + 1, (h, w, 3)); text = f"P3\n{w} {h}\n{m}\n" + "\n".join(map(str, v.reshape(-1))) + "\n"
                src = write("n.ppm", text.encode())
                for plain in ([], ["-plain"]):
                    data = subprocess.run(["pamtopnm", *plain, src], capture_output=True, check=True).stdout
                    capsule(write("m.ppm", data), "ppm", path("back.pam"), "pam"); same("Netpbm maxval sweep -> read", own(open(path("back.pam"), "rb").read())[0], rgba(scale(v, m)))

outcome = collections.Counter()
for root in roots:
    for base, _, names in os.walk(root):
        if ".git" in base.split(os.sep): continue
        for name in sorted(names):
            ext = name.lower().rsplit(".", 1)[-1]
            if ext not in ("pbm", "pgm", "ppm", "pnm", "pam", "pfm"): continue
            f = os.path.join(base, name); data = open(f, "rb").read()
            text = capsule(f, ext, path("c.pam"), "pam") if data else "empty"
            outcome[ext, text.split()[0]] += 1
            if not text.startswith("ok"): 
                print("REJECTED", text, os.path.relpath(f, root), data[:24], "Pillow reads" if pillow(f) is not None else "", "Netpbm reads" if pamtool(f) is not None else ""); continue
            extra = re.findall(r"(?:frames_dropped|trailing\w*|header_end\w*|pfm_scale|clamped\w*|not_a\w*)=\S+", text)
            got = own(open(path("c.pam"), "rb").read())[0]
            before = len(bad)
            try: mine = own(data)
            except ValueError: mine = None
            if mine is not None: same("corpus numpy", got, mine[0])
            p = pillow(f)
            if p is not None and data[:2] not in (b"Pf", b"PF") and p.dtype == np.uint8: 
                m = re.search(r" maxval=(\d+)", text); m = int(m[1])
                if 255 % m and m % 2 == 0: tally["corpus Pillow skipped (rounds halves to even)"] += 1
                else: same("corpus Pillow", p, got)
            if data[:2] not in (b"Pf", b"PF"): same("corpus Netpbm", pamtool(f), got)
            m = re.search(r" maxval=(\d+)", text)
            if m and int(m[1]) == 255: same("corpus FFmpeg", ffmpeg(f, {b"P7": "pam", b"P6": "ppm", b"P5": "pgm", b"P3": "ppm", b"P2": "pgm"}.get(data[:2])), got)
            if extra or len(bad) > before: print("NOTE", os.path.relpath(f, root), " ".join(extra), *bad[before:])
for k, v in sorted(tally.items()): print(f"{v:6} {k}")
for k, v in sorted(outcome.items()): print(f"{v:6} corpus {k[0]} {k[1]}")
sys.exit(1 if bad else 0)
