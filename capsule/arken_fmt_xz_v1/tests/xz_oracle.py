#!/usr/bin/env python3
"""Independent oracle for the xz capsule (not part of the build).

    python3 -I xz_oracle.py <tool> corpus <dir or file>...   read real files, compare with xz and Python
    python3 -I xz_oracle.py <tool> matrix [rounds]           seeded encoder parameters, both directions

<tool> is the capsule's test executable. In `corpus` every file is expanded by the capsule, by the
xz command and by Python's lzma module; the bytes must agree, tar payloads must list like Python's
tarfile, and the capsule's own files (every payload, both containers) must expand in xz, Python, 7z
and, for .lzma, the LZMA SDK's lzma_alone when installed. `matrix` compresses seeded data with random
filter chains, checks, block sizes and literal properties. Prints counts and every disagreement.
"""
import collections, io, lzma, os, random, shutil, subprocess, sys, tarfile, tempfile, zlib

tool, mode, rest = sys.argv[1], sys.argv[2], sys.argv[3:]
counts, rejected, failures = collections.Counter(), collections.Counter(), []
scratch = tempfile.mkdtemp()
source, packed, unpacked = (os.path.join(scratch, n) for n in ("source", "packed", "unpacked"))
FORMAT = {"xz": lzma.FORMAT_XZ, "lzma": lzma.FORMAT_ALONE}


def run(*command):
    return subprocess.run(command, capture_output=True)


def mine(kind, path):
    result = run(tool, "--unpack", kind, path, unpacked)
    if result.returncode:
        return None, result.stdout.decode().strip() or f"CRASH {result.returncode}"
    with open(unpacked, "rb") as f:
        return f.read(), ""


def python(kind, data):
    try:  # lzma.decompress ignores data after the last stream; xz decides about that
        return lzma.decompress(data, FORMAT[kind])
    except (lzma.LZMAError, EOFError):
        return None


def written(name, data):  # the capsule's own files must read back everywhere
    with open(source, "wb") as f:
        f.write(data)
    for kind in FORMAT:
        for preset in (0, 6, 9) if len(data) < 1 << 20 else (1,):
            made = run(tool, "--pack", kind, str(preset), source, packed)
            if made.returncode:
                failures.append(f"{name}: cannot write {kind}: {made.stdout}")
                continue
            with open(packed, "rb") as f:
                stream = f.read()
            readers = {"xz": run("xz", f"--format={kind}", "-dc", packed).stdout == data, "python": python(kind, stream) == data}
            if kind == "xz" and shutil.which("7z") and data:
                readers["7z"] = run("7z", "e", "-so", "-txz", packed).stdout == data
            if kind == "lzma" and shutil.which("lzma_alone") and data:
                run("lzma_alone", "d", packed, unpacked)
                with open(unpacked, "rb") as f:
                    readers["lzma_alone"] = f.read() == data
            for reader, ok in readers.items():
                counts[f"written {kind}, {reader} agrees"] += ok
                if not ok:
                    failures.append(f"{name}: {reader} disagrees with written {kind} preset {preset}")


def tar_listing(data):
    out = []
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:") as archive:
        for m in archive:
            body = archive.extractfile(m).read() if m.isfile() else b""
            out.append(("file" if m.isfile() else "directory" if m.isdir() else "symlink", len(body), f"{zlib.crc32(body):08x}" if m.isfile() else "0" * 8, m.name))
    return out


if mode == "corpus":
    files = [r for r in rest if os.path.isfile(r)]
    for root in rest:
        for base, _, names in os.walk(root):
            files += [os.path.join(base, n) for n in names if n.lower().endswith((".xz", ".txz", ".lzma", ".tlz"))]
    for path in sorted(files):
        kind = "lzma" if path.lower().endswith((".lzma", ".tlz")) else "xz"
        name = os.path.relpath(path, os.path.commonpath(rest) if len(rest) == 1 else "/")
        counts[f"{kind} files"] += 1
        data, reason = mine(kind, path)
        tool_run = run("xz", f"--format={kind}", "-dc", path)
        theirs = tool_run.stdout if tool_run.returncode == 0 else None
        with open(path, "rb") as f:
            second = python(kind, f.read())
        if data is None:
            rejected[reason] += 1
            agreement = "both reject" if theirs is None else "ONLY XZ READS IT"
            counts[f"{kind} {agreement}"] += 1
            print(f"rejected  {name}: {reason} [xz: {tool_run.stderr.decode(errors='replace').strip().split(': ')[-1] or 'reads it'}]")
            continue
        if theirs is None:
            counts[f"{kind} only the capsule reads it"] += 1
            print(f"extra     {name}: {len(data)} bytes [xz: {tool_run.stderr.decode(errors='replace').strip().split(': ')[-1]}, python: {'equal' if second == data else 'fails' if second is None else 'DIFFERS'}]")
            continue
        if data != theirs or (second is not None and second != data):
            failures.append(f"{name}: bytes differ")
            continue
        counts[f"{kind} equal bytes"] += 1
        listing = run(tool, "--list", kind, path)
        lines = [tuple(l.split("\t")) for l in listing.stdout.decode(errors="surrogateescape").splitlines()]
        try:
            expected = tar_listing(data)
        except tarfile.TarError:
            expected = None
        if listing.returncode:
            counts["tar payload refused"] += 1
            print(f"payload   {name}: {listing.stdout.decode().strip()}")
        elif expected:
            same = [(k, int(s), c, n) for k, s, c, n in lines] == expected
            counts["tar payloads equal"] += same
            if not same:
                failures.append(f"{name}: tar listing differs")
        if len(data) < 8 << 20:
            written(name, data)
