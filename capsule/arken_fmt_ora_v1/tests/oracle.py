#!/usr/bin/env python3
"""Independent oracle: Python zipfile, Pillow and numpy.

usage: oracle.py OUTPUT_DIR            authored fixtures
       oracle.py OUTPUT_DIR CORPUS     every .ora and .kra below CORPUS (untrusted data, only read)

Writes OUTPUT_DIR/cases.txt, one tab-separated case per line:
  kind  source-path  mode  expected
kind: ora | layers | kra. mode: exact (RGBA equal), straight:N, premultiplied:N (largest
admitted difference) with the path of the expected width, height (u32 LE) and RGBA; or
fail with the expected failure code.
"""
import io
import os
import struct
import sys
import zipfile

import numpy as np
from PIL import Image, ImageCms

Image.MAX_IMAGE_PIXELS = None
OUT = sys.argv[1]
MAXIMUM_PIXELS, MAXIMUM_SIDE = 32 * 1024 * 1024, 8192
cases = []


def expect(kind, path, mode, rgba):
    name = os.path.join(OUT, f"expected{len(cases)}.rgba")
    with open(name, "wb") as out:
        out.write(struct.pack("<II", rgba.shape[1], rgba.shape[0]))
        out.write(rgba.astype(np.uint8).tobytes())
    cases.append((kind, path, mode, name))


def fail(kind, path, code):
    cases.append((kind, path, "fail", code))


def png(image, **options):
    out = io.BytesIO()
    image.save(out, "PNG", **options)
    return out.getvalue()


def chunks(data):
    at = 8
    while at + 12 <= len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        yield kind, data[at + 8:at + 8 + size]
        at += 12 + size


