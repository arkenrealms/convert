"""FFmpeg oracle for AU decoding. usage: ffmpeg_oracle.py TEST_EXECUTABLE FFMPEG WORK_DIRECTORY"""
import math, os, struct, subprocess, sys

TOOL, FFMPEG, WORK = sys.argv[1:4]
os.makedirs(WORK, exist_ok=True)
source, name, out = (os.path.join(WORK, n) for n in ("source.raw", "file.au", "ours.raw"))


def ffmpeg(*args):
    return subprocess.run([FFMPEG, "-nostdin", "-v", "error", "-y", *args], check=True, capture_output=True).stdout


checks = 0
for channels in (1, 2, 6):
    values = [1.05 * math.sin(i * 0.07 * (i % channels + 1)) for i in range(3000 * channels)]
    with open(source, "wb") as handle:
        handle.write(struct.pack(f"<{len(values)}d", *values))
    for codec, bits in (("pcm_mulaw", 16), ("pcm_alaw", 16), ("pcm_s8", 8), ("pcm_s16be", 16), ("pcm_s24be", 24), ("pcm_s32be", 32),
                        ("pcm_f32be", 16), ("pcm_f32be", 32), ("pcm_f64be", 16), ("pcm_f64be", 32)):
        ffmpeg("-f", "f64le", "-ar", "22050", "-ac", str(channels), "-i", source, "-c:a", codec, name)
        done = subprocess.run([TOOL, "--decode", name, out, str(bits)], capture_output=True, text=True)
        with open(out, "rb") as handle:
            data = handle.read()
        ours = struct.unpack(f"<{len(data) // 4}i", data)
        theirs = ffmpeg("-i", name, "-f", "s32le", "-") if codec[4:5] != "f" else ffmpeg("-i", name, "-f", f"s{bits}le", "-")
        if codec[4:5] == "f" and bits == 16:
            theirs = struct.unpack(f"<{len(theirs) // 2}h", theirs)
        else:
            shift = 0 if codec[4:5] == "f" else 32 - bits
            theirs = tuple(v >> shift for v in struct.unpack(f"<{len(theirs) // 4}i", theirs))
        checks += 1
        if done.returncode or done.stdout.split() != ["none", str(bits)] or ours != theirs:
            raise SystemExit(f"FAILED: {codec} x{channels} at {bits} bits differs from FFmpeg: {done.stdout}")
print(f"FFmpeg AU oracle checks passed: {checks}")
