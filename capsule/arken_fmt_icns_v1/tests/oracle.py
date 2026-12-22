#!/usr/bin/env python3
"""Independent-oracle check of the ICNS capsule (run by hand; results are in NOTES.md).

usage: python3 -I oracle.py TEST_EXECUTABLE SCRATCH_DIR [CORPUS_DIR]

Pillow writes and reads PNG-backed families and reads RGB/mask elements; the numpy code here
reads the element kinds Pillow does not know (ARGB, indexed, 1-bit). Corpus files are data only.
"""
import collections
import glob
import io
import os
import struct
import subprocess
import sys

import numpy as np
from PIL import Image, ImageCms, IcnsImagePlugin

tool, scratch = sys.argv[1:3]
os.makedirs(scratch, exist_ok=True)
raw, made = os.path.join(scratch, 'out.rgba'), os.path.join(scratch, 'made.icns')


def decode(path, index='-'):
    if os.path.exists(raw):
        os.remove(raw)
    words = subprocess.run([tool, '--decode', path, str(index), raw], capture_output=True, text=True, check=True).stdout.split()
    if words[0] != 'ok':
        return words, None
    w, h = int(words[1]), int(words[2])
    return words, np.fromfile(raw, np.uint8).reshape(h, w, 4)


def elements(data):
    at, out = 8, []
    while at + 8 <= len(data):
        kind, size = data[at:at + 4], struct.unpack('>I', data[at + 4:at + 8])[0]
        if size < 8:
            break
        out.append((kind.decode('latin-1').strip(), data[at + 8:at + size]))
        at += size
    return out


def unpack(data, total):
    out = bytearray()
    at = 0
    while len(out) < total:
        c = data[at]
        if c & 128:
            out += data[at + 1:at + 2] * (c - 125)
            at += 2
        else:
            out += data[at + 1:at + 2 + c]
            at += c + 2
    assert len(out) == total
    return np.frombuffer(bytes(out), np.uint8)


SMALL = {'ic04': 16, 'ic05': 32, 'icsb': 18, 'is32': 16, 'il32': 32, 'ih32': 48, 'it32': 128, 'icp4': 16, 'icp5': 32}
BITS = {'ICON': (32, 32), 'ICN#': (32, 32), 'icm#': (16, 12), 'ics#': (16, 16), 'ich#': (48, 48)}
CUBE = [(r, g, b) for r in range(255, -1, -51) for g in range(255, -1, -51) for b in range(255, -1, -51)][:215]
RAMP = [0xee, 0xdd, 0xbb, 0xaa, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11]
P256 = np.array(CUBE + [(v, 0, 0) for v in RAMP] + [(0, v, 0) for v in RAMP] + [(0, 0, v) for v in RAMP] + [(v, v, v) for v in RAMP] + [(0, 0, 0)], np.uint8)


def expected(kind, data, table):
    """(pixels, 'exact' | 'managed') for one element, or (None, reason)."""
    if data[:4] == b'\x89PNG':
        image = Image.open(io.BytesIO(data))
        colour = 'icc_profile' in image.info or (('gamma' in image.info or 'chromaticity' in image.info) and 'srgb' not in image.info)
        image.load()
        profile = image.info.get('icc_profile')
        rgba = np.array(image.convert('RGBA'))
        if profile:  # colour-managed reference by LittleCMS
            source = ImageCms.ImageCmsProfile(io.BytesIO(profile))
            rgb = ImageCms.profileToProfile(Image.fromarray(rgba[..., :3]), source, ImageCms.createProfile('sRGB'), renderingIntent=1)
            rgba = np.dstack([np.array(rgb), rgba[..., 3]])
        return rgba, 'managed' if colour else 'exact'
    if kind in BITS:
        w, h = BITS[kind]
        bits = np.unpackbits(np.frombuffer(data, np.uint8))
        shade = 255 - 255 * bits[:w * h]
        alpha = 255 * bits[w * h:2 * w * h] if kind != 'ICON' else np.full(w * h, 255, np.uint8)
        return np.stack([shade, shade, shade, alpha], 1).reshape(h, w, 4).astype(np.uint8), 'exact'
    if kind in ('icm8', 'ics8', 'icl8', 'ich8'):
        w, h = BITS[kind[:3].replace('icl', 'ICN') + '#']
        rgb = P256[np.frombuffer(data, np.uint8)]
        mask = table.get(kind[:3].replace('icl', 'ICN') + '#')
        alpha = 255 * np.unpackbits(np.frombuffer(mask, np.uint8))[w * h:] if mask else table and np.frombuffer(table[{16: 's8mk', 32: 'l8mk', 48: 'h8mk'}[w]], np.uint8)
        return np.dstack([rgb.reshape(h, w, 3), alpha.reshape(h, w)]).astype(np.uint8), 'exact'
    if kind in SMALL:
        n = SMALL[kind]
        if data[:4] == b'ARGB':
            a, r, g, b = unpack(data[4:], n * n * 4).reshape(4, n, n)
            return np.dstack([r, g, b, a]), 'exact'
        planes = unpack(data[4:] if kind == 'it32' else data, n * n * 3).reshape(3, n, n)
        mask = table.get({16: 's8mk', 32: 'l8mk', 48: 'h8mk', 128: 't8mk'}[n])
        alpha = np.frombuffer(mask, np.uint8).reshape(n, n) if mask else np.full((n, n), 255, np.uint8)
        return np.dstack([*planes, alpha]), 'exact'
    return None, 'no oracle'


