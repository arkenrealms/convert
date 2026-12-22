#!/usr/bin/env python3
"""Independent oracle for the libarchive capsule (manual, not part of the build).

    python3 -I archive_oracle.py <tool> <scratch dir> [--uu <libarchive source>/libarchive/test] <file or dir>...

<tool> is the capsule's test executable (`--list <format> <file>`). --uu decodes libarchive's own
uuencoded archives into <scratch dir>/uu first. Every archive is read by the capsule and extracted by
independent programs (7z; unar for rar and lha, which 7z may lack; cpio; ar) into an empty directory;
paths, file bytes, symlink targets must agree. Prints counts, every typed rejection with the
oracle's verdict, and every difference. Nothing extracted is executed.
"""
import binascii, collections, os, re, shutil, subprocess, sys, tempfile, zlib

args = sys.argv[1:]
tool, scratch = os.path.abspath(args[0]), args[1]
roots = args[2:]
kinds = {".rar": "rar", ".cab": "cab", ".lha": "lha", ".lzh": "lha", ".lzs": "lha", ".cpio": "cpio", ".ar": "ar", ".a": "ar", ".deb": "ar", ".iso": "iso"}


def uudecode(path):
    out, inside = bytearray(), False
    for line in open(path, "rb"):
        if line.startswith(b"begin "):
            inside = True
        elif inside and line.startswith(b"end"):
            break
        elif inside and line.strip():
            try:
                out += binascii.a2b_uu(line)
            except binascii.Error:
                out += binascii.a2b_uu(line[: (((line[0] - 32) & 63) * 4 + 5) // 3])
    return bytes(out)


if roots and roots[0] == "--uu":
    source, target = roots[1], os.path.join(scratch, "uu")
    roots = roots[2:] + [target]
    os.makedirs(target, exist_ok=True)
    for name in sorted(os.listdir(source)):
        match = re.match(r"test_(?:read_format|compat|fuzz)_(rar5?|cab|lha|cpio|ar|iso9660|iso)\w*[.\w-]*\.uu$", name)
        if not match:
            continue
        kind = {"rar5": "rar", "iso9660": "iso"}.get(match[1], match[1])
        data = uudecode(os.path.join(source, name))
        if data[:2] == b"\x1f\x8b":
            data = zlib.decompressobj(31).decompress(data, 1 << 28)
        elif data[:2] == b"\x1f\x9d":
            data = subprocess.run(["gzip", "-dc"], input=data, capture_output=True).stdout
        with open(os.path.join(target, name[:-3].replace(".gz", "").replace(".Z", "") + "." + kind), "wb") as f:
            f.write(data)


def commands(kind, path, out):
    seven = ["7z", "x", "-y", "-snld", "-o" + out, "-p-", path]
    unar = ["unar", "-q", "-D", "-f", "-p", "", "-o", out, path]
    if kind == "rar":
        return [unar, seven]
    if kind == "lha":
        return [["lha", "xqfw=" + out, path], unar, seven]
    if kind == "cpio":
        return [["cpio", "-i", "-d", "-m", "--no-absolute-filenames", "--quiet", "-F", os.path.abspath(path)], seven]
    if kind == "ar":
        return [["ar", "x", "--output", out, path], seven]
    if kind == "cab":
        return [seven, ["cabextract", "-q", "-d", out, path]]
    return [["xorriso", "-osirrox", "on", "-overwrite", "on", "-abort_on", "NEVER", "-indev", path, "-extract", "/", out], seven]


def tree(root):
    found = {}
    for base, directories, names in os.walk(root):
        for name in directories + names:
            path = os.path.join(base, name)
            relative = os.path.relpath(path, root)
            if os.path.islink(path):
                found[relative] = ("symlink", os.readlink(path))
            elif os.path.isdir(path):
                found[relative] = ("directory", "")
            elif os.path.isfile(path):
                data = open(path, "rb").read()
                found[relative] = ("file", f"{len(data)}:{zlib.crc32(data):08x}")
    return found


files = []
for root in roots:
    if os.path.isfile(root):
        files.append(root)
    for base, _, names in os.walk(root):
        files += [os.path.join(base, n) for n in names if os.path.splitext(n)[1].lower() in kinds and os.path.isfile(os.path.join(base, n))]
counts, rejected, differences = collections.defaultdict(collections.Counter), collections.Counter(), []
for path in sorted(files):
    kind = kinds[os.path.splitext(path)[1].lower()]
    counts[kind]["archives"] += 1
    run = subprocess.run([tool, "--list", kind, path], capture_output=True, text=True, errors="surrogateescape", timeout=600)
    theirs = []
    with tempfile.TemporaryDirectory(dir=scratch) as temporary:
        for number, command in enumerate(commands(kind, path, "OUT")):
            out = os.path.join(temporary, str(number))
            os.mkdir(out)
            command = [part.replace("OUT", out) for part in command]
            if not shutil.which(command[0]):
                continue
            try:
                check = subprocess.run(command, capture_output=True, stdin=subprocess.DEVNULL, timeout=300, cwd=out)
                theirs.append((command[0], check.returncode, tree(out)))
            except (subprocess.TimeoutExpired, OSError) as error:
                theirs.append((command[0], -1, {}))
            subprocess.run(["chmod", "-R", "u+rwX", out])
    verdict = ", ".join(f"{name} {'reads it' if code == 0 else 'fails'}" for name, code, _ in theirs)
    if run.returncode:
        reason = run.stdout.strip() or f"exit {run.returncode}"
        rejected[kind + " " + reason.split(":")[0]] += 1
        counts[kind]["rejected"] += 1
        print(f"rejected {os.path.basename(path)}: {reason} [{verdict}]")
        if run.returncode != 1:
            differences.append(f"{path}: CRASH {run.returncode} {run.stderr[-500:]}")
        continue
    mine = {}
    for line in run.stdout.split("\n"):
        if line:
            what, _, _, size, crc, name, link = line.split("\t")
            mine[name] = (what, f"{size}:{crc}" if what == "file" else link)
    counts[kind]["entries"] += len(mine)

    def same(found):
        # Oracles create parent directories the archive does not list, and may turn a link into a small file.
        for name, value in mine.items():
            other = found.get(name)
            if other == value or (value[0] == "directory" and other and other[0] == "directory"):
                continue
            if value[0] == "symlink" and other and (other[0] == "file" or re.sub("/+", "/", other[1]).rstrip("/") == re.sub("/+", "/", value[1]).rstrip("/")):
                continue
            # unar turns hard links into symbolic ones beside the target.
            if value[0] == "file" and other and other[0] == "symlink" and found.get(os.path.normpath(os.path.join(os.path.dirname(name), other[1]))) == value:
                continue
            return f"{name}: mine {value}, oracle {other}"
        for name, value in found.items():
            if name not in mine and not (value[0] == "directory" and any(n.startswith(name + "/") for n in mine)):
                return f"{name}: only the oracle has it {value}"
        return ""

    results = {name: same(found) for name, code, found in theirs}
    agreeing = [name for name, text in results.items() if not text]
    if agreeing:
        counts[kind]["equal"] += 1
        counts[kind]["equal by " + "+".join(agreeing)] += 1
    elif not any(code == 0 for _, code, _ in theirs):
        counts[kind]["accepted, no oracle reads it"] += 1
        print(f"unchecked {os.path.basename(path)}: {len(mine)} entries [{verdict}] {results}")
    else:
        differences.append(f"{os.path.basename(path)}: {results} [{verdict}] {run.stderr.strip()}")
for kind, values in counts.items():
    print(kind, dict(values))
print("rejections:", dict(rejected))
print("\n".join(differences) or "no differences")
sys.exit(1 if differences else 0)
