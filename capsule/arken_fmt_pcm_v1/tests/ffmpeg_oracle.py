"""FFmpeg oracle: every variant in both directions, compared sample for sample.

usage: ffmpeg_oracle.py TEST_EXECUTABLE FFMPEG WORK_DIRECTORY
"""
import array, math, os, random, struct, subprocess, sys

TOOL, FFMPEG, WORK = sys.argv[1:4]
os.makedirs(WORK, exist_ok=True)
checks = 0


def path(name):
    return os.path.join(WORK, name)


def ffmpeg(*args):
    done = subprocess.run([FFMPEG, "-nostdin", "-v", "error", "-y", *args], capture_output=True)
    if done.returncode:
        raise SystemExit(f"ffmpeg {args}: {done.stderr.decode()}")
    return done.stdout


def convert(source, target, name, *options):
    out = path("ours.out")
    done = subprocess.run([TOOL, "--convert", source, target, name, out, *options], capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(f"{name} {source}->{target} {options}: {done.stdout}{done.stderr}")
    with open(out, "rb") as handle:
        data = handle.read()
    return data, dict(line.split("=", 1) for line in done.stdout.splitlines())


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        raise SystemExit("FAILED: " + what)


def signal(frames, channels, bits):
    rng, high = random.Random(frames * channels + bits), (1 << (bits - 1)) - 1
    values = []
    for i in range(frames):
        for c in range(channels):
            v = 0.7 * math.sin(i * 0.05 * (c + 1)) + 0.3 * rng.uniform(-1, 1)
            values.append(max(-high - 1, min(high, round(v * high))))
    values[:3] = [-high - 1, high, 0]
    return values


def pack(values, bits):
    return b"".join(v.to_bytes(bits // 8, "little", signed=True) for v in values)


def unpack(data, bits):
    width = bits // 8
    return [int.from_bytes(data[i:i + width], "little", signed=True) for i in range(0, len(data), width)]


def source(channels, frames=3001):
    """32-bit source file; returns FFmpeg input arguments."""
    name = path(f"src{channels}.raw")
    if not os.path.exists(name):
        with open(name, "wb") as handle:
            handle.write(pack(signal(frames, channels, 32), 32))
    return ["-f", "s32le", "-ar", "44100", "-ac", str(channels), "-i", name]


# FFmpeg container arguments and our format id for each file it writes.
CONTAINERS = {
    "wav": ("wav", ["-f", "wav"]), "w64": ("w64", ["-f", "w64"]), "rf64": ("rf64", ["-f", "wav", "-rf64", "always"]),
    "caf": ("caf", ["-f", "caf"]), "aifc": ("aiff", ["-f", "aiff"]),
}
WAVE = ["wav", "w64", "rf64"]
exact = [("pcm_s16le", 16, ["w64", "rf64", "caf"]), ("pcm_s24le", 24, ["w64", "rf64", "caf"]), ("pcm_s32le", 32, ["w64", "rf64", "caf"]),
         ("pcm_u8", 8, ["w64", "rf64"]), ("pcm_s8", 8, ["caf"]), ("pcm_s16be", 16, ["caf"]), ("pcm_s24be", 24, ["caf"]), ("pcm_s32be", 32, ["caf"]),
         ("pcm_mulaw", 16, WAVE + ["caf", "aifc"]), ("pcm_alaw", 16, WAVE + ["caf", "aifc"]),
         ("adpcm_ms", 16, WAVE), ("adpcm_ima_wav", 16, WAVE), ("adpcm_ima_qt", 16, ["caf", "aifc"])]
for codec, bits, containers in exact:
    for container in containers:
        for channels in (1, 2, 6):
            if channels > 2 and codec.startswith("adpcm"):
                continue
            form, args = CONTAINERS[container]
            name = path(f"{codec}{channels}.{container}")
            ffmpeg(*source(channels), "-c:a", codec, *args, name)
            ours, report = convert(form, "raw", name)
            theirs = ffmpeg("-i", name, "-f", f"s{bits}le" if bits > 8 else "s8", "-")
            frame = channels * bits // 8
            check(ours == theirs[:len(ours)], f"{name}: samples differ from FFmpeg")
            trimmed = int(report.get("padding_frames_trimmed", 0))
            # FFmpeg's Wave64 and RF64 writers count alignment bytes as audio, and its reader returns them.
            surplus = len(theirs) - len(ours) - trimmed * frame
            allowed = int(report.get("alignment_bytes_dropped", 0)) * (2 if "law" in codec else 1)
            check(0 <= surplus <= allowed, f"{name}: {len(ours)} bytes + {trimmed} frames, FFmpeg {len(theirs)}")
            if trimmed:
                check(int(report["frames"]) == 3001, f"{name}: fact trimming")
            check(report["sample_rate"] == "44100" and report["channels"] == str(channels), f"{name}: header")

# Float: FFmpeg writes the file, Python applies the documented policy to the stored values, and
# FFmpeg's own conversion (same rounding at 16 and 32 bits) must agree as well.
values = [0.0, 1.0, -1.0, 0.5, 1.5, -1.5, math.inf, -math.inf, 1 / 3, -1 / 3, 1e-9, 0.99999999] + \
    [random.Random(7).uniform(-1.2, 1.2) for _ in range(1)] + [math.sin(i * 0.37) * 1.05 for i in range(5000)]
values += [0.0] * (len(values) % 2)
for width, code in ((32, "f"), (64, "d")):
    with open(path("float.raw"), "wb") as handle:
        handle.write(struct.pack(f"<{len(values)}{code}", *values))
    stored = struct.unpack(f"<{len(values)}{code}", struct.pack(f"<{len(values)}{code}", *values))
    for container in WAVE + ["caf", "caf_be", "aifc"]:
        base = container.split("_")[0]
        order = "be" if container in ("caf_be", "aifc") else "le"
        form, args = CONTAINERS[base]
        name = path(f"float{width}{order}.{base}")
        raw = ["-f", f"f{width}le", "-ar", "48000", "-ac", "2", "-i", path("float.raw")]
        ffmpeg(*raw, "-c:a", f"pcm_f{width}{order}", *args, name)
        for bits in (16, 24, 32):
            ours, report = convert(form, "raw", name, f"float_bit_depth={bits}")
            high = (1 << (bits - 1)) - 1
            expected = [high if v >= 1 else -high - 1 if v <= -1 else min(high, round(v * (high + 1))) for v in stored]
            check(unpack(ours, bits) == expected, f"{name}: float policy at {bits} bits")
            clipped = sum(1 for v in stored if abs(v) > 1)
            check(report["float_source"] == "true" and report["clipped_samples"] == str(clipped), f"{name}: float report")
            if bits != 24:
                finite = ffmpeg("-i", name, "-f", f"s{bits}le", "-")
                skip = 8 * bits // 8  # FFmpeg's handling of infinities is undefined
                check(ours[skip:] == finite[skip:len(ours)], f"{name}: differs from FFmpeg at {bits} bits")

# Streamed (non-seekable) headers.
for codec, bits in (("pcm_s16le", 16), ("pcm_f32le", 32)):
    for form in ("wav", "w64"):
        with open(path("piped"), "wb") as handle:
            handle.write(ffmpeg(*source(2), "-c:a", codec, "-f", form, "pipe:1"))
        ours, report = convert(form, "raw", path("piped"), "float_bit_depth=32")
        # FFmpeg cannot reopen its own piped Wave64, so compare it with the WAV of the same audio.
        if form == "wav":
            reference = ffmpeg("-i", path("piped"), "-f", f"s{bits}le", "-")
        check(ours == reference and report["unknown_length_header"] == "true", f"piped {form} {codec}")

# Our writers read back by FFmpeg.
for bits in (8, 16, 24, 32):
    for channels in (1, 2, 6):
        data = pack(signal(997, channels, bits), bits)
        with open(path("in.raw"), "wb") as handle:
            handle.write(data)
        layout = ["sample_rate=32000", f"channels={channels}", f"bit_depth={bits}", "endian=little", "signed=true"]
        for form in ("w64", "rf64", "caf"):
            encoded, _ = convert("raw", form, path("in.raw"), *layout)
            name = path(f"ours{bits}x{channels}.{form}")
            with open(name, "wb") as handle:
                handle.write(encoded)
            check(ffmpeg("-i", name, "-f", f"s{bits}le" if bits > 8 else "s8", "-") == data, f"{name}: FFmpeg reads other samples")
            probe = subprocess.run([FFMPEG, "-nostdin", "-hide_banner", "-i", name], capture_output=True, text=True).stderr
            check("32000 Hz" in probe, f"{name}: rate")
        for order in ("le", "be"):
            for sign in "su":
                if bits == 8 and order == "be":
                    continue
                encoded, _ = convert("raw", "raw", path("in.raw"), *layout, f"output_endian={'big' if order == 'be' else 'little'}",
                                     f"output_signed={'true' if sign == 's' else 'false'}")
                kind = f"{sign}8" if bits == 8 else f"{sign}{bits}{order}"
                check(encoded == ffmpeg("-f", "s8" if bits == 8 else f"s{bits}le", "-ar", "32000", "-ac", str(channels), "-i", path("in.raw"),
                                        "-f", kind, "-"), f"raw {kind}")
print(f"FFmpeg oracle checks passed: {checks}")
