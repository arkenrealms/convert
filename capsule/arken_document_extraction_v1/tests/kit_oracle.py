"""Independent checks of the document kit against zipfile, zlib, expat, unzip, zip and 7z.

usage: kit_oracle.py KIT_TESTS_EXECUTABLE [CORPUS_FILE_OR_DIRECTORY ...]
Without a corpus only self-made archives are checked. Corpus files are only read.
"""
import collections
import io
import os
import random
import shutil
import subprocess
import sys
import tempfile
from xml.parsers import expat

try:
    import zipfile
    import zlib
except ImportError:
    sys.exit(77)

EXE = os.path.abspath(sys.argv[1])
XML_SUFFIXES = (".xml", ".rels", ".opf", ".xhtml")
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


def run(*args, cwd=None):
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=cwd, stdin=subprocess.DEVNULL)


def canonical(data):
    out = []

    def name(qualified):
        uri, bar, local = qualified.rpartition("\x1f")
        return uri + "|" + local

    def start(tag, attributes):
        out.append("\n(" + name(tag))
        out.extend(sorted(("\n@%s=%s" % (name(k), v) for k, v in attributes.items()), key=lambda s: s.encode()))
        out.append("\n-")

    parser = expat.ParserCreate(namespace_separator="\x1f")
    parser.buffer_text = True
    parser.StartElementHandler = start
    parser.EndElementHandler = lambda tag: out.append("\n)\n-")
    parser.CharacterDataHandler = out.append
    parser.Parse(data, True)
    return zlib.crc32("".join(out).encode())


def compare(path, label, counts=None):
    """Kit listing of an archive equals zipfile's; XML members equal expat's view."""
    result = run(EXE, "list", path)
    lines = result.stdout.decode("utf-8", "replace").split("\n")
    if result.returncode == 3:
        return lines[-2].split()[-1]
    check(result.returncode == 0, "%s: list exit %d" % (label, result.returncode))
    got = [line[len("member "):].split("\t") for line in lines if line.startswith("member ")]
    with zipfile.ZipFile(path) as archive:
        infos = archive.infolist()
        check(len(infos) == len(got), "%s: member count" % label)
        for info, fields in zip(infos, got):
            data = archive.read(info)
            # zipfile decodes unflagged names as cp437; the kit reads UTF-8 bytes.
            name = info.filename
            if not info.flag_bits & 0x800:
                name = name.encode("cp437").decode("utf-8")
            check(fields[:3] == [name, str(len(data)), str(zlib.crc32(data))], "%s: member %r" % (label, name))
            if counts is not None:
                counts["members"] += 1
            if not name.endswith(XML_SUFFIXES):
                continue
            try:
                want = str(canonical(data))
            except expat.ExpatError:
                want = "malformed"
            if fields[3].startswith("xml_"):
                if counts is not None:
                    counts["XML " + fields[3] + (" (expat too)" if want == "malformed" else "")] += 1
            else:
                check(fields[3] == want, "%s: XML tree of %r" % (label, name))
                if counts is not None:
                    counts["XML trees equal"] += 1
    return None


def external_tests(path, label):
    with zipfile.ZipFile(path) as archive:
        check(archive.testzip() is None, label + ": zipfile.testzip")
    if shutil.which("unzip"):
        result = run("unzip", "-tqq", path)
        check(result.returncode == 0, label + ": unzip -t " + result.stdout.decode("utf-8", "replace")[:300])
    if shutil.which("7z"):
        result = run("7z", "t", "-bd", path)
        check(result.returncode == 0 and b"Warnings" not in result.stdout, label + ": 7z t")
    if shutil.which("zip"):
        check(run("zip", "-T", path).returncode == 0, label + ": zip -T")


def contents():
    rng = random.Random(7)
    markup = "".join("<p id='%d'>line %d</p>\n" % (i, rng.randrange(1000)) for i in range(4000)).encode()
    return {
        "a.txt": b"hello\n",
        "empty": b"",
        "dir/markup.xml": b"<?xml version='1.0'?>\n<r xmlns:q='urn:q' q:z='a&#10;b'>" + markup + b"</r>",
        "dir/deep/noise.bin": bytes(rng.randrange(256) for _ in range(50000)),
        "zeros": bytes(300000),
        "d\u00e9j\u00e0/\u65e5\u672c \U0001f600.xml": "<\u00e9t\u00e9 a='\u65e5'>\r\n]]&gt;<![CDATA[<x>]]></\u00e9t\u00e9>".encode(),
    }