def rgba_of(data):
    """The RGBA8 pixels of a PNG in sRGB, and how precisely they are known."""
    image = Image.open(io.BytesIO(data))
    profile = image.info.get("icc_profile")
    kinds = {kind for kind, _ in chunks(data)}
    if image.mode.startswith("I;16"):
        gray = ((np.asarray(image).astype(np.uint32) + 128) // 257).astype(np.uint8)
        return np.dstack([gray, gray, gray, np.full_like(gray, 255)]), "exact"
    gray = image.mode in ("L", "LA", "1", "I", "I;16")
    if profile and b"sRGB" not in kinds:
        alpha = np.asarray(image.convert("RGBA"))[:, :, 3]
        colour = image.convert("L" if gray else "RGB")
        colour = ImageCms.profileToProfile(colour, ImageCms.ImageCmsProfile(io.BytesIO(profile)),
                                           ImageCms.createProfile("sRGB"), outputMode="RGB",
                                           renderingIntent=ImageCms.Intent.RELATIVE_COLORIMETRIC)
        # Lookup-table profiles (Krita's Rec. 2100 PQ): out-of-gamut channels are clipped at different stages.
        return np.dstack([np.asarray(colour), alpha]), "straight:20" if b"A2B0" in profile[:1024] else "straight:2"
    return np.asarray(image.convert("RGBA")), "exact"


def premultiply(rgba, opacity=1.0):
    values = rgba.astype(np.float64) / 255
    values[:, :, :3] *= values[:, :, 3:]
    return values * opacity


def composite(node, layers, width, height, x=0, y=0):
    """Reference renderer: recursive, isolated groups, float64. Top layer first, as in stack.xml."""
    canvas = np.zeros((height, width, 4))
    x, y = x + int(node.get("x", 0)), y + int(node.get("y", 0))
    for child in reversed(node["children"]):
        if child.get("visibility") == "hidden":
            continue
        opacity = float(child.get("opacity", 1))
        if "children" in child:
            top = composite(child, layers, width, height, x, y) * opacity
        else:
            top = np.zeros((height, width, 4))
            source = premultiply(layers[child["src"]], opacity)
            left, above = x + int(child.get("x", 0)), y + int(child.get("y", 0))
            for row in range(max(0, above), min(height, above + source.shape[0])):
                x0, x1 = max(0, left), min(width, left + source.shape[1])
                if x0 < x1:
                    top[row, x0:x1] = source[row - above, x0 - left:x1 - left]
        canvas = top + canvas * (1 - top[:, :, 3:])
    return canvas


def straight(canvas):
    alpha = np.floor(np.clip(canvas[:, :, 3], 0, 1) * 255 + 0.5)
    with np.errstate(divide="ignore", invalid="ignore"):
        colour = np.where(alpha[:, :, None] > 0, canvas[:, :, :3] / canvas[:, :, 3:], 0)
    return np.dstack([np.floor(np.clip(colour, 0, 1) * 255 + 0.5), alpha]).astype(np.uint8)


def xml(node, tag="stack"):
    attributes = "".join(f' {k}="{v}"' for k, v in node.items() if k != "children")
    if "children" in node:
        return f"<{tag}{attributes}>" + "".join(xml(c, "stack" if "children" in c else "layer") for c in node["children"]) + f"</{tag}>"
    return f"<{tag}{attributes}/>"


def package(name, mimetype, members, compression=zipfile.ZIP_DEFLATED, mimetype_compression=zipfile.ZIP_STORED, unseekable=False):
    path = os.path.join(OUT, name)

    class Stream(io.RawIOBase):  # no seeking: zipfile then writes data descriptors
        def __init__(self, target):
            self.target = target

        def writable(self):
            return True

        def write(self, data):
            return self.target.write(data)

    with open(path, "wb") as raw:
        with zipfile.ZipFile(Stream(raw) if unseekable else raw, "w", compression) as archive:
            archive.writestr("mimetype", mimetype, mimetype_compression)
            for member, data in members.items():
                archive.writestr(member, data)
    return path


def random_layer(random, width, height, kind):
    pixels = random.integers(0, 256, (height, width, 4), dtype=np.uint8)
    if kind == "opaque":
        pixels[:, :, 3] = 255
    if kind == "sparse":
        pixels[random.random((height, width)) < 0.6] = 0
    return pixels


def authored():
    random = np.random.default_rng(20240607)
    ora, kra = "image/openraster", "application/x-krita"
    maindoc = lambda w, h: (f"<?xml version=\"1.0\" encoding=\"UTF-8\"?><!DOCTYPE DOC PUBLIC '-//KDE//DTD krita 2.0//EN' 'x'>"
                            f'<DOC><IMAGE width="{w}" height="{h}"><layers><layer nodetype="paintlayer" visible="1"/></layers></IMAGE></DOC>')
    # The flattened image in every PNG layout the two formats can carry.
    base = random_layer(random, 37, 23, "translucent")
    gray16 = random.integers(0, 65536, (23, 37), dtype=np.uint16)
    variants = {
        "rgba": png(Image.fromarray(base)),
        "rgb": png(Image.fromarray(base[:, :, :3])),
        "gray": png(Image.fromarray(base[:, :, 0])),
        "gray_alpha": png(Image.fromarray(base[:, :, 2:], "LA")),
        "palette": png(Image.fromarray(base[:, :, :3]).quantize(17)),
        "bilevel": png(Image.fromarray(base[:, :, 0]).convert("1")),
        "gray16": png(Image.fromarray(gray16)),
        "srgb_icc": png(Image.fromarray(base), icc_profile=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()),
    }
    for profile in ("curv0", "gamma18", "table", "para3"):
        variants["gray_icc_" + profile] = png(Image.fromarray(base[:, :, 2:], "LA"), icc_profile=gray_profile(profile))
    for name, data in variants.items():
        rgba, mode = rgba_of(data)
        if name == "gray_icc_curv0":  # LittleCMS interpolates the steep start of a linear ramp coarsely; use the sRGB formula
            linear = base[:, :, 2:3] / 255
            gray = np.where(linear <= 0.0031308, linear * 12.92, 1.055 * linear ** (1 / 2.4) - 0.055) * 255
            rgba, mode = np.dstack([np.repeat(np.round(gray), 3, axis=2), base[:, :, 3]]).astype(np.uint8), "exact"
        for kind, mimetype, extra in (("ora", ora, {"stack.xml": '<image w="37" h="23"><stack/></image>'}),
                                      ("kra", kra, {"maindoc.xml": maindoc(37, 23)})):
            for style, options in (("plain", {}), ("stored", {"compression": zipfile.ZIP_STORED}),
                                   ("streamed", {"unseekable": True, "mimetype_compression": zipfile.ZIP_DEFLATED})):
                expect(kind, package(f"{name}-{style}.{kind}", mimetype, {**extra, "mergedimage.png": data}, **options), mode, rgba)
    # Layer stacks: random trees of offsets, opacities, visibility and nested groups.
    for number in range(60):
        width, height = int(random.integers(1, 48)), int(random.integers(1, 48))
        layers, budget = {}, [int(random.integers(1, 9))]

        def build(depth):
            children = []
            while budget[0] > 0 and (len(children) == 0 or random.random() < 0.7):
                node = {}
                if random.random() < 0.6:
                    node["opacity"] = f"{random.random():.4f}"
                if random.random() < 0.15:
                    node["visibility"] = "hidden"
                if random.random() < 0.5:
                    node["composite-op"] = "svg:src-over"
                if random.random() < 0.7:
                    node["x"], node["y"] = int(random.integers(-20, 30)), int(random.integers(-20, 30))
                if depth < 4 and random.random() < 0.3:
                    node["isolation"] = "isolate" if random.random() < 0.5 else "auto"
                    node["children"] = build(depth + 1)
                else:
                    budget[0] -= 1
                    node["src"] = f"data/layer{len(layers)}.png"
                    layers[node["src"]] = random_layer(random, int(random.integers(1, 60)), int(random.integers(1, 60)),
                                                       ("opaque", "sparse", "translucent")[int(random.integers(0, 3))])
                children.append(node)
            return children

        root = {"children": build(0)}
        members = {src: png(Image.fromarray(pixels)) for src, pixels in layers.items()}
        members["stack.xml"] = f'<?xml version="1.0" encoding="UTF-8"?>\n<image w="{width}" h="{height}" version="0.0.3">{xml(root)}</image>'
        expected = straight(composite(root, layers, width, height))
        expect("ora", package(f"stack{number}.ora", ora, members), "straight:1", expected)
        # The same file with a flattened image: that image wins and the compositor can still be asked.
        merged = package(f"stack-merged{number}.ora", ora, {**members, "mergedimage.png": png(Image.fromarray(expected))})
        expect("ora", merged, "exact", expected)
        expect("layers", merged, "straight:1", expected)
    # Pillow's own alpha compositing over full-size layers.
    for number in range(20):
        layers = {f"data/{i}.png": random_layer(random, 40, 30, "translucent") for i in range(4)}
        root = {"children": [{"src": src} for src in reversed(layers)]}
        canvas = Image.new("RGBA", (40, 30))
        for pixels in layers.values():
            canvas = Image.alpha_composite(canvas, Image.fromarray(pixels))
        members = {src: png(Image.fromarray(pixels)) for src, pixels in layers.items()}
        members["stack.xml"] = f'<image w="40" h="30">{xml(root)}</image>'
        expect("ora", package(f"pillow{number}.ora", ora, members), "premultiplied:3", np.asarray(canvas))


def gray_profile(kind):
    """A minimal ICC v2 gray input profile with the named tone curve."""
    if kind == "curv0":
        curve = b"curv" + bytes(4) + struct.pack(">I", 0)
    elif kind == "gamma18":
        curve = b"curv" + bytes(4) + struct.pack(">IH", 1, round(1.8 * 256))
    elif kind == "table":
        curve = b"curv" + bytes(4) + struct.pack(">I", 1024) + b"".join(
            struct.pack(">H", round((i / 1023) ** 2.2 * 65535)) for i in range(1024))
    else:
        fixed = lambda v: struct.pack(">i", round(v * 65536))
        curve = b"para" + bytes(4) + struct.pack(">HH", 3, 0) + b"".join(map(fixed, (2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045)))
    curve += bytes(-len(curve) % 4)
    xyz = lambda *v: b"XYZ " + bytes(4) + b"".join(struct.pack(">i", round(x * 65536)) for x in v)
    text = b"desc" + bytes(4) + struct.pack(">I", 5) + b"gray\0" + bytes(4 + 4 + 2 + 1 + 67)
    text += bytes(-len(text) % 4)
    tags = [(b"desc", text), (b"wtpt", xyz(0.9642, 1.0, 0.8249)), (b"kTRC", curve)]
    offset, directory, body = 132 + 12 * len(tags), struct.pack(">I", len(tags)), b""
    for signature, data in tags:
        directory += signature + struct.pack(">II", offset + len(body), len(data))
        body += data
    version = 0x04200000 if kind == "para3" else 0x02100000
    header = struct.pack(">I4sI4s4s4s", offset + len(body), b"\0\0\0\0", version, b"mntr", b"GRAY", b"XYZ ") + struct.pack(">6H", 2024, 1, 1, 0, 0, 0)
    header += b"acsp" + bytes(28) + struct.pack(">3i", round(0.9642 * 65536), 65536, round(0.8249 * 65536))
    return header + bytes(128 - len(header)) + directory + body


def corpus(root):
    import xml.etree.ElementTree as ElementTree
    for folder, folders, files in sorted(os.walk(root)):
        folders[:] = [name for name in folders if name != ".git"]
        for name in sorted(files):
            kind = name.lower()[-3:]
            if kind not in ("ora", "kra"):
                continue
            path = os.path.join(folder, name)
            with zipfile.ZipFile(path) as archive:
                names = archive.namelist()
                data = archive.read("mergedimage.png") if "mergedimage.png" in names else None
                if kind == "ora":
                    tree = ElementTree.fromstring(archive.read("stack.xml"))
                    width, height = int(tree.get("w")), int(tree.get("h"))

                    def convert(element):
                        node = dict(element.attrib)
                        if element.tag == "stack":
                            node["children"] = [convert(child) for child in element]
                        return node

                    root_node = convert(tree.find("stack"))
                    operators = {e.get("composite-op", "svg:src-over") for e in tree.iter() if e.tag in ("stack", "layer")}
                    size = Image.open(io.BytesIO(data)).size if data else None
                    if operators == {"svg:src-over"}:
                        layers = {e.get("src"): rgba_of(archive.read(e.get("src")))[0] for e in tree.iter("layer")}
                        expected = straight(composite(root_node, layers, width, height))
                        expect("layers", path, "straight:1", expected)
                        if size != (width, height):
                            expect("ora", path, "straight:1", expected)
                    else:
                        fail("layers", path, "unsupported_composite_op")
                    if size != (width, height):
                        continue
            if data is None:
                fail(kind, path, "no_flattened_image")
                continue
            width, height = Image.open(io.BytesIO(data)).size
            if width * height > MAXIMUM_PIXELS or max(width, height) > MAXIMUM_SIDE:
                fail(kind, path, "limit_exceeded")
                continue
            rgba, mode = rgba_of(data)
            expect(kind, path, mode, rgba)


if len(sys.argv) > 2:
    corpus(sys.argv[2])
else:
    authored()
with open(os.path.join(OUT, "cases.txt"), "w") as listing:
    for case in cases:
        listing.write("\t".join(case) + "\n")
