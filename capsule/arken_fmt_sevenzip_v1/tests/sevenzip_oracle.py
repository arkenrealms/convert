#!/usr/bin/env python3
"""Manual oracle: compares the capsule with the 7z command line. Run with python3 -I.

  sevenzip_oracle.py TEST_EXECUTABLE corpus DIR...   every *.7z below DIR (and libarchive's .7z.uu)
  sevenzip_oracle.py TEST_EXECUTABLE generate        archives 7z creates, over a method matrix

Both list and extract each archive with 7z, compare it with --list, rewrite it with --rewrite and
make 7z test, list and extract the rewritten archive too.
"""
import binascii, collections, datetime, os, re, shutil, subprocess, sys, tempfile

exe = sys.argv[1]
env = dict(os.environ, TZ="UTC", LC_ALL="C.UTF-8")


def run(*args, **kw):
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, env=env, timeout=600, **kw)


def ours(path):
    lines = run(exe, "--list", path).stdout.decode("utf-8", "surrogateescape").split("\n")
    head = lines[0].split("\t")
    entries = {}
    for line in lines[1:]:
        if line:
            kind, mode, time, size, crc, name = line.split("\t", 5)
            entries[name] = (kind, int(mode, 8), None if time == "-" else int(time), int(size), int(crc, 16))
    return head, entries


def theirs(path):
    """7z's listing: name -> (kind, mode or None, mtime, size, crc or None)."""
    text = run("7z", "l", "-slt", "-ba", "-pwrong", path).stdout.decode("utf-8", "surrogateescape")
    entries = {}
    for block in text.split("\n\n"):
        fields = dict(line.split(" = ", 1) for line in block.split("\n") if " = " in line)
        if "Path" not in fields:
            continue
        attributes = fields.get("Attributes", "")
        unix = re.search(r"[-dlcbps][-rwxsStT]{9}$", attributes)
        kind = "D" if "D" in attributes.split(" ")[0] else "F"
        mode = None
        if unix:
            text_mode = unix.group()
            kind = {"d": "D", "l": "L", "-": "F"}.get(text_mode[0], "S")
            mode = sum(1 << (8 - i) for i, c in enumerate(text_mode[1:]) if c not in "-ST")
        time = None
        if fields.get("Modified"):
            stamp = fields["Modified"].split(".")[0]
            time = int((datetime.datetime.fromisoformat(stamp) - datetime.datetime(1970, 1, 1)).total_seconds())
        crc = fields.get("CRC")
        entries[fields["Path"]] = (kind, mode, time, int(fields.get("Size") or 0), int(crc, 16) if crc else None)
    return entries


def compare(a, b, what):
    assert set(a) == set(b), (what, "names", sorted(set(a) ^ set(b))[:4])
    for name, (kind, mode, time, size, crc) in a.items():
        k, m, t, s, c = b[name]
        assert kind == k, (what, name, "kind", kind, k)
        assert m is None or (mode & 0o777) == m, (what, name, "mode", oct(mode), oct(m))
        assert time == t, (what, name, "time", time, t)
        assert size == s, (what, name, "size", size, s)
        assert c is None or crc == c, (what, name, "crc")


def extracted(path, entries, what):
    """Extracts with 7z and compares every file's bytes by CRC."""
    out = tempfile.mkdtemp(dir=work)
    try:
        result = run("7z", "x", "-y", "-snl", "-o" + out, path)
        for name, (kind, _, _, size, crc) in entries.items():
            full = os.path.join(out, name)
            if kind == "L":
                assert os.path.islink(full), (what, name, "not a link", result.stdout[-300:])
                data = os.readlink(full).encode()
            elif kind == "D":
                assert os.path.isdir(full), (what, name, "not a directory")
                continue
            else:
                with open(full, "rb") as handle:
                    data = handle.read()
            assert len(data) == size and binascii.crc32(data) == crc, (what, name, "extracted content")
    finally:
        run("chmod", "-R", "u+rwx", out)
        shutil.rmtree(out)


def check(path, tally):
    head, entries = ours(path)
    if head[0] == "FAIL":
        tested = run("7z", "t", "-pwrong", path)
        tally["refused: " + head[1] + (" (7z accepts)" if tested.returncode == 0 else "")] += 1
        return head
    special = int(re.search(r"special=(\d+)", head[2]).group(1))
    listed = {n: e for n, e in theirs(path).items() if e[0] != "S"}
    unnamed = int(re.search(r"unnamed=(\d+)", head[2]).group(1))
    if unnamed == 1 and len(listed) == 1:
        listed = {"data": next(iter(listed.values()))}  # 7z invents a name from the file name
    if unnamed > 1:
        listed = entries  # 7z gives every entry the same invented name
    compare(entries, listed, "source")
    unsupported = b"Unsupported Method" in run("7z", "t", path).stdout  # RISCV needs 7-Zip 24
    if not unnamed and not special and not unsupported:
        extracted(path, entries, "source")
    level = str(sum(map(ord, os.path.basename(path))) % 10)
    copy = os.path.join(work, "copy.7z")
    result = run(exe, "--rewrite", path, copy, level)
    assert result.returncode == 0, ("rewrite", result.stdout)
    again = ours(copy)[1]
    assert {n: (k, t, s, c) for n, (k, m, t, s, c) in again.items()} == {n: (k, t, s, c) for n, (k, m, t, s, c) in entries.items()}, "rewrite changed content"
    assert run("7z", "t", copy).returncode == 0, "7z t refuses the rewritten archive"
    compare(again, theirs(copy), "rewritten")
    extracted(copy, again, "rewritten")
    tally["identical" + (" (listing only: 7z lacks the method)" if unsupported else "")] += 1
    return head


