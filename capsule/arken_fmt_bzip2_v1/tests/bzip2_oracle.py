#!/usr/bin/env python3
"""Independent oracle for the bzip2 capsule (manual, not part of the build).

    python3 -I bzip2_oracle.py <tool> <corpus dir or file>...

<tool> is the capsule's test executable. For every .bz2/.tbz2/.tbz file (and .bz2.base64):
the capsule must accept exactly what `bzip2 -dc` accepts and expand to the same bytes and to the
bytes Python's bz2 yields. The default (trailing data rejected) and the lenient mode are both run.
Tar payloads are listed and compared with Python's tarfile. Then every expanded payload up to
2 MiB (levels 1 and 9) and a set of generated ones (every level) are compressed: the capsule's bytes must equal the
bzip2 command's, and bzip2 -t, 7z t and Python must read them.
"""
import base64, bz2, collections, io, os, random, subprocess, sys, tarfile, tempfile, zlib

tool, roots = sys.argv[1], sys.argv[2:]
counts, reasons, failures = collections.Counter(), collections.Counter(), []


def run(*command):
    return subprocess.run(command, capture_output=True)


def slurp(path):
    with open(path, "rb") as f:
        return f.read()


def spill(path, data):
    with open(path, "wb") as f:
        f.write(data)


def tar_entries(data):
    out, seen = [], {}
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:") as archive:
        for m in archive:
            if m.islnk():
                item = (m.name, *seen[m.linkname][1:])
            elif m.isfile():
                body = archive.extractfile(m).read()
                item = (m.name, "file", len(body), zlib.crc32(body), "")
            elif m.isdir():
                item = (m.name, "directory", 0, 0, "")
            elif m.issym():
                item = (m.name, "symlink", 0, 0, m.linkname)
            else:
                continue
            seen[m.name] = item
            out.append(item)
    return out


files = []
for root in roots:
    if os.path.isfile(root):
        files.append(root)
    for base, _, names in os.walk(root):
        files += [os.path.join(base, n) for n in names if n.lower().endswith((".bz2", ".tbz2", ".tbz", ".bz2.base64"))]

with tempfile.TemporaryDirectory() as scratch:
    source, mine, plain, packed = (os.path.join(scratch, n) for n in ("in.bz2", "out", "plain", "packed.bz2"))
    payloads = []
    for path in sorted(files):
        counts["files"] += 1
        data = slurp(path)
        spill(source, base64.b64decode(data) if path.endswith(".base64") else data)
        strict = run(tool, "--expand", source, mine)
        expanded = slurp(mine) if strict.returncode == 0 else None
        lenient = run(tool, "--expand-ignore-trailing", source, mine)
        loose = slurp(mine) if lenient.returncode == 0 else None
        reference = run("bzip2", "-dc", source)
        if lenient.returncode not in (0, 1) or strict.returncode not in (0, 1):
            failures.append(f"{path}: crashed")
            continue
        if (reference.returncode == 0) != (loose is not None):
            failures.append(f"{path}: bzip2 exits {reference.returncode}, capsule says {lenient.stdout!r}")
        elif loose is not None and reference.stdout != loose:
            failures.append(f"{path}: data differs from bzip2")
        try:
            python = bz2.decompress(slurp(source)) if os.path.getsize(source) else None  # Python reads no bytes as no data
        except Exception:  # noqa: BLE001 - the oracle's verdict is data
            python = None
        if (python is None) != (loose is None) or (loose is not None and python != loose):
            failures.append(f"{path}: Python bz2 disagrees")
        if expanded is None:
            reasons[strict.stdout.decode().strip()] += 1
            print(f"rejected  {os.path.relpath(path, roots[0])}: {strict.stdout.decode().strip()}"
                  f" [bzip2: {'reads it' if reference.returncode == 0 else 'rejects it'}]")
            continue
        counts["accepted, equal"] += 1
        counts["multi-stream"] += strict.stdout != b"streams 1\n"
        if len(expanded) <= 2 << 20:
            payloads.append(expanded)
        if expanded[257:262] == b"ustar":
            listing = run(tool, "--list", source)
            if listing.returncode:
                print(f"tar       {os.path.relpath(path, roots[0])}: {listing.stdout.decode().strip()}")
                counts["tar payload rejected"] += 1
                continue
            rows = [line.split("\t") for line in listing.stdout.decode().split("\n") if line]
            if [(r[5], r[0], int(r[3]), int(r[4], 16), r[6]) for r in rows] != tar_entries(expanded):
                failures.append(f"{path}: tar listing differs")
            counts["tar payload equal"] += 1
            counts["tar entries"] += len(rows)
    corpus_payloads = len(payloads)
    chance = random.Random(7)
    for size in (0, 1, 4, 255, 259, 99980, 99981, 100001, 900000, 1500000):
        payloads += [bytes(size), chance.randbytes(size), bytes(chance.choices(b"abcab \n", k=size)), (b"abc" * size)[:size]]
    for index, data in enumerate(payloads):
        spill(plain, data)
        for level in range(1, 10) if index >= corpus_payloads else (1, 9):
            made = run(tool, "--compress", plain, packed, str(level))
            ours = slurp(packed) if made.returncode == 0 else b""
            if ours != run("bzip2", f"-{level}", "-c", plain).stdout:
                failures.append(f"payload {len(data)} level {level}: output differs from bzip2")
            if ours != bz2.compress(data, level) or bz2.decompress(ours) != data:
                failures.append(f"payload {len(data)} level {level}: Python disagrees")
            counts["compressed, equal"] += 1
        for command in (["bzip2", "-t", packed], ["7z", "t", "-tbzip2", packed]):
            if run(*command).returncode:
                failures.append(f"payload {len(data)}: {command[0]} rejects the output")
print(dict(counts), "rejected:", dict(reasons))
print("\n".join(failures) or "no differences")
sys.exit(1 if failures else 0)
