#!/usr/bin/env python3
"""Compare this capsule with FFmpeg over a directory of downloaded Matroska/WebM files.

  python3 -I corpus_compare.py TEST_EXECUTABLE CORPUS_DIRECTORY

Not part of the test suite: the corpus is untrusted third-party data and is never committed.
"""
import collections, os, subprocess, sys, tempfile
import numpy as np

tool, root = sys.argv[1:3]
kinds = collections.Counter()
with tempfile.TemporaryDirectory() as work:
    ours, theirs = os.path.join(work, "a.raw"), os.path.join(work, "b.raw")
    for folder, _, names in sorted(os.walk(root)):
        for name in sorted(names):
            if not name.lower().endswith((".mkv", ".webm", ".mka")):
                continue
            path = os.path.join(folder, name)
            for stale in (ours, theirs):
                if os.path.exists(stale):
                    os.remove(stale)
            run = subprocess.run([tool, "--decode", path, "1", ours], capture_output=True, text=True, timeout=300)
            if run.returncode != 0:
                kinds["CRASH"] += 1
                print("CRASH", path, run.returncode)
                continue
            words = run.stdout.split()
            status, facts = words[0], dict(w.split("=", 1) for w in words[1:] if "=" in w)
            codec = facts["codec"]
            # FFmpeg has two decoders for these, each with quirks (libopus soft-clips, the native
            # Opus decoder differs on some SILK streams, the libvorbis wrapper reorders 5.1
            # wrongly): agreeing with either one counts.
            decoders = {"A_OPUS": ["libopus", "opus"], "A_VORBIS": ["vorbis", "libvorbis"]}.get(codec, [""])
            references = []
            for decoder in decoders:
                oracle = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", *(["-c:a", decoder] if decoder else []), "-i", path, "-map", "0:a:0", "-c:a", "pcm_s32le", "-f", "s32le", theirs],
                                        capture_output=True, text=True, timeout=300)
                references.append(np.fromfile(theirs, "<i4").astype(float) / 2**31 if os.path.exists(theirs) else np.zeros(0))
                if os.path.exists(theirs):
                    os.remove(theirs)
            b = references[0]
            if status != "none":
                verdict = f"rejected {status}" + (" (FFmpeg decodes)" if len(b) else " (FFmpeg has no audio)")
                if status in ("unsupported_codec", "no_audio_track"):
                    verdict = f"rejected {status} {codec}"
                else:
                    print(verdict, codec, path, oracle.stderr.strip().split("\n")[0][:110])
                kinds[verdict] += 1
                continue
            channels = int(facts["channels"])
            a = np.fromfile(ours, "<i4").astype(float) / 2 ** (int(facts["bits"]) - 1)
            lead = 0 if codec == "A_OPUS" else int(facts["delay"])  # FFmpeg trims only the Opus pre-skip
            for b in references:
                b = b[lead * channels:]
                n = min(len(a), len(b))
                noise = np.sum((a[:n] - b[:n]) ** 2)
                snr = 999 if noise == 0 else 10 * np.log10(max(np.sum(b[:n] ** 2), 1e-30) / noise)
                peak = np.max(np.abs(a[:n] - b[:n])) if n else 0
                same = len(a) == len(b) and (snr > 50 or peak < 2 / 32768)
                if same:
                    break
            kinds[f"decoded {codec} " + ("same" if same else "DIFFERENT")] += 1
            if not same:
                print("DIFFERENT", path, run.stdout.strip(), f"ffmpeg_frames={len(b) // channels} snr={snr:.1f} peak={peak:.5f}", oracle.stderr.strip().split("\n")[0][:110])
for key, count in sorted(kinds.items()):
    print(f"{count:5d}  {key}")
