#!/usr/bin/env python3
"""Independent oracle for the zstd capsule (not part of the build; needs python-zstandard and the zstd CLI).

    python3 -I zstd_oracle.py <test executable> read <corpus dir>...    every *.zst / *.tzst below
    python3 -I zstd_oracle.py <test executable> write <plain file>...   both directions over a matrix of writers
    python3 -I zstd_oracle.py <test executable> tar <file.tar.zst>...   registry route against tarfile

read: the capsule, `zstd -dc` and python-zstandard must return the same bytes, or the capsule must give a typed
rejection, which is printed with the oracles' verdicts.
"""
import collections, io, os, subprocess, sys, tarfile, tempfile, zlib
import zstandard

tool, mode, inputs = sys.argv[1], sys.argv[2], sys.argv[3:]
counts, failures = collections.Counter(), []
scratch = tempfile.TemporaryDirectory()
out = os.path.join(scratch.name, "out")


def capsule(*arguments):
    if os.path.exists(out):
        os.remove(out)
    run = subprocess.run([tool, *arguments, out], capture_output=True, text=True)
    if run.returncode not in (0, 1):
        failures.append(f"{arguments}: exit {run.returncode} {run.stderr[-200:]}")
    return (open(out, "rb").read() if run.returncode == 0 else None), run.stdout.strip()


def cli(*arguments, data=None):
    run = subprocess.run(["zstd", "-q", *arguments], input=data, capture_output=True)
    return run.stdout if run.returncode == 0 else None


def python(data):
    try:
        with zstandard.ZstdDecompressor(max_window_size=1 << 31).stream_reader(io.BytesIO(data), read_across_frames=True) as reader:
            return reader.read()
    except zstandard.ZstdError:
        return None


if mode == "read":
    for root in inputs:
        for base, _, names in sorted(os.walk(root)):
            for name in sorted(names):
                if not name.lower().endswith((".zst", ".tzst")):
                    continue
                path = os.path.join(base, name)
                counts["files"] += 1
                mine, reason = capsule("--expand", path)
                data = open(path, "rb").read()
                theirs = (cli("-dc", "--memory=512MB", path), python(data))
                if mine is None:
                    counts["rejected " + reason] += 1
                    if reason != "dictionary_required" or theirs != (None, None):
                        print(f"rejected {name}: {reason} [zstd {'rejects' if theirs[0] is None else 'reads'}, python {'rejects' if theirs[1] is None else 'reads'}]")
                elif (mine, mine) != theirs:
                    failures.append(f"{path}: differs, zstd {mine == theirs[0]}, python {mine == theirs[1]}")
                else:
                    counts["equal"] += 1
elif mode == "write":
    for path in inputs:
        data = open(path, "rb").read()
        for level in (1, 3, 9, 19) if len(data) < 1 << 22 else (1, 3):
            made, reason = capsule("--pack", str(level), path)
            good = made is not None and cli("-dc", "--no-progress", data=made) == data and zstandard.ZstdDecompressor().decompress(made) == data
            good = good and zstandard.frame_content_size(made) == len(data) and zstandard.get_frame_parameters(made).has_checksum
            counts["written, equal" if good else "written, BAD"] += 1
            if not good:
                failures.append(f"{path}: level {level} {reason}")
        writers = {" ".join(a): cli(*a, "-c", path) for a in (["-1"], ["--fast=20"], ["-3", "--no-check"], ["-7", "--long=27"], ["-T4", "-B600000"],
            ["--rsyncable", "-T2"], ["-5", "--target-compressed-block-size=1500"], ["--ultra", "-22"], ["--no-content-size"], ["--zstd=wlog=12,strat=8"])}
        writers["pipe"] = cli("-c", data=data)
        writers["pzstd"] = subprocess.run(["pzstd", "-q", "-p", "3", "-c", path], capture_output=True).stdout
        writers["cat"] = writers["-1"] + writers["pipe"] + writers["pzstd"]
        chunked = zstandard.ZstdCompressor(level=6, write_checksum=True).compressobj()
        parts = [chunked.compress(data[i:i + 70001]) + chunked.flush(zstandard.COMPRESSOBJ_FLUSH_BLOCK) for i in range(0, len(data), 70001)]
        writers["python flushed"] = b"".join(parts) + chunked.flush()
        source = os.path.join(scratch.name, "in.zst")
        for name, made in writers.items():
            with open(source, "wb") as f:
                f.write(made)
            back, reason = capsule("--expand", source)
            good = back == (data * 3 if name == "cat" else data)
            counts["read back, equal" if good else "read back, BAD"] += 1
            if not good:
                failures.append(f"{path}: writer {name}: {reason}")
        # A raw-content dictionary leaves no identifier in the frame; it must never decode to something else.
        if len(data) > 5000:
            made = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(data[:4000], dict_type=zstandard.DICT_TYPE_RAWCONTENT), write_checksum=True).compress(data)
            with open(source, "wb") as f:
                f.write(made)
            back, reason = capsule("--expand", source)
            counts["raw dictionary: " + (reason if back is None else "unused by the frame" if back == data else "BAD")] += 1
            if back not in (None, data):
                failures.append(f"{path}: raw dictionary frame decoded to other bytes")
else:
    def entries(data):
        items, seen = [], {}
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:") as archive:
            for m in archive:
                if m.islnk():
                    item = (m.name,) + seen[m.linkname][1:]
                elif m.isfile():
                    item = (m.name, "file", int(m.mtime // 1), zlib.crc32(archive.extractfile(m).read()), "")
                else:
                    item = (m.name, "directory" if m.isdir() else "symlink", int(m.mtime // 1), 0, m.linkname)
                seen[m.name] = item
                items.append(item)
        return items
    for path in inputs:
        counts["files"] += 1
        mine, report = capsule("--to-tar", path)
        print(os.path.basename(path), report)
        if mine is None:
            counts["rejected " + report.split(":")[0]] += 1
            continue
        a, b = entries(cli("-dc", "--memory=512MB", path)), entries(mine)
        counts["entries"] += len(a)
        if a != b:
            failures.append(f"{path}: listing differs: {next(((x, y) for x, y in zip(a, b) if x != y), 'length')}")
        else:
            counts["equal"] += 1
print(dict(counts))
print("\n".join(failures) or "no differences")
sys.exit(1 if failures else 0)
