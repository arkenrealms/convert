#!/usr/bin/env python3
"""Independent oracle for the tar, zip and gzip capsules (not part of the build).

    python3 -I archive_oracle.py <tool> tar|zip|gzip <corpus dir or file>...

<tool> is the capsule's test executable (`--list`, `--rewrite`). Every readable source is listed
by the capsule and by Python's standard library and must agree entry by entry (path, kind, mode,
time, size, CRC-32); then the capsule's own output must read back identically in Python and pass
the command-line tools. Prints counts and every typed rejection.
"""
import collections, gzip, os, stat, subprocess, sys, tarfile, tempfile, zipfile, zlib

tool, kind, roots = sys.argv[1], sys.argv[2], sys.argv[3:]
suffixes = {"tar": (".tar",), "zip": (".zip", ".jar", ".whl", ".docx", ".xlsx", ".epub", ".odt", ".apk", ".nupkg", ".cbz", ".pptx"),
            "gzip": (".gz", ".tgz")}[kind]


def entry(path, kind, mode, mtime, size, crc, link):
    return (path, kind, mode, mtime, size, crc, link)


def tar_entries(fileobj):
    out, seen = [], {}
    with tarfile.open(fileobj=fileobj, mode="r:") as archive:
        for m in archive:
            name = m.name
            mtime = int(m.mtime // 1)
            if m.islnk():
                previous = seen.get(m.linkname)
                if previous is None:
                    continue
                item = entry(name, previous[1], m.mode & 0o7777, mtime, previous[4], previous[5], previous[6])
            elif m.isfile():
                data = archive.extractfile(m).read()
                item = entry(name, "file", m.mode & 0o7777, mtime, len(data), zlib.crc32(data), "")
            elif m.isdir():
                item = entry(name, "directory", m.mode & 0o7777, mtime, 0, 0, "")
            elif m.issym():
                item = entry(name, "symlink", m.mode & 0o7777, mtime, 0, 0, m.linkname)
            else:
                continue
            seen[name] = item
            out.append(item)
    return out


def zip_entries(path):
    out = []
    with zipfile.ZipFile(path) as archive:
        for i in archive.infolist():
            data = archive.read(i)
            mode = i.external_attr >> 16 if i.create_system in (3, 19) else 0
            form = stat.S_IFMT(mode)
            if form == stat.S_IFLNK:
                out.append(entry(i.filename, "symlink", mode & 0o7777, None, 0, 0, data.decode()))
            elif i.is_dir():
                out.append(entry(i.filename.rstrip("/"), "directory", mode & 0o7777, None, 0, 0, ""))
            elif form in (0, stat.S_IFREG):
                out.append(entry(i.filename, "file", mode & 0o7777, None, len(data), zlib.crc32(data), ""))
    return out


def listing(path):
    run = subprocess.run([tool, "--list", path], capture_output=True, text=True, errors="surrogateescape")
    if run.returncode:
        return None, run.stdout.strip()
    out = []
    for line in run.stdout.split("\n"):
        if not line:
            continue
        kind_, mode, mtime, size, crc, path_, link = line.split("\t")
        out.append(entry(path_, kind_, int(mode, 8), None if mtime == "-" else int(mtime), int(size), int(crc, 16), link))
    return out, ""


def without_time(items):
    return [i[:3] + (None,) + i[4:] for i in items]


def explicit_mode(item):  # what a writer stores for an unknown mode
    path, kind_, mode, mtime, size, crc, link = item
    return (path, kind_, mode or {"file": 0o644, "directory": 0o755, "symlink": 0o777}[kind_], mtime or 0, size, crc, link)


files = []
for root in roots:
    if os.path.isfile(root):
        files.append(root)
    for base, _, names in os.walk(root):
        files += [os.path.join(base, n) for n in names if n.lower().endswith(suffixes)]
counts, rejected, failures = collections.Counter(), collections.Counter(), []
for path in sorted(files):
    counts["files"] += 1
    mine, reason = listing(path)
    try:
        if kind == "tar":
            with open(path, "rb") as f:
                theirs = tar_entries(f)
        elif kind == "zip":
            theirs = zip_entries(path)
        else:
            theirs = gzip.open(path).read()
    except Exception as error:  # noqa: BLE001 - the oracle's verdict is data
        theirs = error
    if mine is None:
        rejected[reason.split(":")[0]] += 1
        print(f"rejected  {os.path.basename(path)}: {reason} [oracle: {'error ' + type(theirs).__name__ if isinstance(theirs, Exception) else 'reads it'}]")
        continue
    if isinstance(theirs, Exception):
        counts["accepted, oracle fails"] += 1
        print(f"oracle    {os.path.basename(path)}: {type(theirs).__name__}: {theirs}")
        continue
    if kind == "gzip":
        import io
        if mine and mine[0][0] != "data" or len(mine) != 1:
            try:
                expected = tar_entries(io.BytesIO(theirs))
            except tarfile.TarError:
                expected = [entry(mine[0][0], "file", 0, mine[0][3], len(theirs), zlib.crc32(theirs), "")]
        else:
            expected = [entry("data", "file", 0, mine[0][3], len(theirs), zlib.crc32(theirs), "")]
        same = expected == mine
    else:
        same = theirs == mine if kind == "tar" else without_time(mine) == theirs
    if not same:
        failures.append(f"{path}: listing differs")
        for a, b in zip(theirs if kind != "gzip" else expected, mine):
            if a != b and (kind == "tar" or without_time([a]) != without_time([b])):
                failures.append(f"   oracle {a}\n   mine   {b}")
                break
        continue
    counts["accepted, equal"] += 1
    counts["entries"] += len(mine)
    with tempfile.TemporaryDirectory() as scratch:
        out = os.path.join(scratch, "out." + {"tar": "tar", "zip": "zip", "gzip": "gz"}[kind])
        run = subprocess.run([tool, "--rewrite", path, out], capture_output=True, text=True)
        if run.returncode:
            failures.append(f"{path}: rewrite failed {run.stdout.strip()}")
            continue
        if kind == "tar":
            with open(out, "rb") as f:
                back = tar_entries(f)
            ok = back == [explicit_mode(i) for i in mine]
            commands = [["tar", "-tf", out], ["7z", "t", "-ttar", out]]
        elif kind == "zip":
            back = zip_entries(out)
            ok = back == [explicit_mode(i)[:3] + (None,) + i[4:] for i in mine]
            commands = [["unzip", "-tqq", out], ["7z", "t", "-tzip", out]] if mine else []
        else:
            data = gzip.open(out).read()
            if len(mine) == 1 and mine[0][1] == "file":
                ok = (len(data), zlib.crc32(data)) == mine[0][4:6]
            else:
                ok = tar_entries(io.BytesIO(data)) == [explicit_mode(i) for i in mine]
            commands = [["gzip", "-t", out], ["7z", "t", "-tgzip", out]]
        for command in commands:
            check = subprocess.run(command, capture_output=True, text=True, errors="replace")
            if check.returncode:
                ok = False
                failures.append(f"{path}: {' '.join(command[:2])} rejects the output: {check.stdout[-300:]}{check.stderr[-300:]}")
        if not ok:
            failures.append(f"{path}: written archive differs")
        else:
            counts["rewritten, equal"] += 1
print(dict(counts), "rejected:", dict(rejected))
print("\n".join(failures) or "no differences")
sys.exit(1 if failures else 0)
