"""Reference resizing with Pillow: every channel is resampled as a 32-bit float image in linear
light, premultiplied by alpha in code values, which is what imagefx documents. Shared by the golden generator
and the corpus oracle (development tools, never part of the build)."""
import numpy as np
from PIL import Image

FILTERS = {"lanczos3": Image.Resampling.LANCZOS, "bilinear": Image.Resampling.BILINEAR,
           "nearest": Image.Resampling.NEAREST, "box": Image.Resampling.BOX}


def linear(values):
    e = values.astype(np.float64) / 255
    return np.where(e <= 0.04045, e / 12.92, ((e + 0.055) / 1.055) ** 2.4)


def encoded(values):
    """Nearest code value, halves up. The slack makes a halfway case immune to the last bits of a sum."""
    v = np.clip(values, 0, 1)
    return np.floor(np.where(v <= 0.0031308, v * 12.92, 1.055 * v ** (1 / 2.4) - 0.055) * 255 + 0.5 + 1e-10).astype(np.uint8)


def resize(rgba, size, name, box=None, lean=1.0):
    """rgba: height x width x 4 uint8; size: (width, height); box: fractional source window.
    lean scales the linear result before encoding, to bracket the 24-bit precision of the F mode."""
    if name == "nearest":
        return np.asarray(Image.fromarray(rgba, "RGBA").resize(size, Image.Resampling.NEAREST, box=box))
    alpha = rgba[..., 3].astype(np.float64)
    planes = [linear(rgba[..., c]) * alpha for c in range(3)] + [alpha]
    planes = [np.asarray(Image.fromarray(p.astype(np.float32), "F").resize(size, FILTERS[name], box=box)).astype(np.float64)
              for p in planes]
    a = planes[3].copy()  # not clamped for the division: colour overshoots together with alpha
    if (rgba[..., 3] == 255).all():
        a = np.full_like(a, 255)
    # Alpha halves round up; the slack covers the 24-bit precision of the F mode.
    code = np.floor(np.clip(a, 0, 255) + 0.5 + 1e-4).astype(np.uint8)
    out = np.zeros((size[1], size[0], 4), np.uint8)
    for c in range(3):
        out[..., c] = np.where(code > 0, encoded(lean * planes[c] / np.where(a > 0, a, 1)), 0)
    out[..., 3] = code
    return out


def cover_box(w, h, tw, th):
    if w * th > h * tw:
        cw = h * tw / th
        return ((w - cw) / 2, 0, (w + cw) / 2, h)
    ch = w * th / tw
    return (0, (h - ch) / 2, w, (h + ch) / 2)



def cover_axes(w, h, tw, th):
    """(p, q, origin) of both axes for a cover crop: sample x is centred at (origin + (2x+1)p) / 2q."""
    if w * th > h * tw:
        return (h, th, w * th - h * tw), (h, th, 0)
    return (w, tw, 0), (w, tw, h * tw - w * th)


def exact_nearest(rgba, axes, size):
    """The nearest sample in exact integers, and which output pixels are ties: their centre is a
    boundary between two source samples. The answer there is the right-hand sample; Pillow adds
    the step up in floating point and may land just below the boundary."""
    index, tie = [], []
    for (p, q, origin), target in zip(axes, size):
        centre = [origin + (2 * x + 1) * p for x in range(target)]
        index.append([c // (2 * q) for c in centre])
        tie.append(np.array([c % (2 * q) == 0 for c in centre]))
    return rgba[index[1]][:, index[0]], tie[1][:, None] | tie[0][None, :]


def reduce(rgba, n):
    """Exact n x n box reduction in double precision, without Pillow."""
    h, w = rgba.shape[0] // n, rgba.shape[1] // n
    alpha = rgba[..., 3:].astype(np.float64)
    total = (linear(rgba[..., :3]) * alpha).reshape(h, n, w, n, 3).sum((1, 3))
    weight = alpha.reshape(h, n, w, n, 1).sum((1, 3))
    code = (rgba[..., 3:].astype(np.int64).reshape(h, n, w, n, 1).sum((1, 3)) * 2 + n * n) // (2 * n * n)
    return np.where(code > 0, np.concatenate([encoded(total / np.maximum(weight, 1)), code], 2), 0).astype(np.uint8)


def box_ties(axes, size):
    """Output pixels whose box ends exactly on the centre of a source sample. The box is half open,
    so the exact answer includes one end only; Pillow decides by the last bit of its centre."""
    tie = []
    for (p, q, origin), target in zip(axes, size):
        centre = [origin + (2 * x + 1) * p for x in range(target)]
        tie.append(np.array([(c + max(p, q) - q) % (2 * q) == 0 or (c - max(p, q) - q) % (2 * q) == 0 for c in centre]))
    return tie[1][:, None] | tie[0][None, :]