def main():
    work = tempfile.mkdtemp(prefix="arken-kit-")
    try:
        sample = os.path.join(work, "sample.zip")
        check(run(EXE, "emit", sample).returncode == 0, "emit")
        external_tests(sample, "writer sample")
        check(compare(sample, "writer sample") is None, "writer sample reads back")
        with zipfile.ZipFile(sample) as archive:
            infos = archive.infolist()
            check(all(i.date_time == (1980, 1, 1, 0, 0, 0) and not i.extra for i in infos), "timestamps and extras")
            check("OEBPS/\u00e9t\u00e9 \u65e5\u672c.xhtml" in archive.namelist(), "UTF-8 name decoded by zipfile")

        files = contents()
        tree = os.path.join(work, "tree")
        for name, data in files.items():
            path = os.path.join(tree, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as out:
                out.write(data)
        archives = []
        for level in (None, 1, 6, 9):
            path = os.path.join(work, "python-%s.zip" % level)
            method = zipfile.ZIP_STORED if level is None else zipfile.ZIP_DEFLATED
            with zipfile.ZipFile(path, "w", method, compresslevel=level) as archive:
                for name, data in files.items():
                    archive.writestr(name, data)
            archives.append(path)

        class Unseekable(io.RawIOBase):
            """Forces zipfile to write data descriptors."""

            def __init__(self, path):
                self.file = open(path, "wb")

            def writable(self):
                return True

            def write(self, data):
                return self.file.write(data)

            def close(self):
                self.file.close()

        path = os.path.join(work, "python-stream.zip")
        stream = Unseekable(path)
        with zipfile.ZipFile(stream, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, data in files.items():
                archive.writestr(name, data)
        stream.close()
        archives.append(path)
        environment = dict(os.environ, LC_ALL="C.UTF-8")
        if shutil.which("zip"):
            for level in ("-0", "-1", "-9"):
                path = os.path.join(work, "infozip%s.zip" % level)
                done = subprocess.run(["zip", "-qr", level, path, "."], cwd=tree, env=environment)
                check(done.returncode == 0, "zip " + level)
                archives.append(path)
        if shutil.which("7z"):
            for level in ("-mx0", "-mx1", "-mx9"):
                path = os.path.join(work, "7z%s.zip" % level)
                done = subprocess.run(["7z", "a", "-bd", "-tzip", "-mcu=on", level, path, "."], cwd=tree, env=environment,
                                      stdout=subprocess.DEVNULL)
                check(done.returncode == 0, "7z " + level)
                archives.append(path)
        for path in archives:
            label = os.path.basename(path)
            error = compare(path, label)
            check(error is None, "%s: refused with %s" % (label, error))
            rewritten = path + ".rewritten.zip"
            check(run(EXE, "rewrite", path, rewritten).returncode == 0, label + ": rewrite")
            external_tests(rewritten, label + " rewritten")
            with zipfile.ZipFile(rewritten) as archive:
                got = {i.filename: archive.read(i) for i in archive.infolist() if not i.is_dir()}
            check(got == files, label + ": rewritten contents")

        source, target = os.path.join(work, "plain"), os.path.join(work, "packed")
        for name, data in files.items():
            with open(source, "wb") as out:
                out.write(data)
            check(run(EXE, "deflate", source, target).returncode == 0, "deflate " + name)
            with open(target, "rb") as file:
                packed = file.read()
            inflater = zlib.decompressobj(-15)
            check(inflater.decompress(packed) == data and inflater.eof and not inflater.unused_data, "zlib reads " + name)
            for level in (0, 1, 6, 9):
                for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_HUFFMAN_ONLY, zlib.Z_RLE, zlib.Z_FIXED):
                    compressor = zlib.compressobj(level, zlib.DEFLATED, -15, 9, strategy)
                    with open(target, "wb") as out:
                        out.write(compressor.compress(data) + compressor.flush())
                    check(run(EXE, "inflate", target, source).returncode == 0, "inflate %s %d %d" % (name, level, strategy))
                    with open(source, "rb") as file:
                        check(file.read() == data, "zlib stream %s %d %d" % (name, level, strategy))

        paths = []
        for root in sys.argv[2:]:
            if os.path.isfile(root):
                paths.append(root)
            for folder, _, names in os.walk(root):
                paths.extend(os.path.join(folder, n) for n in names)
        counts = collections.Counter()
        for path in sorted(paths):
            if os.path.islink(path) or not zipfile.is_zipfile(path):
                continue
            counts["archives"] += 1
            try:
                error = compare(path, path, counts)
            except Exception as problem:  # zipfile itself refused the file
                counts["zipfile raised " + type(problem).__name__] += 1
                continue
            if error:
                counts["refused " + error] += 1
                print("refused", error, path)
                continue
            rewritten = os.path.join(work, "rewritten.zip")
            check(run(EXE, "rewrite", path, rewritten).returncode == 0, path + ": rewrite")
            external_tests(rewritten, path + " rewritten")
            check(compare(rewritten, path + " rewritten") is None, path + ": rewritten reads back")
            with zipfile.ZipFile(path) as a, zipfile.ZipFile(rewritten) as b:
                check([a.read(i) for i in a.infolist()] == [b.read(i) for i in b.infolist()], path + ": rewritten contents")
            counts["source bytes"] += os.path.getsize(path)
            counts["rewritten bytes"] += os.path.getsize(rewritten)
        for key in sorted(counts):
            print(key, counts[key])
    finally:
        shutil.rmtree(work, ignore_errors=True)
    if failures:
        print(len(failures), "failure(s)")
        return 1
    print("ok")
    return 0


sys.exit(main())