rng = np.random.default_rng(1)
count = collections.Counter()
# Pillow reads what the capsule writes.
for side in (16, 32, 64, 128, 256, 512, 1024):
    pixels = rng.integers(0, 256, (side, side, 4), np.uint8)
    pixels[: side // 2, :, 1] = 9
    source = os.path.join(scratch, 'in.rgba')
    pixels.tofile(source)
    subprocess.run([tool, '--encode', str(side), source, made], check=True)
    with Image.open(made) as image:
        assert image.size == (side, side) and np.array(image.convert('RGBA')).tobytes() == pixels.tobytes(), side
    count['capsule -> Pillow exact'] += 1
# The capsule reads what Pillow writes (ic07-ic14).
for side in (1024, 512, 300):
    pixels = rng.integers(0, 256, (side, side, 4), np.uint8)
    Image.fromarray(pixels).save(made)
    data = open(made, 'rb').read()
    renditions = [e for e in elements(data) if e[0] != 'TOC']
    for index in range(len(renditions)):
        words, got = decode(made, index)
        want = np.array(Image.open(io.BytesIO(dict(renditions)[words[5]])).convert('RGBA'))
        assert words[0] == 'ok' and np.array_equal(got, want), (side, words)
        count['Pillow -> capsule rendition exact'] += 1

if len(sys.argv) > 3:
    for path in sorted(glob.glob(sys.argv[3] + '/**/*.icns', recursive=True)):
        if not os.path.isfile(path):
            continue
        data = open(path, 'rb').read()
        words, got = decode(path)
        count['files'] += 1
        if words[0] != 'ok':
            count['file rejected: ' + words[1]] += 1
            print('rejected', path, ' '.join(words[1:]))
            continue
        count['files decoded'] += 1
        table = dict(elements(data))
        total = int(words[3])
        try:
            pillow = Image.open(path)
        except Exception:
            pillow = None
        for index in range(total):
            words, got = decode(path, index)
            if words[0] != 'ok':
                count['rendition rejected: ' + words[1]] += 1
                if words[1] != 'unsupported_variant':
                    print('rendition', index, path, ' '.join(words[1:]))
                continue
            kind = words[5]
            want, how = expected(kind, table[kind], table)
            if want is None:
                count['rendition %s without oracle' % kind] += 1
                continue
            assert want.shape == got.shape, (path, words, want.shape)
            delta = np.abs(want.astype(int) - got)
            visible = delta.max() if how == 'exact' else (delta * (want[..., 3:] > 0)).max()
            if how == 'exact':
                if visible:
                    print('DIFFERS', path, words, visible)
                count['%s %s' % (words[6], 'exact' if not visible else 'DIFFERENT')] += 1
            else:
                mean = delta[want[..., 3] > 0].mean() if (want[..., 3] > 0).any() else 0
                count['%s colour-managed, max difference %s' % (words[6], '<=2' if visible <= 2 else '<=8' if visible <= 8 else '>8')] += 1
                if visible > 8:
                    print('managed', path, words, visible, round(float(mean), 2))
            if int(words[8]):
                count['renditions with ignored bytes'] += 1
            # Pillow's own container reader, for RGB elements with their masks.
            if pillow is not None and words[6] == 'rgb24' and kind in ('is32', 'il32', 'ih32', 'it32'):
                n = SMALL[kind]
                entry = pillow.icns
                reader = [IcnsImagePlugin.read_32t if kind == 'it32' else IcnsImagePlugin.read_32][0]
                rgb = reader(entry.fobj, entry.dct[kind.encode()], (n, n, 1))['RGB']
                if len(table[kind]) == n * n * 3:
                    # Pillow takes any payload of this length for raw RGB, run-length or not;
                    # `expected` above has already checked the run-length reading.
                    count['rgb24 run-length data as long as raw data (Pillow misreads it)'] += 1
                    continue
                assert np.array_equal(np.array(rgb), got[..., :3]), (path, kind)
                count['rgb24 also exact against Pillow'] += 1
for key, value in sorted(count.items()):
    print('%6d  %s' % (value, key))
