#!/usr/bin/env python3
"""Manual WavPack oracle: arken-fmt-wavpack-oracle against ffmpeg and the wavpack/wvunpack
command-line tools. Needs numpy, ffmpeg and `apt-get install wavpack`.
Usage: python3 -I oracle.py <path to arken-fmt-wavpack-oracle> <empty work directory>"""
import collections, itertools, os, struct, subprocess, sys
import numpy as np

tool, work = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
os.makedirs(work, exist_ok=True)
os.chdir(work)
counts = collections.Counter()
failures = []
rng = np.random.default_rng(20240607)
MASKS = {1: 4, 2: 3, 3: 7, 4: 0x33, 5: 0x37, 6: 0x3F, 7: 0x13F, 8: 0x63F}

def run(*command, check=True):
    done = subprocess.run([str(c) for c in command], capture_output=True)
    if check and done.returncode:
        raise RuntimeError(f"{command}: {done.stderr[-600:]!r}")
    return done

def signal(bits, channels, frames, kind):
    top = 2 ** (bits - 1)
    if kind == "noise":
        x = rng.integers(-top, top, (frames, channels))
    elif kind == "silence":
        x = np.zeros((frames, channels), np.int64)
    else:
        t = np.arange(frames)[:, None]
        x = (np.sin(t * (0.01 + 0.013 * np.arange(channels))) * top * 0.7 + rng.normal(0, max(1, top / 500), (frames, channels))).astype(np.int64)
        x[0] = -top
        x[-1] = top - 1
    return np.clip(x, -top, top - 1).astype("<i4")

def store(x, bits):
    width = (bits + 7) // 8
    raw = (x.astype(np.int64) << (width * 8 - bits)).astype("<i4").view("u1").reshape(-1, 4)[:, :width].copy()
    if width == 1:
        raw ^= 128
    return raw.tobytes()

def wav(path, x, bits, rate, mask=None):
    width, channels = (bits + 7) // 8, x.shape[1]
    data = store(x, bits)
    if mask is None and bits % 8 == 0:
        fmt = struct.pack("<HHIIHH", 1, channels, rate, rate * width * channels & 0xffffffff, width * channels, bits)
    else:
        fmt = struct.pack("<HHIIHHHHI", 0xFFFE, channels, rate, rate * width * channels & 0xffffffff, width * channels, width * 8, 22, bits,
                          MASKS[channels] if mask is None else mask) + bytes.fromhex("0100000000001000800000aa00389b71")
    body = b"WAVEfmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data)) + data + b"\0" * (len(data) & 1)
    open(path, "wb").write(b"RIFF" + struct.pack("<I", len(body)) + body)

def decode(path):
    line = run(tool, "decode", path, "out.pcm").stdout.decode().strip()
    status, *fields = line.split()
    info = dict(f.split("=") for f in fields)
    return status, info, np.fromfile("out.pcm", "<i4") if status == "none" else None

def expect(group, name, condition, detail=""):
    counts[group] += 1
    if not condition:
        failures.append(f"{group}: {name} {detail}")

def same(group, name, path, x, bits, rate, **fields):
    status, info, got = decode(path)
    ok = status == "none" and np.array_equal(got, x.reshape(-1)) and int(info["bits"]) == bits and int(info["rate"]) == rate
    ok = ok and all(info[k] == str(v) for k, v in fields.items())
    expect(group, name, ok, f"{status} {info}")

