# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Renders the scenes of scenes.json with Mitsuba 3.

  python render_mitsuba.py --set <scene set folder> --scenes <folder>
                           [--variant scalar_rgb] [--out mitsuba] [--only NAME ...]
                           [--keep-filter] [--seed 0] [--dry-run] [--spp N] [--passes P]

--scenes is the fetch cache of prism-rt-test-data (default: the environment variable
PRISM_TEST_DATA_CACHE), where each real scene is
<folder>/resources-<scene>/<scene>/scene_v3.xml. The synthetic scenes are read
from the scene set folder (--set; it holds scenes.json). A scene whose file is
missing is skipped with a message.

Each scene is rendered at the resolution and sample count of scenes.json
(passed as the file's own `$` parameters), seed 0 (--seed), and written to
<out>/<name>.exr (linear Rec. 709, as Mitsuba's RGB variants and PrismRT's
EXR output are).

--spp N renders N samples per pixel instead; --passes P averages P renders of
that many samples (seeds seed * P to seed * P + P - 1), for sample counts a
single wavefront (llvm/cuda variants) would not fit in memory.

Pixel filter: PrismRT integrates each pixel as a box. The real scenes ask for
Mitsuba's `tent` (matpreview for `gaussian`); unless --keep-filter is given, a
copy of the file with `<rfilter type="box"/>` is written next to it (so its
relative paths still resolve), rendered and deleted. The synthetic scenes
already use a box filter.

--dry-run prints the equivalent `mitsuba` command lines instead (they keep
the file's own filter and render one pass).
"""
import argparse
import json
import os
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
SET = None
RFILTER = re.compile(r'<rfilter\s+type="[^"]*"\s*(/>|>.*?</rfilter>)', re.S)


def scene_path(scene, root):
    if scene["source"] == "synthetic":
        return SET / scene["file"]
    return Path(root) / ("resources-" + scene["name"]) / scene["name"] / "scene_v3.xml" if root else None


def command(scene, path, variant, out, spp=None):
    values = dict(scene["defines"], **({"spp": spp} if spp else {}))
    defines = " ".join("-D %s=%s" % kv for kv in values.items())
    return "mitsuba -m %s %s -o %s %s" % (variant, defines, Path(out) / (scene["name"] + ".exr"), path)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--scenes", default=os.environ.get("PRISM_TEST_DATA_CACHE"),
                        help="fetch cache of the real scenes (default: $PRISM_TEST_DATA_CACHE)")
    parser.add_argument("--variant", default="scalar_rgb")
    parser.add_argument("--out", default="mitsuba")
    parser.add_argument("--only", nargs="+", default=None)
    parser.add_argument("--keep-filter", action="store_true")
    parser.add_argument("--seed", type=int, default=0, help="another seed gives a noise-floor render")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--spp", type=int, default=None, help="samples per pixel and pass (default: scenes.json)")
    parser.add_argument("--passes", type=int, default=1, help="average this many passes of --spp samples")
    parser.add_argument("--set", required=True, help="folder with scenes.json and the synthetic scenes")
    args = parser.parse_args()
    global SET
    SET = Path(args.set).resolve()

    scenes = json.loads((SET / "scenes.json").read_text())["scenes"]
    if args.only:
        scenes = [s for s in scenes if s["name"] in args.only]
    out = Path(args.out)

    if args.dry_run:
        for scene in scenes:
            path = scene_path(scene, args.scenes or "<scenes>")
            print(command(scene, path, args.variant, out, args.spp))
        return 0

    # Dr.Jit 1.5 faults while unloading a system LLVM-C.dll at exit, even for scalar variants.
    if args.variant.startswith("scalar_"):
        os.environ.setdefault("DRJIT_LIBLLVM_PATH", str(HERE / "no-llvm" / "LLVM-C.dll"))
    import mitsuba as mi
    mi.set_variant(args.variant)
    out.mkdir(parents=True, exist_ok=True)
    failed = 0
    for scene in scenes:
        path = scene_path(scene, args.scenes)
        if path is None or not path.is_file():
            print("skip %s: %s not found (pass --scenes)" % (scene["name"], path))
            continue
        text = path.read_text(encoding="utf-8")
        load = path
        temporary = None
        if not args.keep_filter and RFILTER.search(text) and scene["source"] != "synthetic":
            temporary = path.with_name(".scene_set_box_" + path.name)
            temporary.write_text(RFILTER.sub('<rfilter type="box"/>', text), encoding="utf-8")
            load = temporary
        try:
            spp = args.spp or scene["spp"]
            print("render %s (%d x %d, %d spp x %d)" % (scene["name"], scene["width"], scene["height"], spp,
                                                      args.passes), flush=True)
            defines = {k: str(v) for k, v in scene["defines"].items()}
            loaded = mi.load_file(str(load), **defines)
            image = None
            for i in range(args.passes):
                part = mi.render(loaded, spp=spp, seed=args.seed * args.passes + i)
                image = part if image is None else image + part
            if args.passes > 1:
                image = image / args.passes
            mi.Bitmap(image).write(str(out / (scene["name"] + ".exr")))
        except Exception as error:  # report and go on with the next scene
            failed += 1
            print("FAILED %s: %s" % (scene["name"], error), file=sys.stderr)
        finally:
            if temporary is not None:
                temporary.unlink(missing_ok=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
