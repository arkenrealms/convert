"""Independent oracle for arken_fmt_radiance_v1 (manual tool, not a CTest).

usage: python3 -I oracle.py <arken-fmt-radiance-radiance_tests> <scratch dir> <corpus dir>...

Every *.hdr, *.pic and *.rad below the corpus directories is decoded with the capsule and with a
Python reader of the format written from the Radiance file format description; readable RGBE
top-left files are also loaded with OpenCV and FFmpeg. The same tone curve is applied in numpy
and the pixels are compared. Written files are read back with OpenCV and FFmpeg.
"""
import os, re, subprocess, sys
import numpy as np
import cv2

tool, scratch, roots = sys.argv[1], sys.argv[2], sys.argv[3:]
os.makedirs(scratch, exist_ok=True)

def capsule(path, tonemap="clamp", milli=0):
    out = os.path.join(scratch, "out.raw")
    text = subprocess.run([tool, "--decode", path, out, tonemap, str(milli)], capture_output=True, text=True, check=True).stdout.strip()
    if not text.startswith("none "): return text, None
    data = open(out, "rb").read()
    head, body = data.split(b"\n", 1)
    w, h = map(int, head.split())
    return text, np.frombuffer(body, np.uint8).reshape(h, w, 4)

def reference(path):
    """Stored linear values, top-left, and whether they are XYZ."""
    data = open(path, "rb").read()
    head, rest = re.split(rb"\r?\n\r?\n", data, maxsplit=1)
    res, body = rest.split(b"\n", 1)
    a, n, b, m = res.decode().split()
    n, m = int(n), int(m)
    rows, at = [], 0
    for _ in range(n):
        if 8 <= m <= 32767 and body[at] == 2 and body[at + 1] == 2 and body[at + 2] < 128:
            at += 4
            planes = bytearray()
            while len(planes) < 4 * m:
                c = body[at]
                if c > 128: planes += bytes([body[at + 1]]) * (c - 128); at += 2
                else: planes += body[at + 1:at + 1 + c]; at += 1 + c
            rows.append(np.frombuffer(bytes(planes), np.uint8).reshape(4, m).T)
        else:
            row, shift = bytearray(), 0
            while len(row) < 4 * m:
                p = body[at:at + 4]; at += 4
                if p[:3] == b"\1\1\1": row += row[-4:] * (p[3] << shift); shift += 8
                else: row += p; shift = 0
            rows.append(np.frombuffer(bytes(row), np.uint8).reshape(m, 4))
    q = np.stack(rows).astype(np.float64)
    if a[1] == "Y":
        if a[0] == "+": q = q[::-1]
        if b[0] == "-": q = q[:, ::-1]
    else:
        q = q.transpose(1, 0, 2)
        if a[0] == "-": q = q[:, ::-1]
        if b[0] == "+": q = q[::-1]
    value = np.where(q[..., 3:] > 0, q[..., :3] * np.exp2(q[..., 3:] - 136), 0)
    return value, b"FORMAT=32-bit_rle_xyze" in head, a + b == "-Y+X"

M = np.linalg.inv(np.array([[.4124564, .3575761, .1804375], [.2126729, .7151522, .0721750], [.0193339, .1191920, .9503041]]))
def curve(v, xyz, tonemap="clamp", milli=0):
    lum = v[..., 1] if xyz else v @ np.array([.2126, .7152, .0722])
    if xyz: v = v @ M.T
    g = 2.0 ** (milli / 1000)
    v = v * g
    if tonemap == "reinhard": v = v / (1 + lum * g)[..., None]
    v = np.clip(v, 0, 1)
    return np.floor(np.where(v <= .0031308, v * 12.92, 1.055 * v ** (1 / 2.4) - .055) * 255 + .5).astype(int)

def by_ffmpeg(path, w, h):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-f", "hdr_pipe", "-i", path, "-f", "rawvideo", "-pix_fmt", "gbrpf32le", "-"], capture_output=True).stdout
    if len(raw) != w * h * 12: return None
    g, b, r = np.frombuffer(raw, "<f4").reshape(3, h, w)
    return np.stack([r, g, b], -1).astype(np.float64)
def by_opencv(path):
    v = cv2.imdecode(np.frombuffer(open(path, "rb").read(), np.uint8), cv2.IMREAD_UNCHANGED)
    return None if v is None else v[..., ::-1].astype(np.float64)

files = sorted(os.path.join(d, f) for r in roots for d, _, fs in os.walk(r) if "/.git" not in d
               for f in fs if f.lower().endswith((".hdr", ".pic", ".rad")))
count = dict(files=len(files), read=0, rejected=0, python=0, opencv=0, ffmpeg=0, written=0)
worst = dict(python=0, opencv=0, ffmpeg=0, written=0)
for path in files:
    text, got = capsule(path)
    name = os.path.relpath(path, os.path.commonpath(roots) if len(roots) > 1 else roots[0])
    if got is None:
        count["rejected"] += 1; print("REJECTED", name, text); continue
    count["read"] += 1
    value, xyz, plain = reference(path)
    for tonemap, milli in (("clamp", 0), ("reinhard", 0), ("clamp", -2500), ("reinhard", 1333)):
        _, other = capsule(path, tonemap, milli)
        diff = abs(other[..., :3].astype(int) - curve(value, xyz, tonemap, milli)).max()
        worst["python"] = max(worst["python"], int(diff))
    count["python"] += 1
    line = f"{name}: {text}"
    if plain and not xyz:
        for who, v in (("opencv", by_opencv(path)), ("ffmpeg", by_ffmpeg(path, got.shape[1], got.shape[0]))):
            if who == "ffmpeg" and " old=0 " not in text: line += " [ffmpeg 6.1 misreads old runs]"; continue
            if v is None or v.shape != value.shape: line += f" [{who} cannot read]"; continue
            diff = int(abs(got[..., :3].astype(int) - curve(v, False)).max())
            count[who] += 1; worst[who] = max(worst[who], diff)
            if diff: line += f" [{who} differs by {diff}]"
    # Write the decoded picture and read it with the other two.
    raw, back = os.path.join(scratch, "in.raw"), os.path.join(scratch, "back.hdr")
    open(raw, "wb").write(f"{got.shape[1]} {got.shape[0]}\n".encode() + got.tobytes())
    subprocess.run([tool, "--encode", raw, back], check=True, capture_output=True)
    s = got[..., :3] / 255.0
    lin = np.where(s <= .04045, s / 12.92, ((s + .055) / 1.055) ** 2.4)
    step = np.exp2(np.frexp(lin.max(-1))[1] - 8.0)[..., None]  # one mantissa step
    for who, v in (("opencv", by_opencv(back)), ("ffmpeg", by_ffmpeg(back, got.shape[1], got.shape[0]))):
        worst["written"] = max(worst["written"], float((abs(v - lin) / np.maximum(step, 1e-12)).max()))
    count["written"] += 1
    print(line)
print("counts", count)
print("largest difference: 8-bit levels on read, mantissa steps on write", worst)
sys.exit(any(worst[k] > 1 for k in worst))
