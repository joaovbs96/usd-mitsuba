# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Compares Mitsuba 3 renders of this set with the PrismRT renders of the converted scenes.

  python compare.py --set <scene set folder> --mitsuba mitsuba
                    [--prismrt <folder of PrismRT EXRs>]
                    [--floor <second Mitsuba folder, other seed>] [--json results.json]
  python compare.py --set <scene set folder> --reduce <folder of PrismRT EXRs>
                    (writes prismrt/reduced.npz and prismrt/stats.json)

--set is the folder holding scenes.json and prismrt/ (the Mitsuba 3 scene set).

Per scene (the names of scenes.json; <name>.exr in each folder):

- nrmse: sqrt(sum (p - m)^2 / sum m^2) over the RGB channels, m the Mitsuba
  image, p PrismRT's. Only when the full PrismRT EXRs are given.
- nrmse_8: the same on 8 x 8 pixel block means. The block means of the PrismRT
  renders are checked in (prismrt/reduced.npz), so this needs only the
  Mitsuba images. Block means average most of the noise away and are not
  affected by the pixel filter.
- mean: signed relative difference of the mean luminance (Rec. 709 weights),
  PrismRT / Mitsuba - 1.
- regions: the same signed difference for each cell of a 3 x 3 grid (rows from
  the top; --grid N for N x N), and the per-channel mean ratio. The cells are
  cut on the 8 x 8 block grid (640 pixels wide: columns 0-207, 208-423,
  424-639); with --prismrt on full-resolution pixels (0-212, 213-425, 426-639).
- floor: with --floor, the nrmse_8 between two Mitsuba renders of different
  seeds (the noise floor nrmse_8 can be read against).

Images are read with OpenImageIO, Mitsuba's Bitmap, OpenEXR or imageio
(whichever is installed), or converted with the iconvert / oiiotool tools when
none is. .pfm is read directly.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

SET = None
BLOCK = 8
WEIGHTS = np.array([0.2126, 0.7152, 0.0722])


def read_pfm(path):
    with open(path, "rb") as f:
        kind = f.readline().strip()
        w, h = map(int, f.readline().split())
        scale = float(f.readline())
        data = np.fromfile(f, "<f4" if scale < 0 else ">f4")
    return data.reshape(h, w, 3 if kind == b"PF" else 1)[::-1]


def read_with_modules(path):
    try:
        import OpenImageIO as oiio
        buf = oiio.ImageBuf(str(path))
        return buf.get_pixels(oiio.FLOAT)
    except ImportError:
        pass
    try:
        import mitsuba as mi
        if mi.variant() is None:
            mi.set_variant("scalar_rgb")
        return np.array(mi.Bitmap(str(path)).convert(component_format=mi.Struct.Type.Float32))
    except ImportError:
        pass
    try:
        import OpenEXR
        import Imath
        exr = OpenEXR.InputFile(str(path))
        window = exr.header()["dataWindow"]
        w, h = window.max.x - window.min.x + 1, window.max.y - window.min.y + 1
        pt = Imath.PixelType(Imath.PixelType.FLOAT)
        return np.stack([np.frombuffer(exr.channel(c, pt), np.float32).reshape(h, w) for c in "RGB"], -1)
    except ImportError:
        pass
    try:
        import imageio.v3 as iio
        return iio.imread(str(path))
    except ImportError:
        pass
    return None


def read_image(path):
    path = Path(path)
    if path.suffix.lower() == ".pfm":
        img = read_pfm(path)
    else:
        img = read_with_modules(path)
        if img is None:
            tool = shutil.which("iconvert") or shutil.which("oiiotool")
            if tool is None:
                sys.exit("no EXR reader: install OpenImageIO, OpenEXR or imageio (or run with Mitsuba's Python)")
            with tempfile.TemporaryDirectory() as tmp:
                pfm = os.path.join(tmp, "image.pfm")
                args = [tool, str(path), pfm] if tool.endswith(("iconvert", "iconvert.exe")) \
                    else [tool, str(path), "--ch", "R,G,B", "-o", pfm]
                subprocess.run(args, check=True, stdout=subprocess.DEVNULL)
                img = read_pfm(pfm)
    img = np.asarray(img, np.float64)
    if img.ndim == 2:
        img = img[..., None]
    if img.shape[2] == 1:
        img = np.repeat(img, 3, axis=2)
    return img[..., :3]


