"""Regenerates the fixtures from a synthetic signal with other software's encoders. Not run by
the build. pip install numpy imageio-ffmpeg; apt-get install libvo-amrwbenc0;
python3 generate.py <directory> <ffmpeg with libopencore_amrnb>"""
import ctypes
import subprocess
import sys

import numpy as np


def speech(rate, seconds):
    """Glottal pulses through three moving formants, then noise, then near-silence."""
    n = int(rate * seconds)
    rng = np.random.default_rng(7)
    t = np.arange(n) / rate
    phase = np.cumsum(110 + 25 * np.sin(2 * np.pi * 1.7 * t)) / rate
    source = np.where(np.diff(np.floor(phase), prepend=0) > 0, 1.0, 0.0) + 0.01 * rng.standard_normal(n)
    source[int(n * 0.45):int(n * 0.6)] = 0.15 * rng.standard_normal(int(n * 0.6) - int(n * 0.45))
    source[int(n * 0.6):] = 0.0005 * rng.standard_normal(n - int(n * 0.6))
    out = source
    for centre, width in ((550, 90), (1500, 130), (2600, 180)):
        r = np.exp(-np.pi * width / rate)
        y = np.zeros(n)
        for i in range(n):
            f = centre * (1 + 0.15 * np.sin(2 * np.pi * 2.3 * t[i]))
            y[i] = out[i] + 2 * r * np.cos(2 * np.pi * f / rate) * y[i - 1] - r * r * y[i - 2]
        out = y
    return np.round(out / np.max(np.abs(out)) * 12000).astype(np.int16)


def narrowband(path, bitrate, pcm, dtx):
    """FFmpeg with libopencore_amrnb (the imageio-ffmpeg wheel's build)."""
    subprocess.run([sys.argv[2], "-v", "error", "-y", "-f", "s16le", "-ar", "8000", "-ac", "1", "-i", "-",
                    "-c:a", "libopencore_amrnb", "-b:a", str(bitrate), "-dtx", str(int(dtx)), path],
                   input=pcm.tobytes(), check=True)


def wideband(path, mode, pcm, dtx):
    """VisualOn's encoder through the distribution's libvo-amrwbenc0."""
    lib = ctypes.CDLL("libvo-amrwbenc.so.0")
    lib.E_IF_init.restype = ctypes.c_void_p
    state, out, packed = ctypes.c_void_p(lib.E_IF_init()), b"#!AMR-WB\n", ctypes.create_string_buffer(64)
    for at in range(0, len(pcm) - 319, 320):
        speech_frame = pcm[at:at + 320].tobytes()
        size = lib.E_IF_encode(state, mode, speech_frame, packed, int(dtx))
        out += packed.raw[:size]
    lib.E_IF_exit(state)
    with open(path, "wb") as file:
        file.write(out)


root = sys.argv[1]
nb, wb = speech(8000, 0.8), speech(16000, 0.8)
for b in (4750, 5150, 5900, 6700, 7400, 7950, 10200, 12200):
    narrowband(f"{root}/nb-{b}.amr", b, nb, False)
for mode, b in enumerate((6600, 8850, 12650, 14250, 15850, 18250, 19850, 23050, 23850)):
    wideband(f"{root}/wb-{b}.awb", mode, wb, False)
nb, wb = speech(8000, 1.6), speech(16000, 1.6)
narrowband(f"{root}/nb-7400-dtx.amr", 7400, nb, True)
wideband(f"{root}/wb-12650-dtx.awb", 2, wb, True)
# Hard-clipped speech drives the decoder's fixed-point arithmetic into saturation.
clipped = np.clip(speech(16000, 0.8).astype(np.int64) * 60, -32768, 32767).astype(np.int16)
wideband(f"{root}/wb-6600-clipped.awb", 0, clipped, False)
wideband(f"{root}/wb-23850-clipped.awb", 8, clipped, False)