else:
    rng = random.Random(20261222)
    bcj = {"X86": 1, "POWERPC": 4, "IA64": 16, "ARM": 4, "ARMTHUMB": 2, "SPARC": 4}
    with open(sys.executable, "rb") as f:
        code = f.read(1 << 22)
    for index in range(int(rest[0]) if rest else 300):
        size = rng.choice((0, 1, 100, 5000, 70000, 300000))
        kind_of_data = rng.randrange(3)
        data = code[(at := rng.randrange(len(code) - size)):at + size] if kind_of_data == 0 else rng.randbytes(size) if kind_of_data == 1 else bytes(rng.choices(b"abcd\0", k=size))
        lc = rng.randrange(5)
        last = {"dict_size": rng.choice((4096, 5000, 65536, 1 << 20, 3 << 20)), "lc": lc, "lp": rng.randrange(5 - lc), "pb": rng.randrange(5),
                "mode": rng.choice((lzma.MODE_FAST, lzma.MODE_NORMAL)), "nice_len": rng.randrange(5, 274),
                "mf": rng.choice((lzma.MF_HC3, lzma.MF_HC4, lzma.MF_BT2, lzma.MF_BT3, lzma.MF_BT4))}
        chain = []
        for _ in range(rng.randrange(4)):
            chosen = rng.choice([*bcj, "DELTA"])
            chain.append({"id": lzma.FILTER_DELTA, "dist": rng.randrange(1, 257)} if chosen == "DELTA" else {"id": getattr(lzma, "FILTER_" + chosen)})
        parts, expected = [], b""
        for _ in range(rng.randrange(1, 4)):
            check = rng.choice((lzma.CHECK_NONE, lzma.CHECK_CRC32, lzma.CHECK_CRC64, lzma.CHECK_SHA256))
            parts.append(lzma.compress(data, lzma.FORMAT_XZ, check, filters=chain + [{"id": lzma.FILTER_LZMA2, **last}]) + bytes(4 * rng.randrange(3)))
            expected += data
        if rng.randrange(3) == 0:
            with open(source, "wb") as f:
                f.write(data)
            parts.append(run("xz", f"-T{rng.randrange(1, 3)}", f"--block-size={rng.randrange(1000, 100000)}", f"-{rng.randrange(7)}", "-c", source).stdout)
            expected += data
        for kind, stream, want in (("xz", b"".join(parts), expected), ("lzma", lzma.compress(data, lzma.FORMAT_ALONE, filters=[{"id": lzma.FILTER_LZMA1, **last}]), data)):
            with open(source, "wb") as f:
                f.write(stream)
            got, reason = mine(kind, source)
            counts[f"{kind} read equal"] += got == want
            if got != want:
                failures.append(f"round {index} {kind}: {reason or 'bytes differ'} {chain} {last}")
        if shutil.which("lzma_alone") and data:
            with open(unpacked, "wb") as f:
                f.write(data)
            run("lzma_alone", "e", unpacked, source, f"-d{rng.randrange(12, 24)}", f"-lc{last['lc']}", f"-lp{last['lp']}", f"-pb{last['pb']}", *(["-eos"] if index % 2 else []))
            got, reason = mine("lzma", source)
            counts["LZMA SDK file read equal"] += got == data
            if got != data:
                failures.append(f"round {index} LZMA SDK: {reason or 'bytes differ'}")
        if index % 5 == 0:
            written(f"round {index}", data)
shutil.rmtree(scratch)
print("\n".join(f"{k}: {v}" for k, v in sorted(counts.items())))
print("rejected:", dict(rejected))
print("\n".join(failures) or "no differences")
sys.exit(1 if failures else 0)