# 1. Files written by the wavpack command-line encoder.
modes = [["-f"], [], ["-h"], ["-hh"], ["-hx4"], ["--blocksize=500"], ["--no-overwrite", "-j0"], ["--blocksize=4000", "--merge-blocks"], ["--optimize-mono"]]
for bits, channels in itertools.product((8, 12, 16, 20, 24, 32), (1, 2, 3, 4, 5, 6, 7, 8)):
    for index, kind in enumerate(("tone", "noise", "silence")):
        mode = modes[(bits + channels + index) % len(modes)]
        rate = (8000, 11025, 22050, 44100, 48000, 96000, 192000, 12345)[(bits // 4 + channels + index) % 8]
        x = signal(bits, channels, 9000 + 7 * channels, kind)
        wav("in.wav", x, bits, rate)
        run("rm", "-f", "cli.wv")
        run("wavpack", "-q", "-m", *mode, "in.wav", "-o", "cli.wv")
        same("wavpack_cli_lossless", (bits, channels, kind, rate, mode), "cli.wv", x, bits, rate, lossy=0, md5=1,
             # The tool assumes the first speakers in order for a plain PCM header without a mask.
             mask="-" if channels <= 2 else MASKS[channels] if bits % 8 else 2 ** channels - 1)
# Hybrid lossy, with and without a correction file beside it: identical to wvunpack ignoring it.
for bits, channels in itertools.product((8, 16, 20, 24, 32), (1, 2, 6)):
    for mode in (["-b4"], ["-b384", "-h"], ["-b3", "-c"], ["-b6", "-cc", "-s0.5"]):
        x = signal(bits, channels, 12000, "tone")
        wav("in.wav", x, bits, 44100)
        run("rm", "-f", "cli.wv", "cli.wvc", "ref.raw")
        if run("wavpack", "-q", "-m", *mode, "in.wav", "-o", "cli.wv", check=False).returncode:
            continue
        run("wvunpack", "-q", "-i", "--raw", "cli.wv", "-o", "ref.raw")
        status, info, got = decode("cli.wv")
        expect("wavpack_cli_hybrid", (bits, channels, mode), status == "none" and store(got, bits) == open("ref.raw", "rb").read()
               and (info["lossy"], info["md5"]) == (("0", "1") if np.array_equal(got, x.reshape(-1)) else ("1", "2")), f"{status} {info}")
        if os.path.exists("cli.wvc"):
            expect("correction_file_rejected", (bits, channels, mode), (status := decode("cli.wvc")[0]) == "unsupported_correction_file", status)
# Piped, tags, alternative source containers (their MD5 covers other sample layouts).
x = signal(16, 2, 30000, "tone")
wav("in.wav", x, 16, 44100)
header = bytearray(open("in.wav", "rb").read())
header[40:44] = b"\xff" * 4  # a streamed WAV that does not know its length
open("stream.wav", "wb").write(header)
with open("stream.wav", "rb") as source:
    piped = subprocess.run(["wavpack", "-q", "-y", "-m", "-i", "-", "-o", "-"], stdin=source, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True)
open("pipe.wv", "wb").write(piped.stdout)
same("piped", "pipe", "pipe.wv", x, 16, 44100, md5=1)
run("wavpack", "-q", "-y", "-m", "-w", "Artist=Someone", "-w", "Title=Song", "in.wav", "-o", "tag.wv")
same("tags", "ape", "tag.wv", x, 16, 44100, tags="0/0/1")
plain = open("tag.wv", "rb").read()
open("tags.wv", "wb").write(b"ID3\x04\0\0\0\0\0\x05hello" + plain + b"TAG" + b"x" * 125)
same("tags", "id3v2+ape+id3v1", "tags.wv", x, 16, 44100, tags="1/1/1")
for bits, channels, extension in itertools.product((8, 16, 24, 32), (1, 2, 6), ("caf", "aiff")):
    x = signal(bits, channels, 9000, "tone")
    wav("in.wav", x, bits, 44100)
    codec = f"pcm_s{bits}" + ("be" if bits > 8 else "")
    if run("ffmpeg", "-v", "error", "-y", "-i", "in.wav", "-c:a", codec, "in." + extension, check=False).returncode:
        continue
    if run("wavpack", "-q", "-y", "-m", "in." + extension, "-o", "alt.wv", check=False).returncode:
        counts["alternative_container_unreadable_by_cli"] += 1
        continue
    status, info, got = decode("alt.wv")
    expect("alternative_container_md5", (bits, channels, extension), status == "none" and np.array_equal(got, x.reshape(-1)) and info["md5"] == "1", f"{status} {info}")
# Float and DSD-free rejections.
run("ffmpeg", "-v", "error", "-y", "-i", "in.wav", "-c:a", "pcm_f32le", "float.wav")
run("wavpack", "-q", "-y", "float.wav", "-o", "float.wv")
expect("float_rejected", "cli", decode("float.wv")[0] == "unsupported_float")
run("ffmpeg", "-v", "error", "-y", "-i", "in.wav", "-c:a", "wavpack", "-sample_fmt", "fltp", "float.wv")
expect("float_rejected", "ffmpeg", decode("float.wv")[0] == "unsupported_float")

# 2. Files written by ffmpeg's independent encoder.
for (bits, fmt), channels, level in itertools.product(((8, "u8p"), (16, "s16p"), (32, "s32p")), (1, 2, 4, 6, 8), (0, 1, 3)):
    for kind in ("tone", "noise"):
        rate = (8000, 44100, 48000, 96000)[(channels + level) % 4]
        x = signal(bits, channels, 20011, kind)
        wav("in.wav", x, bits, rate)
        run("ffmpeg", "-v", "error", "-y", "-i", "in.wav", "-c:a", "wavpack", "-sample_fmt", fmt, "-compression_level", level, "ff.wv")
        same("ffmpeg_encoder", (bits, channels, level, kind), "ff.wv", x, bits, rate, lossy=0)

# 3. Files written by this capsule, read by ffmpeg and by wvunpack (which also checks the MD5).
for bits, channels in itertools.product((4, 7, 8, 12, 16, 20, 24, 31, 32), (1, 2, 3, 4, 5, 6, 7, 8, 12, 16)):
    for index, kind in enumerate(("tone", "noise", "silence")):
        rate = (1, 8000, 44100, 48000, 96000, 384000, 12345, 768000)[(bits + channels + index) % 8]
        x = signal(bits, channels, (1, 777, 60001)[index] if channels < 9 else 5000, kind)
        x.tofile("in.pcm")
        width = (bits + 7) // 8
        mask = MASKS.get(channels, "-") if (bits + index) % 2 else "-"
        done = run(tool, "encode", "in.pcm", rate, channels, bits, mask, "own.wv")
        name = (bits, channels, kind, rate, mask)
        same("own_round_trip", name, "own.wv", x, bits, rate, md5=1, lossy=0)
        run("rm", "-f", "ref.raw")
        out = run("wvunpack", "-q", "-m", "--raw", "own.wv", "-o", "ref.raw", check=False)
        expect("own_read_by_wvunpack", name, out.returncode == 0 and b"should match" not in out.stderr
               and open("ref.raw", "rb").read() == store(x, bits), out.stderr[-300:])
        out = run("wvunpack", "-q", "-y", "own.wv", "-o", "ref.wav", check=False)
        expect("own_unpacks_to_wav", name, out.returncode == 0 and open("ref.wav", "rb").read().removesuffix(b"\0" * (x.size * width & 1)).endswith(store(x, bits)), out.stderr[-300:])
        out = run("ffmpeg", "-v", "error", "-i", "own.wv", "-f", {1: "u8", 2: "s16le", 3: "s24le", 4: "s32le"}[width], "-", check=False)
        expect("own_read_by_ffmpeg", name, out.returncode == 0 and out.stdout == store(x, bits), out.stderr[-300:])

for name, count in sorted(counts.items()):
    print(f"{name}: {count}")
for failure in failures[:40]:
    print("FAILED", failure)
print("failures:", len(failures))
sys.exit(bool(failures))
