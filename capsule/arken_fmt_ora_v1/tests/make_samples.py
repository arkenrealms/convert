#!/usr/bin/env python3
"""Writes src/samples.inc: tiny OpenRaster and Krita packages made with zipfile and Pillow.

usage: python3 make_samples.py > ../src/samples.inc
"""
import io
import zipfile

from PIL import Image

EPOCH = (1980, 1, 1, 0, 0, 0)


def png(size, colours, mode="RGBA"):
    image = Image.new(mode, size)
    image.putdata(colours)
    out = io.BytesIO()
    image.save(out, "PNG")
    return out.getvalue()


def package(members, deflate_all=False):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as archive:
        for name, data in members:
            info = zipfile.ZipInfo(name, EPOCH)
            info.compress_type = zipfile.ZIP_DEFLATED if deflate_all or name.endswith(".xml") else zipfile.ZIP_STORED
            archive.writestr(info, data)
    return out.getvalue()


RED, BLUE, CLEAR = (255, 0, 0, 255), (0, 0, 255, 128), (0, 0, 0, 0)
merged = package([
    ("mimetype", b"image/openraster"),
    ("stack.xml", b'<image w="3" h="2"><stack><layer src="data/0.png"/></stack></image>'),
    ("data/0.png", png((3, 2), [RED, BLUE, CLEAR, CLEAR, BLUE, RED])),
    ("mergedimage.png", png((3, 2), [RED, BLUE, CLEAR, CLEAR, BLUE, RED])),
])
layers = package([
    ("mimetype", b"image/openraster"),
    ("stack.xml", b'<image w="4" h="3"><stack><layer src="1.png" x="1" y="1" opacity="0.5"/><layer src="0.png"/></stack></image>'),
    ("0.png", png((4, 3), [(0, 255, 0)] * 12, "RGB")),
    ("1.png", png((2, 2), [RED, BLUE, CLEAR, RED])),
])
MAINDOC = (b"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE DOC PUBLIC '-//KDE//DTD krita 2.0//EN' "
           b"'http://www.calligra.org/DTD/krita-2.0.dtd'>\n<DOC><IMAGE width=\"2\" height=\"2\"><layers>"
           b'<layer nodetype="paintlayer" visible="1"/></layers></IMAGE></DOC>')
krita = package([
    ("mimetype", b"application/x-krita"),
    ("maindoc.xml", MAINDOC),
    ("mergedimage.png", png((2, 2), [RED, BLUE, CLEAR, (9, 8, 7, 255)])),
], deflate_all=True)
for kind, name, data in (("ora", "merged", merged), ("ora", "layers-only", layers), ("kra", "deflated-mimetype", krita)):
    text = data.hex()
    lines = "\n".join(f'    "{text[i:i + 120]}"' for i in range(0, len(text), 120))
    print(f'{{"{kind}", "{name}",\n{lines}}},')
