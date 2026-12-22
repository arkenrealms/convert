#!/usr/bin/env python3
"""Writes tests/fixtures.inc: small images and archives made by Pillow, zipfile, tarfile, zip and 7z.

Test-authoring tool only; the capsule's build and tests never run it.
"""
import io, os, subprocess, sys, tarfile, tempfile, zipfile
from PIL import Image, ImageCms

def image(mode="RGB", size=(16, 12)):
    w, h = size
    rgb = Image.new("RGB", size)
    rgb.putdata([(x * 255 // (w - 1), y * 255 // (h - 1), (x * 37 + y * 91) % 256) for y in range(h) for x in range(w)])
    if mode == "RGBA":
        rgba = rgb.convert("RGBA")
        rgba.putalpha(Image.linear_gradient("L").resize(size))
        return rgba
    return rgb.convert(mode)

def save(picture, kind, **options):
    out = io.BytesIO()
    picture.save(out, kind, **options)
    return out.getvalue()

exif = Image.Exif()
exif[0x0112] = 6
srgb = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
deep = Image.new("I;16", (4, 3))
deep.putdata([i * 5000 for i in range(12)])
f = {
    "jpeg_baseline": save(image(), "JPEG", quality=80),
    "jpeg_progressive": save(image(), "JPEG", quality=80, progressive=True),
    "jpeg_gray": save(image("L"), "JPEG", quality=80),
    "jpeg_cmyk": save(image("CMYK"), "JPEG", quality=80),
    "jpeg_icc": save(image(), "JPEG", quality=80, icc_profile=srgb),
    "jpeg_rotated": save(image(), "JPEG", quality=80, exif=exif),
    "png_rgb": save(image(), "PNG"),
    "png_rgba": save(image("RGBA"), "PNG"),
    "png_palette": save(image().quantize(8), "PNG"),
    "png_gray16": save(deep, "PNG"),
    "webp_lossless": save(image(), "WEBP", lossless=True),
    "bmp_rgb": save(image(), "BMP"),
    "tiff_lzw": save(image(), "TIFF", compression="tiff_lzw"),
    "gif_animated": save(image("L"), "GIF", save_all=True, append_images=[image("L").rotate(180)], duration=100),
    "avif_header": b"\0\0\0\x1cftypavif\0\0\0\0avifmif1miaf" + bytes(32),
    "jxl_header": b"\xff\x0a" + bytes(30),
}
info = ("\ufeff<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<ComicInfo xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">\n"
        "  <Title>Caf\u00e9 &amp; Co (1)</Title>\n  <Series>\u9032\u6483</Series><Number>3</Number><Writer>A. Writer</Writer>\n"
        "  <Manga>YesAndRightToLeft</Manga>\n  <Pages><Page Image=\"0\"/><Title>nested</Title></Pages>\n</ComicInfo>\n").encode()
f["comic_info"] = info

# (name, content) in an order that is not reading order.
book = [("Vol 1/ch10/1.jpg", f["jpeg_gray"]), ("Vol 1/ch2/010.png", f["png_rgba"]), ("Vol 1/ch2/9.JPG", f["jpeg_baseline"]),
        ("ComicInfo.xml", info), ("Vol 1/Thumbs.db", b"db"), ("Vol 1/notes.txt", b"scan notes"), ("Vol 1/ch2/011.webp", f["webp_lossless"]),
        ("__MACOSX/Vol 1/ch2/._9.JPG", b"\0\5\x16\7")]
fixed = (2020, 2, 3, 4, 5, 6)

def make_zip(members, method=zipfile.ZIP_DEFLATED, unseekable=False, zip64=False):
    out = io.BytesIO()
    class Pipe(io.RawIOBase):
        def writable(self): return True
        def write(self, data): return out.write(data)
    with zipfile.ZipFile(Pipe() if unseekable else out, "w") as archive:
        for name, data in members:
            entry = zipfile.ZipInfo(name, fixed)
            entry.compress_type = method
            with archive.open(entry, "w", force_zip64=zip64) as member:
                member.write(data)
    return out.getvalue()

def make_tar(members, form):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=form) as archive:
        folder = tarfile.TarInfo("Vol 1")
        folder.type = tarfile.DIRTYPE
        archive.addfile(folder)
        for name, data in members:
            entry = tarfile.TarInfo(name)
            entry.size = len(data)
            archive.addfile(entry, io.BytesIO(data))
        link = tarfile.TarInfo("Vol 1/link.jpg")
        link.type, link.linkname = tarfile.SYMTYPE, "ch10/1.jpg"
        archive.addfile(link)
        copy = tarfile.TarInfo("Vol 1/ch11.jpg")
        copy.type, copy.linkname = tarfile.LNKTYPE, "Vol 1/ch10/1.jpg"
        archive.addfile(copy)
    return out.getvalue()

def external(command, name="book.cbz"):
    with tempfile.TemporaryDirectory() as folder:
        with open(os.path.join(folder, "1.jpg"), "wb") as page:
            page.write(f["jpeg_gray"])
        subprocess.run(command + [name, "1.jpg"], cwd=folder, check=True, stdout=subprocess.DEVNULL)
        with open(os.path.join(folder, name), "rb") as result:
            return result.read()

long_name = "Vol 1/" + "d" * 120 + "/" + "p" * 60 + "\u00e9.jpg"
f["cbz_book"] = make_zip(book)
f["cbz_stored"] = make_zip(book, zipfile.ZIP_STORED)
f["cbz_streamed"] = make_zip(book, unseekable=True)
f["cbz_zip64"] = make_zip(book[:1], zip64=True)
f["cbz_bzip2"] = make_zip(book[:1], zipfile.ZIP_BZIP2)
f["cbz_encrypted"] = external(["zip", "-q", "-X", "-P", "secret"])
f["cbz_aes"] = external(["7z", "a", "-tzip", "-mem=AES256", "-psecret"])
f["cb7"] = external(["7z", "a", "-t7z"], "book.7z")
f["cbt_pax"] = make_tar(book + [(long_name, f["jpeg_baseline"])], tarfile.PAX_FORMAT)
f["cbt_gnu"] = make_tar(book + [(long_name, f["jpeg_baseline"])], tarfile.GNU_FORMAT)
f["cbt_ustar"] = make_tar(book + [("Vol 1/" + "d" * 90 + "/page.jpg", f["jpeg_baseline"])], tarfile.USTAR_FORMAT)

with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures.inc"), "w") as out:
    out.write("// Generated by make_fixtures.py; do not edit.\n")
    for name, data in f.items():
        out.write(f"// {len(data)} bytes\ninline constexpr const char* {name} =\n")
        text = data.hex()
        for at in range(0, len(text), 160):
            out.write(f'    "{text[at:at + 160]}"\n')
        out.write("    ;\n")
print({name: len(data) for name, data in f.items()}, file=sys.stderr)