def reduce(img, block=BLOCK):
    h, w = img.shape[0] // block * block, img.shape[1] // block * block
    return img[:h, :w].reshape(h // block, block, w // block, block, 3).mean(axis=(1, 3))


def nrmse(reference, other):
    return float(np.sqrt(np.sum((other - reference) ** 2) / max(np.sum(reference ** 2), 1e-20)))


def luminance(img):
    return img @ WEIGHTS


def signed_mean(reference, other):
    m = float(luminance(reference).mean())
    return float(luminance(other).mean()) / m - 1.0 if m > 0 else float("nan")


def regions(reference, other, n=3):
    h, w = reference.shape[:2]
    out = []
    for i in range(n):
        row = []
        for j in range(n):
            ys = slice(i * h // n, (i + 1) * h // n)
            xs = slice(j * w // n, (j + 1) * w // n)
            row.append(round(signed_mean(reference[ys, xs], other[ys, xs]), 4))
        out.append(row)
    return out


def stats(img):
    lum = luminance(img)
    return {"shape": list(img.shape[:2]), "mean_rgb": [round(float(v), 6) for v in img.reshape(-1, 3).mean(0)],
            "mean_luminance": round(float(lum.mean()), 6),
            "luminance_percentiles_5_50_95_99": [round(float(v), 6) for v in np.percentile(lum, [5, 50, 95, 99])],
            "regions_3x3_mean_luminance": [[round(float(lum[i * lum.shape[0] // 3:(i + 1) * lum.shape[0] // 3,
                                                           j * lum.shape[1] // 3:(j + 1) * lum.shape[1] // 3].mean()), 6)
                                            for j in range(3)] for i in range(3)]}


def scene_names():
    return [s["name"] for s in json.loads((SET / "scenes.json").read_text())["scenes"]]


def make_reduced(folder):
    arrays, table = {}, {}
    for name in scene_names():
        path = Path(folder) / (name + ".exr")
        if not path.is_file():
            print("missing", path)
            continue
        img = read_image(path)
        arrays[name] = reduce(img).astype(np.float32)
        table[name] = stats(img)
    (SET / "prismrt").mkdir(exist_ok=True)
    np.savez_compressed(SET / "prismrt" / "reduced.npz", **arrays)
    (SET / "prismrt" / "stats.json").write_text(json.dumps(table, indent=1) + "\n")
    print("wrote", len(arrays), "scenes")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--mitsuba", help="folder of the Mitsuba 3 EXRs")
    parser.add_argument("--prismrt", help="folder of the full PrismRT EXRs (optional)")
    parser.add_argument("--floor", help="folder of a second Mitsuba render with another seed (optional)")
    parser.add_argument("--json", help="write the results here")
    parser.add_argument("--grid", type=int, default=3, help="cells per side of the region grid (default 3)")
    parser.add_argument("--reduce", metavar="FOLDER", help="write prismrt/reduced.npz and stats.json from FOLDER")
    parser.add_argument("--set", required=True, help="folder with scenes.json and prismrt/")
    args = parser.parse_args()
    global SET
    SET = Path(args.set).resolve()
    if args.reduce:
        make_reduced(args.reduce)
        return 0
    if not args.mitsuba:
        parser.error("--mitsuba is required")

    reduced = np.load(SET / "prismrt" / "reduced.npz")
    results = {}
    print("%-26s %8s %8s %8s %8s  %s" % ("scene", "nrmse", "nrmse_8", "floor_8", "mean", "regions (%dx%d, rows top to bottom)" % (args.grid, args.grid)))
    for name in scene_names():
        mpath = Path(args.mitsuba) / (name + ".exr")
        if not mpath.is_file():
            print("%-26s (no Mitsuba image)" % name)
            continue
        m = read_image(mpath)
        r = {"mitsuba": stats(m)}
        if name in reduced:
            mr = reduce(m)
            pr = reduced[name].astype(np.float64)
            if mr.shape != pr.shape:
                r["error"] = "size %s vs PrismRT %s" % (list(m.shape[:2]), list(pr.shape[:2]))
                print("%-26s %s" % (name, r["error"]))
                results[name] = r
                continue
            r["nrmse_8"] = round(nrmse(mr, pr), 4)
            r["mean"] = round(signed_mean(mr, pr), 4)
            r["regions"] = regions(mr, pr, args.grid)
            r["channel_ratio"] = [round(float(pr[..., c].mean() / max(mr[..., c].mean(), 1e-20)), 4) for c in range(3)]
        if args.prismrt and (Path(args.prismrt) / (name + ".exr")).is_file():
            p = read_image(Path(args.prismrt) / (name + ".exr"))
            if p.shape == m.shape:
                r["nrmse"] = round(nrmse(m, p), 4)
                r["mean"] = round(signed_mean(m, p), 4)
                r["regions"] = regions(m, p, args.grid)
        if args.floor and (Path(args.floor) / (name + ".exr")).is_file():
            f = read_image(Path(args.floor) / (name + ".exr"))
            if f.shape == m.shape:
                r["floor_8"] = round(nrmse(reduce(m), reduce(f)), 4)
        results[name] = r
        fmt = lambda k: ("%8.4f" % r[k]) if k in r else "%8s" % "-"
        print("%-26s %s %s %s %s  %s" % (name, fmt("nrmse"), fmt("nrmse_8"), fmt("floor_8"),
                                          ("%+7.1f%%" % (100 * r["mean"])) if "mean" in r else "%8s" % "-",
                                          " / ".join(" ".join("%+.0f%%" % (100 * v) for v in row)
                                                     for row in r.get("regions", []))))
    if args.json:
        Path(args.json).write_text(json.dumps(results, indent=1) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
