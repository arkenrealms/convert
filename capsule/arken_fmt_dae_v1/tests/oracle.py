#!/usr/bin/env python3
"""Independent oracle (not a CTest): pycollada against dae_convert.

usage: python3 -I oracle.py DAE_CONVERT SCRATCH_DIRECTORY CORPUS_DIRECTORY [-v]

For every .dae file the scene that pycollada binds (geometries and controllers) must have the same
triangles, corner by corner, as our PLY output:
positions, normals (directions) and texture coordinates. The tolerance is relative to the model size.
"""
import collections, io, logging, os, subprocess, sys, warnings
from xml.etree import ElementTree
import numpy as np
import collada, plyfile

warnings.simplefilter("ignore"); logging.disable(logging.CRITICAL)
tool, scratch, corpus = sys.argv[1:4]
os.makedirs(scratch, exist_ok=True)

def geometry_only(data):
    """Without the libraries that pycollada insists on understanding and we ignore."""
    root = ElementTree.fromstring(data); space = root.tag[:root.tag.find("}") + 1]
    for parent in list(root.iter()):
        for child in list(parent):
            if child.tag[len(space):] in ("library_effects", "library_materials", "library_images", "library_animations", "library_cameras",
                                          "library_lights", "bind_material", "instance_camera", "instance_light", "extra"):
                parent.remove(child)
    return ElementTree.tostring(root)

def expected(path):
    with open(path, "rb") as f:
        doc = collada.Collada(io.BytesIO(geometry_only(f.read())), ignore=[collada.common.DaeError])
    parts = []
    if doc.scene is None: raise ValueError("no scene")
    bound = list(doc.scene.objects("geometry"))
    for c in doc.scene.objects("controller"):  # skins are bound in bind pose; of a morph we use the base mesh
        bound.append(c.geometry if hasattr(c, "geometry") else c.original.source_geometry.bind(c.matrix, c.materialnodebysymbol))
    for geometry in bound:
        matrix = np.asarray(getattr(geometry, "matrix", np.eye(4)), dtype=np.float64)
        for p in geometry.primitives():
            if isinstance(p, collada.polylist.BoundPolylist):  # includes polygons
                p = p.triangleset()
            if not isinstance(p, collada.triangleset.BoundTriangleSet) or not len(p.index):
                continue
            position = np.asarray(p.vertex)[p.vertex_index].astype(np.float64)
            n = len(position)
            normal = np.asarray(p.normal)[p.normal_index].astype(np.float64) if p.normal is not None and p.normal_index is not None else np.full((n, 3, 3), np.nan)
            uv = np.asarray(p.texcoordset[0])[p.texcoord_indexset[0]].astype(np.float64)[:, :, :2] if len(p.texcoordset) else np.full((n, 3, 2), np.nan)
            linear = matrix[:3, :3]
            rigid = linear @ linear.T
            if not np.allclose(rigid, rigid[0, 0] * np.eye(3), rtol=1e-4, atol=1e-4 * abs(rigid[0, 0])):
                normal[:] = np.nan  # pycollada transforms normals like directions; right only for similarities
            if np.linalg.det(linear) < 0:  # mirrored: we keep front faces counter-clockwise
                position, normal, uv = (a[:, [0, 2, 1]] for a in (position, normal, uv))
            length = np.linalg.norm(normal, axis=2, keepdims=True)
            parts.append(np.concatenate([position, np.where(length == 0, 0, normal / np.where(length == 0, 1, length)), uv], axis=2))
    up = {collada.asset.UP_AXIS.X_UP: "X", collada.asset.UP_AXIS.Z_UP: "Z"}.get(doc.assetInfo.upaxis, "Y")
    t = np.concatenate(parts) if parts else np.zeros((0, 3, 8))
    for at in (0, 3):
        x, y, z = (t[:, :, at + i].copy() for i in range(3))
        if up == "Z": t[:, :, at + 1], t[:, :, at + 2] = z, -y
        if up == "X": t[:, :, at], t[:, :, at + 1] = -y, x
    return t

def ours(path):
    data = plyfile.PlyData.read(path); v = data["vertex"]; names = v.data.dtype.names
    columns = [v[c] if c in names else np.full(len(v), np.nan) for c in ("x", "y", "z", "nx", "ny", "nz", "s", "t")]
    points = np.stack(columns, axis=1).astype(np.float64)
    length = np.linalg.norm(points[:, 3:6], axis=1, keepdims=True)
    points[:, 3:6] = np.where(length > 0, points[:, 3:6] / np.where(length > 0, length, 1), points[:, 3:6])
    faces = np.array([list(f) for f in data["face"]["vertex_indices"]], dtype=np.int64).reshape(-1, 3)
    return points[faces]

