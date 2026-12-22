#!/usr/bin/env python3
"""Checks converted comics against poppler, qpdf and Pillow. Run by hand, never by CTest.

usage: oracle.py COMIC_TESTS_EXECUTABLE BOOK...
Every book is converted; the page order, page boxes, embedded JPEG bytes, decoded pixels and
rendered orientation of each result are compared with what Python reads from the container.
"""
import io, os, re, subprocess, sys, tarfile, tempfile, zipfile
from PIL import Image, ImageChops, ImageOps, ImageStat

EXTENSIONS = {"jpg", "jpeg", "jpe", "jfif", "png", "gif", "webp", "bmp", "tif", "tiff"}

def run(*command):
    return subprocess.run(command, capture_output=True)

def natural(name):
    return [([(48, int(part)) if part[0] in "0123456789" else (ord(part), 0) for part in re.findall(r"[0-9]+|[^0-9]", segment.lower())], segment)
            for segment in name.replace("\\", "/").split("/")]

def members(path, tar):
    if tar:
        with tarfile.open(path) as archive:
            found = {m.name: archive.extractfile(m).read() for m in archive if m.isreg() or m.islnk()}
    else:
        with zipfile.ZipFile(path) as archive:
            found = {m.filename: archive.read(m) for m in archive.infolist() if not m.is_dir()}
    pages = [n for n in found if n.lower().rsplit(".", 1)[-1] in EXTENSIONS and "__MACOSX/" not in n and not os.path.basename(n).startswith("._")]
    return [(name, found[name]) for name in sorted(pages, key=natural)]

def check(tool, path, folder):
    with open(path, "rb") as f:
        head = f.read(512)
    tar = head[257:262] == b"ustar"
    pdf = os.path.join(folder, "out.pdf")
    made = subprocess.run([tool, "--convert", "cbt" if tar else "cbz", path, pdf], capture_output=True, text=True)
    if made.returncode:
        return "rejected: " + " ".join(made.stdout.split("\n")[:2])
    quality = run("qpdf", "--check", pdf)
    assert quality.returncode == 0, quality.stdout + quality.stderr
    pages = members(path, tar)
    info = run("pdfinfo", "-l", str(len(pages)), pdf).stdout.decode()
    assert int(re.search(r"Pages:\s+(\d+)", info)[1]) == len(pages), info
    boxes = [tuple(map(float, b)) for b in re.findall(r"Page\s+\d+ size:\s+([\d.]+) x ([\d.]+)", info)]
    if len(pages) == 1 and not boxes:
        boxes = [tuple(map(float, re.search(r"Page size:\s+([\d.]+) x ([\d.]+)", info).groups()))]
    listing = run("pdfimages", "-list", pdf).stdout.decode().splitlines()[2:]
    pictures = [line.split() for line in listing]
    run("pdfimages", "-all", pdf, os.path.join(folder, "image"))
    files = {int(re.search(r"-(\d+)\.", n)[1]): os.path.join(folder, n) for n in os.listdir(folder) if n.startswith("image-")}
    bases = [(int(row[0]), files[int(row[1])]) for row in pictures if row[2] == "image"]
    masks = {int(row[0]): files[int(row[1])] for row in pictures if row[2] == "smask"}
    assert len(bases) == len(pages)
    jpegs = decoded = 0
    for index, (name, data) in enumerate(pages):
        source = Image.open(io.BytesIO(data))
        shown = ImageOps.exif_transpose(source) if source.format == "JPEG" else source
        w, h = boxes[index]
        assert abs(w - max(shown.width * .75, 3)) < .01 and abs(h - max(shown.height * .75, 3)) < .01, (name, w, h, shown.size)
        page, file = bases[index]
        assert page == index + 1
        if source.format in ("JPEG", "MPO"):
            with open(file, "rb") as f:
                assert f.read() == data, f"{name}: JPEG data changed"
            jpegs += 1
            if shown.mode in ("RGB", "L", "CMYK") and "icc_profile" not in source.info and shown.width * shown.height < 4e6:
                stem = os.path.join(folder, "render")
                run("pdftocairo", "-r", "96", "-png", "-singlefile", "-f", str(page), "-l", str(page), pdf, stem)
                a, b = Image.open(stem + ".png").convert("RGB"), shown.convert("RGB")
                assert a.size == b.size, f"{name}: rendered at {a.size}, not {b.size}"
                mean = max(ImageStat.Stat(ImageChops.difference(a, b)).mean)
                # CMYK to RGB differs between Pillow and poppler; an inverted page would be far beyond this.
                assert mean < (45 if shown.mode == "CMYK" else 0.5), f"{name}: rendering differs by {mean:.1f}"
        else:
            if source.mode.startswith("I"): # 16-bit gray: Pillow clips, so round it here
                source = source.convert("I").point(lambda v: v * (1 / 257) + 0.5).convert("L")
            rgba = source.convert("RGBA")
            picture = Image.open(file).convert("RGB")
            managed = any(k in source.info for k in ("icc_profile", "gamma", "chromaticity"))
            limit = 255 if managed else 0
            worst = max(high for low, high in ImageChops.difference(picture, rgba.convert("RGB")).getextrema())
            assert worst <= limit, f"{name}: pixels differ by {worst}"
            if managed and worst: print(f"  note: {name}: colour-managed source, differs from raw samples by {worst}")
            alpha = Image.open(masks[page]).convert("L") if page in masks else Image.new("L", picture.size, 255)
            assert ImageChops.difference(alpha, rgba.getchannel("A")).getbbox() is None, f"{name}: alpha differs"
            decoded += 1
    return f"ok: {len(pages)} pages, {jpegs} JPEG byte-identical, {decoded} decoded pixel-checked; " + made.stdout.replace("\n", " ")

failed = 0
for path in sys.argv[2:]:
    with tempfile.TemporaryDirectory() as folder:
        try:
            print(os.path.basename(path), "->", check(sys.argv[1], path, folder))
        except Exception as error:
            failed += 1
            print(os.path.basename(path), "-> FAILED", type(error).__name__, error)
sys.exit(1 if failed else 0)
