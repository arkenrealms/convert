#!/usr/bin/env python3
"""Compares this capsule's decoder with FFmpeg's native jpeg2000 decoder and with Pillow, and
its encoder's files with both. Not part of ctest: it needs ffmpeg, Pillow and numpy.

  compare.py <test executable> decode <directory of JPEG 2000 files>
  compare.py <test executable> encode
  compare.py <test executable> reference <openjpeg-data checkout>

The last form uses the ISO/IEC 15444-4 reference images and the reference decodings that
uclouvain/openjpeg-data keeps under baseline/conformance.

FFmpeg supplies raw planes; upsampling, sYCC conversion, scaling and un-premultiplication are
redone here in numpy from the standard's formulas, and ICC conversion with Pillow's LittleCMS."""
import io, os, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageCms

Image.MAX_IMAGE_PIXELS = None
SUFFIXES = ('.jp2', '.j2k', '.j2c', '.jpc', '.jpx', '.jpf', '.jph', '.jhc')


def run(*command):
    return subprocess.run(command, capture_output=True, timeout=600)


def ours(exe, path):
    with tempfile.TemporaryDirectory() as work:
        out = os.path.join(work, 'o')
        r = run(exe, '--decode', path, out)
        if r.returncode:
            raise SystemExit(f'CRASH {path} {r.returncode} {r.stderr[:300]}')
        words = r.stdout.decode().split()
        if words[0] != 'ok':
            return words[1], None
        info = dict(w.split('=', 1) for w in words[1:])
        pixels = np.fromfile(out, np.uint8).reshape(int(info['height']), int(info['width']), 4)
        return info, pixels