def corpus(directories):
    tally, bad = collections.Counter(), 0
    for directory in directories:
        for root, _, names in sorted(os.walk(directory)):
            for name in sorted(names):
                path = os.path.join(root, name)
                if name.endswith(".7z.uu"):
                    with open(path, "rb") as handle:
                        lines = handle.read().split(b"\n")
                    start = next(i for i, line in enumerate(lines) if line.startswith(b"begin "))
                    data = b"".join(binascii.a2b_uu(line) for line in lines[start + 1:lines.index(b"end")])
                    path = os.path.join(work, name[:-3])
                    with open(path, "wb") as handle:
                        handle.write(data)
                elif not (name.endswith(".7z") or ".7z." in name):
                    continue
                try:
                    head = check(path, tally)
                    print("\t".join([os.path.relpath(os.path.join(root, name), directory)] + head))
                except Exception as error:  # report every mismatch, then fail
                    bad += 1
                    print("MISMATCH", os.path.join(root, name), repr(error)[:400])
    for key, value in sorted(tally.items()):
        print(value, key)
    print("mismatches:", bad)
    return bad


def generate():
    tree = os.path.join(work, "tree")
    os.makedirs(tree + "/a/b/c")
    os.makedirs(tree + "/void")
    shutil.copy("/usr/bin/env", tree + "/a/program")
    with open(shutil.which("cmake"), "rb") as source, open(tree + "/a/large-program", "wb") as target:
        source.seek(4096)
        target.write(source.read(1500000))
    with open(tree + "/a/b/random", "wb") as handle:
        handle.write(os.urandom(300000))
    with open(tree + "/a/b/c/text \u4e2d\u6587 \U0001F600.txt", "w") as handle:
        handle.writelines("row %d;%d\n" % (i, i * i) for i in range(20000))
    open(tree + "/empty", "w").close()
    os.symlink("a/b/random", tree + "/link")
    methods = ["-m0=lzma2", "-m0=lzma", "-m0=ppmd", "-m0=copy", "-mx=9 -m0=ppmd", "-mx=9", "-mx=1", "-mx=0", "-m0=bcj2 -m1=lzma2 -m2=lzma -m3=lzma -mb0:1 -mb0s1:2 -mb0s2:3",
               "-mf=bcj2", "-m0=bcj -m1=lzma", "-m0=bcj -m1=ppmd", "-m0=bcj -m1=copy", "-m0=delta:4 -m1=lzma2", "-m0=delta:4 -m1=bcj -m2=lzma2",
               "-m0=arm -m1=lzma2", "-m0=armt -m1=lzma2", "-m0=arm64 -m1=lzma2", "-m0=ppc -m1=lzma2", "-m0=sparc -m1=lzma2", "-m0=ia64 -m1=lzma2",
               "-m0=swap2 -m1=lzma2", "-m0=swap4 -m1=lzma2", "-m0=lzma -m1=lzma2", "-m0=deflate", "-m0=deflate64", "-m0=bzip2", "-psecret", "-psecret -mhe=on"]
    tally, bad = collections.Counter(), 0
    for method in methods:
        for extra in ["-ms=on", "-ms=off", "-ms=off -mhc=off -mtc=on -mta=on"]:
            path = os.path.join(work, "generated.7z")
            if os.path.exists(path):
                os.remove(path)
            made = run("7z", "a", "-snl", *method.split(), *extra.split(), path, ".", cwd=tree)
            if made.returncode:
                print("7z cannot create", method, extra, made.stdout.decode()[-200:].strip())
                continue
            try:
                print(method, extra, *check(path, tally))
            except Exception as error:
                bad += 1
                print("MISMATCH", method, extra, repr(error)[:400])
    print(dict(tally), "mismatches:", bad)
    return bad


work = tempfile.mkdtemp(prefix="sevenzip-oracle-")
try:
    status = corpus(sys.argv[3:]) if sys.argv[2] == "corpus" else generate()
finally:
    run("chmod", "-R", "u+rwx", work)
    shutil.rmtree(work)
sys.exit(1 if status else 0)