def compare(a, b):
    """Every triangle of one list must have an equal one in the other, corner by corner; the first difference."""
    if not np.isfinite(a[:, :, :3]).all(): return "pycollada gives non-finite positions"
    if a.shape != b.shape: return f"{len(a)} against {len(b)} triangles"
    from scipy.spatial import cKDTree
    size = max(np.ptp(a[:, :, :3].reshape(-1, 3), axis=0).max(), np.abs(a[:, :, :3]).max(), 1e-30)
    gone = np.isnan(a)
    distance, _ = cKDTree(b[:, :, :3].reshape(len(b), -1) / size).query(a[:, :, :3].reshape(len(a), -1) / size, k=1)
    if distance.max() > 1e-5: return f"position error {distance.max():.2e}"
    distance, _ = cKDTree(a[:, :, :3].reshape(len(a), -1) / size).query(b[:, :, :3].reshape(len(b), -1) / size, k=1)
    if distance.max() > 1e-5: return f"position error {distance.max():.2e}"
    for label, begin, end in (("normal", 3, 6), ("texture coordinate", 6, 8)):
        rows = ~gone[:, :, begin:end].any(axis=(1, 2))
        if not rows.any(): continue
        if np.isnan(b[:, :, begin:end]).all(): return f"{label} missing"
        scale = max(np.abs(a[rows][:, :, begin:end]).max(), 1)
        pack = lambda t: np.concatenate([t[:, :, :3] / size, np.nan_to_num(t[:, :, begin:end], nan=9) / scale], axis=2).reshape(len(t), -1)
        distance, _ = cKDTree(pack(b)).query(pack(a[rows]), k=1)
        if distance.max() > 1e-4: return f"{label} error {distance.max():.2e}"
    return None

def assimp_agrees(path, theirs):
    """Second opinion (assimp-utils, optional): the same set of corner positions up to one scale factor
    (assimp applies the unit). Its triangulation differs, so triangles are not compared."""
    out = os.path.join(scratch, "assimp.ply")
    if os.path.exists(out): os.remove(out)
    try: subprocess.run(["assimp", "export", path, out, "-tri", "-ptv"], capture_output=True, timeout=120)
    except FileNotFoundError: return "not available"
    if not os.path.exists(out): return "assimp fails"
    from scipy.spatial import cKDTree
    v = plyfile.PlyData.read(out)["vertex"]
    a = np.stack([v["x"], v["y"], v["z"]], axis=1).astype(np.float64); b = theirs[:, :, :3].reshape(-1, 3)
    if not np.isfinite(a).all(): return "assimp gives non-finite positions"
    a, b = (t / max(np.abs(t).max(), 1e-30) for t in (a, b))
    error = max(cKDTree(a).query(b)[0].max(), cKDTree(b).query(a)[0].max())
    return "assimp agrees" if error < 1e-4 else f"assimp differs {error:.2e}"

counts = collections.Counter()
for root, _, names in sorted(os.walk(corpus)):
    for name in sorted(names):
        path = os.path.join(root, name)
        if not name.lower().endswith(".dae") or os.path.islink(path): continue
        label = os.path.relpath(path, corpus); counts["files"] += 1
        out = os.path.join(scratch, "model.ply")
        r = subprocess.run([tool, path, out], capture_output=True, text=True, errors="replace", timeout=300)
        if r.returncode not in (0, 1): raise SystemExit(f"CRASH {label}: {r.returncode} {r.stderr[-500:]}")
        text = r.stdout.strip(); reason = None
        try: theirs = expected(path)
        except BaseException as error: theirs = None; reason = f"{type(error).__name__} {str(error)[:80]}"
        if r.returncode:
            counts["rejected"] += 1
            print("REJECT", label, "|", text, "| pycollada:", reason or f"{len(theirs)} triangles"); continue
        counts["read"] += 1
        if theirs is None:
            counts["not read by pycollada"] += 1; second = assimp_agrees(path, ours(out)); counts[" ".join(second.split(" ")[:2]) + " (second opinion)"] += 1
            print("ONLY-US", label, "|", reason, "|", second, "|", text); continue
        difference = compare(theirs, ours(out)) if len(theirs) else "pycollada finds nothing"
        if difference:
            second = assimp_agrees(path, ours(out)); counts[" ".join(second.split(" ")[:2]) + " (second opinion)"] += 1
            counts["differ"] += 1; print("DIFF", label, "|", difference, "|", second, "|", text)
        else:
            counts["equal"] += 1
            if "-v" in sys.argv: print("OK", label, text)
for key in sorted(counts): print(f"{key}: {counts[key]}")