def scale(v, p):
    m = (1 << p) - 1
    return (v.astype(np.int64) * 255 + m // 2) // m


def replicate(plane, h, w):
    fy, fx = -(-h // plane.shape[0]), -(-w // plane.shape[1])
    return np.repeat(np.repeat(plane, fy, 0), fx, 1)[:h, :w]


def ffmpeg(path, info):
    """RGBA from FFmpeg's planes, or a reason."""
    probe = run('ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=pix_fmt,width,height', '-of', 'csv=p=0', path)
    try:
        w, h, fmt = probe.stdout.decode().split('\n')[0].strip().strip(',').split(',')
        w, h = int(w), int(h)
    except ValueError:
        return 'ffmpeg cannot probe it'
    raw = run('ffmpeg', '-v', 'error', '-i', path, '-frames:v', '1', '-f', 'rawvideo', '-pix_fmt', fmt, '-').stdout
    if not raw:
        return 'ffmpeg cannot decode it'
    if (h, w) != (int(info['height']), int(info['width'])):
        return f'ffmpeg sees {w}x{h}'
    p = int(info['source_bits_per_channel'])
    out = np.full((h, w, 4), 255, np.int64)
    if fmt == 'pal8':
        index = np.frombuffer(raw[:w * h], np.uint8).reshape(h, w)
        table = np.frombuffer(raw[w * h:w * h + 1024], np.uint8).reshape(256, 4)[:, [2, 1, 0]]
        out[..., :3] = table[index]
        return out
    chunky = {'gray': (1, 8), 'ya8': (2, 8), 'rgb24': (3, 8), 'rgba': (4, 8), 'gray10le': (1, 10), 'gray12le': (1, 12), 'gray14le': (1, 14),
              'gray16le': (1, 16), 'ya16le': (2, 16), 'rgb48le': (3, 16), 'rgba64le': (4, 16)}
    if fmt in chunky:
        n, bits = chunky[fmt]
        a = np.frombuffer(raw, np.uint8 if bits == 8 else '<u2').reshape(h, w, n).astype(np.int64)
        a = scale(a >> (bits - p), p)
        rgb = a[..., :1] if n < 3 else a[..., :3]
        out[..., :3] = rgb
        if n in (2, 4):
            out[..., 3] = a[..., -1]
        return out
    if fmt.startswith('yuv'):
        core = fmt[:-2] if fmt.endswith('le') else fmt
        alpha = core.startswith('yuva')
        core = core.replace('yuva', 'yuv')
        layout, _, depth = core[3:].partition('p')
        bits = int(depth or 8)
        sx, sy = {'444': (1, 1), '422': (2, 1), '420': (2, 2), '411': (4, 1), '410': (4, 4), '440': (1, 2)}[layout]
        kind = np.dtype(np.uint8 if bits == 8 else '<u2')
        planes, at = [], 0
        for i in range(4 if alpha else 3):
            ph, pw = (h, w) if i in (0, 3) else (-(-h // sy), -(-w // sx))
            planes.append(replicate(np.frombuffer(raw, kind, ph * pw, at).reshape(ph, pw).astype(np.int64), h, w))
            at += ph * pw * kind.itemsize
        if info['colour'].endswith('sycc'):
            m = (1 << bits) - 1
            y, cb, cr = planes[0] / m, (planes[1] - (1 << (bits - 1))) / m, (planes[2] - (1 << (bits - 1))) / m
            rgb = np.stack([y + 1.402 * cr, y - 0.344136 * cb - 0.714136 * cr, y + 1.772 * cb], -1)
            out[..., :3] = np.floor(np.clip(rgb, 0, 1) * 255 + 0.5)
        else:
            for i in range(3):
                out[..., i] = scale(planes[i], bits)
        if alpha:
            out[..., 3] = scale(planes[3], bits)
        return out
    return f'ffmpeg format {fmt} not handled here'


def icc(path):
    data = open(path, 'rb').read()
    at = max(data.find(b'colr\x02'), data.find(b'colr\x03'))
    size = int.from_bytes(data[at - 4:at], 'big')
    return data[at + 7:at - 4 + size]


def to_srgb(rgba, profile):
    source = ImageCms.ImageCmsProfile(io.BytesIO(profile))
    gray = source.profile.xcolor_space.strip() == 'GRAY'
    image = Image.fromarray(rgba[..., 0].astype(np.uint8), 'L') if gray else Image.fromarray(rgba[..., :3].astype(np.uint8), 'RGB')
    done = ImageCms.profileToProfile(image, source, ImageCms.createProfile('sRGB'), renderingIntent=1, outputMode='RGB')
    out = rgba.copy()
    out[..., :3] = np.asarray(done)
    return out


def difference(a, b, wrap=False):
    d = np.abs(a.astype(np.int64) - b)
    if wrap:
        d = np.minimum(d, 256 - d)
    # Colour below full transparency is not visible, and writers differ there.
    d[..., :3] *= (a[..., 3:] != 0)
    return int(d.max()), float(d.mean())


def pillow(path):
    try:
        with Image.open(path) as image:
            image.load()
            return image.mode, image.size, np.asarray(image.convert('RGBA')) if image.mode in ('L', 'LA', 'RGB', 'RGBA', 'P', 'PA') else None
    except Exception as error:
        return None, None, str(error)[:60]


def decode(exe, root):
    totals = {}
    for folder, _, names in sorted(os.walk(root)):
        for name in sorted(names):
            if not name.lower().endswith(SUFFIXES):
                continue
            path = os.path.join(folder, name)
            info, pixels = ours(exe, path)
            if pixels is None:
                totals['rejected: ' + info] = totals.get('rejected: ' + info, 0) + 1
                continue
            other = ffmpeg(path, info)
            if isinstance(other, str):
                text, bucket = other, 'ffmpeg: no comparison'
            else:
                if info['colour'] == 'icc':
                    other = to_srgb(other, icc(path))
                top, mean = difference(pixels, other)
                text = f'ffmpeg max {top} mean {mean:.4f}'
                bucket = 'ffmpeg: identical' if top == 0 else 'ffmpeg: max <= 2' if top <= 2 else 'ffmpeg: max > 2'
            totals[bucket] = totals.get(bucket, 0) + 1
            mode, size, reference = pillow(path)
            if isinstance(reference, np.ndarray) and size == (int(info['width']), int(info['height'])) and info['colour'] != 'icc':
                top, mean = difference(pixels, reference, int(info['source_bits_per_channel']) > 8)  # Pillow wraps 4095 to 0
                text += f' | pillow {mode} max {top} mean {mean:.4f}'
                bucket = 'pillow: identical' if top == 0 else 'pillow: max <= 2' if top <= 2 else 'pillow: max > 2'
            else:
                text += f' | pillow {mode} {size} {reference if isinstance(reference, str) else ""}'
                bucket = 'pillow: no comparison'
            totals[bucket] = totals.get(bucket, 0) + 1
            print(name[-50:], info['colour'], info['source_bits_per_channel'], 'reversible' if info['reversible_transform'] == 'true' else 'irreversible', '|', text)
    for key in sorted(totals):
        print(f'{totals[key]:5d}  {key}')


def pgx(path):
    data = open(path, 'rb').read()
    line, _, body = data.partition(b'\n')
    words = line.replace(b'+', b' + ').replace(b'-', b' - ').split()
    signed = b'-' in words
    p, w, h = (int(x) for x in words[-3:])
    kind = ('i' if signed else 'u') + ('1' if p <= 8 else '2')
    order = '>' if b'ML' in words else '<'
    plane = np.frombuffer(body, order + kind, w * h).reshape(h, w).astype(np.int64)
    return plane + ((1 << (p - 1)) if signed else 0), p


def reference(exe, root):
    base = os.path.join(root, 'baseline', 'conformance')
    source = os.path.join(root, 'input', 'conformance')
    for name in sorted(os.listdir(source)):
        stem, suffix = os.path.splitext(name)
        if suffix not in SUFFIXES:
            continue
        info, pixels = ours(exe, os.path.join(source, name))
        if pixels is None:
            print(name, 'rejected', info)
            continue
        h, w = pixels.shape[:2]
        planes = [os.path.join(base, f'c1{stem}_{i}.pgx') for i in range(4)]
        planes = [pgx(p) for p in planes if os.path.exists(p)]
        if not planes:
            planes = [os.path.join(base, f'{stem}_{i}.pgm') for i in range(4)]
            planes = [(np.asarray(Image.open(p)).astype(np.int64), 8) for p in planes if os.path.exists(p)]
        if planes:
            full = [(replicate(v, h, w) / 1.0, p) for v, p in planes]
            other = np.full((h, w, 4), 255, np.int64)
            if info['colour'] == 'assumed_sycc':
                (y, py), (cb, pb), (cr, pr) = full[:3]
                y, cb, cr = y / ((1 << py) - 1), (cb - (1 << (pb - 1))) / ((1 << pb) - 1), (cr - (1 << (pr - 1))) / ((1 << pr) - 1)
                rgb = np.stack([y + 1.402 * cr, y - 0.344136 * cb - 0.714136 * cr, y + 1.772 * cb], -1)
                other[..., :3] = np.floor(np.clip(rgb, 0, 1) * 255 + 0.5)
            else:
                for c in range(3):
                    other[..., c] = scale(*(full[c] if len(full) > 2 else full[0]))
            if len(full) in (2, 4):
                other[..., 3] = scale(*full[-1])
        else:
            for candidate in (stem + '.ppm', stem.replace('file', 'jp2_') + '.tif'):
                if os.path.exists(os.path.join(base, candidate)):
                    image = Image.open(os.path.join(base, candidate))
                    if image.mode.startswith('I'):
                        v = np.asarray(image).astype(np.int64)
                        other = np.stack([scale(v, 16)] * 3 + [np.full_like(v, 255)], -1)
                    else:
                        other = np.asarray(image.convert('RGBA'))
                    break
            else:
                print(name, 'no reference')
                continue
        if other.shape[0] > h and other.shape[1] > w and len(planes) == 0:  # reference on the full grid
            fy, fx = round(other.shape[0] / h), round(other.shape[1] / w)
            other = other[::fy, ::fx][:h, :w]
        if other.shape != pixels.shape:
            print(name, info['colour'], 'size', pixels.shape, 'reference', other.shape)
            continue
        print(name, info['colour'], info['source_bits_per_channel'], 'max %d mean %.4f' % difference(pixels, other))


def encode(exe):
    rng = np.random.default_rng(7)
    failures = 0
    for w, h in ((1, 1), (1, 9), (7, 3), (33, 31), (64, 64), (257, 129), (640, 480)):
        y, x = np.mgrid[0:h, 0:w]
        smooth = np.stack([x * 255 // max(w - 1, 1), y * 255 // max(h - 1, 1), (x + y) % 256, 255 - (x * 128 // w)], -1).astype(np.uint8)
        noisy = rng.integers(0, 256, (h, w, 4), np.uint8)
        for label, image in (('smooth', smooth), ('noise', noisy)):
            for kind in ('gray', 'graya', 'rgb', 'rgba'):
                rgba = image.copy()
                if kind.startswith('gray'):
                    rgba[..., 1] = rgba[..., 2] = rgba[..., 0]
                if not kind.endswith('a'):
                    rgba[..., 3] = 255
                for container in ('jp2', 'j2k'):
                    for quality, rate in ((0, 0), (40, 0), (0, 10)):
                        with tempfile.TemporaryDirectory() as work:
                            source, target = os.path.join(work, 's'), os.path.join(work, 't.' + container)
                            rgba.tofile(source)
                            r = run(exe, '--encode', source, str(w), str(h), target, container, str(quality), str(rate))
                            if not r.stdout.startswith(b'ok'):
                                failures += 1
                                print('encode failed', w, h, kind, container, quality, rate, r.stdout, r.stderr[:200])
                                continue
                            info, own = ours(exe, target)
                            if own is None:
                                failures += 1
                                print('own decode failed', w, h, kind, container, quality, rate, info)
                                continue
                            _, _, reference = pillow(target)
                            second = ffmpeg(target, info)
                            for name, other in (('pillow', reference), ('ffmpeg', second)):
                                if isinstance(other, str):
                                    print(name, w, h, kind, container, quality, rate, other)
                                    continue
                                d = np.abs(own.astype(np.int64) - other)
                                if d.max() > (0 if not (quality or rate) else 2):
                                    failures += 1
                                    print(name, 'differs', w, h, label, kind, container, quality, rate, d.max())
                            if not (quality or rate) and not np.array_equal(own, rgba):
                                failures += 1
                                print('not lossless', w, h, kind, container)
                            if label == 'smooth' and w >= 257 and (quality or rate):
                                mse = np.mean((own.astype(float) - rgba) ** 2) or 1e-9
                                print(kind, container, f'{w}x{h}', f'quality {quality} rate {rate}', os.path.getsize(target), f'{10 * np.log10(65025 / mse):.1f} dB')
    print('encode failures:', failures)


if __name__ == '__main__':
    if sys.argv[2] == 'encode':
        encode(sys.argv[1])
    else:
        {'decode': decode, 'reference': reference}[sys.argv[2]](sys.argv[1], sys.argv[3])
