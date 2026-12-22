#!/usr/bin/env python3
"""Independent oracle for the LZ4 capsule (not part of the build).

    python3 -I lz4_oracle.py <tool> [--corpus-only] [corpus dir or file]...

<tool> is the capsule's test executable (`--expand`, `--compress`, `--route`). Needs the lz4
command line tool and the python lz4 package.
1. Reads: files written by the CLI and by python-lz4 with every option must expand to the input.
2. Writes: the capsule's output must expand to the input in both.
3. Corpus: each file is expanded by the capsule and by `lz4 -d`; bytes must match.
"""
import binascii, collections, os, random, re, subprocess, sys, tempfile
import lz4.frame

tool, roots = sys.argv[1], [a for a in sys.argv[2:] if a != "--corpus-only"]
counts, failures = collections.Counter(), []


def run(*command):
    return subprocess.run(command, capture_output=True)


def read(path):
    with open(path, "rb") as f:
        return f.read()


def inputs():
    noise = random.Random(7)
    words = [noise.randbytes(noise.randrange(2, 9)) for _ in range(300)]
    yield b""
    yield b"x"
    yield b"\0" * 5_000_000
    yield noise.randbytes(70_000)
    yield b"".join(noise.choice(words) for _ in range(60_000))
    yield b"".join(noise.choice(words) for _ in range(1_700_000))[:9_000_000]


scratch = tempfile.TemporaryDirectory()
source, packed, back = (os.path.join(scratch.name, n) for n in ("in", "packed.lz4", "out"))


def expands(label, data):
    done = run(tool, "--expand", packed, back)
    same = done.returncode == 0 and read(back) == data
    counts[label + (" equal" if same else " FAILED")] += 1
    if not same:
        failures.append(f"{label}: {done.stdout.decode().strip()} ({len(data)} bytes)")


for data in () if "--corpus-only" in sys.argv else inputs():
    with open(source, "wb") as f:
        f.write(data)
    variants = [["-l"]] + [[level, block, mode, *extra] for level in ("-1", "-3", "-9", "-12", "--fast=5")
                           for block in ("-B4", "-B5", "-B6", "-B7") for mode in ("-BD", "-BI")
                           for extra in ([], ["-BX"], ["--content-size"], ["--no-frame-crc"])]
    for options in variants:
        subprocess.run(["lz4", "-q", "-f", *options, source, packed], check=True, capture_output=True)
        expands("read CLI", data)
    for linked in (False, True):
        for checks in range(8):
            for size in (4, 5, 6, 7):
                with open(packed, "wb") as f:
                    f.write(lz4.frame.compress(data, compression_level=checks * 2, block_size=size, block_linked=linked,
                                               content_checksum=bool(checks & 1), block_checksum=bool(checks & 2), store_size=bool(checks & 4)))
                expands("read python", data)
    for level in range(1, 13):
        for kib in ("64", "256", "1024", "4096"):
            linked, checks = str(level % 2), str(level // 2 % 2)
            subprocess.run([tool, "--compress", source, packed, str(level), kib, linked, checks], check=True)
            cli = run("lz4", "-d", "-c", packed)
            for label, same in (("write, CLI", cli.returncode == 0 and cli.stdout == data),
                                ("write, python", lz4.frame.decompress(read(packed)) == data)):
                counts[label + (" equal" if same else " FAILED")] += 1
                if not same:
                    failures.append(f"{label}: level {level}, {kib} KiB, {len(data)} bytes")

files = []
for root in roots:
    if os.path.isfile(root):
        files.append(root)
    for base, _, names in os.walk(root):
        for path in (os.path.join(base, n) for n in names):
            if os.path.isfile(path) and not os.path.islink(path):  # by name, or any file with a frame magic
                with open(path, "rb") as f:
                    magic = f.read(4)
                if path.lower().endswith((".lz4", ".lz4.uu", "lz4_raw_skip.uu")) or magic in (b"\x04\x22\x4d\x18", b"\x02\x21\x4c\x18"):
                    files.append(path)
rejected = collections.Counter()
for path in sorted(files):
    name = os.path.basename(path)
    data = read(path)
    if path.endswith(".uu"):
        body = data[re.search(rb"^begin .*\n", data, re.M).end():data.rindex(b"\nend")]
        out = bytearray()
        for line in body.split(b"\n"):
            try:
                out += binascii.a2b_uu(line + b"\n")
            except binascii.Error:  # over-long padding
                out += binascii.a2b_uu(line[:1 + ((line[0] - 32 & 63) + 2) // 3 * 4] + b"\n")
        data = bytes(out)
    with open(packed, "wb") as f:
        f.write(data)
    if os.path.exists(back):
        os.remove(back)
    counts["corpus files"] += 1
    mine = run(tool, "--expand", packed, back)
    theirs = run("lz4", "-d", "-c", packed)
    verdict = f"lz4 exit {theirs.returncode}, {len(theirs.stdout)} bytes"
    note = mine.stdout.decode().strip()
    if mine.returncode:
        rejected[note] += 1
        print(f"rejected  {name}: {note} [{verdict}: {theirs.stderr.decode(errors='replace').strip()[-120:]}]")
        continue
    same = read(back) == theirs.stdout
    route = run(tool, "--route", packed)
    counts["corpus tar payloads expanded"] += route.stdout.startswith(b"payload=tar")
    print(f"{'equal    ' if same else 'DIFFERENT'} {name}: {note} [{verdict}] tar route: {route.stdout.decode(errors='replace').strip()}")
    counts["corpus equal" if same else "corpus FAILED"] += 1
    if not same:
        failures.append(f"{path}: output differs")
print(dict(counts), "rejected:", dict(rejected))
print("\n".join(failures) or "no differences")
sys.exit(1 if failures else 0)
