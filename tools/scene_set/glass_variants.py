# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Writes three variants of the fetched glass-of-water scene next to it.

  python glass_variants.py --scenes <folder>

<folder>/resources-glass-of-water/glass-of-water/ receives (box pixel filter,
everything else as in scene_v3.xml):

- variant_no_bubbles.xml: the five `AirIce` shapes (the air bubbles in the
  ice cubes and in the water at the bottom of the glass) removed.
- variant_bubbles_ior1.xml: the bubbles kept with int_ior 1 instead of 0.763.
- variant_smooth_floor.xml: the floor a smooth `conductor` (same eta, k and
  specular_reflectance) instead of the GGX `roughconductor` with alpha 0.1.

The scene gives each interface a relative IOR (bubbles: 0.763 = 1 / 1.31,
air inside ice). A renderer that nests dielectrics divides by the IOR of the
enclosing object instead (0.763 / 1.31 inside an ice cube), so the two kinds
of renderer agree on the scene without bubbles, and a nesting renderer needs
the bubbles' absolute IOR (1) to give Mitsuba's relative one. The floor is
seen at grazing angles and lit far from its mirror direction, where a
multiple-scattering-compensated rough metal reflects more than Mitsuba's
single-scattering one; the smooth floor removes that lobe from both.

Render them like the other scenes (640 x 360, 256 spp):

  mitsuba -m scalar_rgb -D resx=640 -D resy=360 -D spp=256 -o mitsuba/glass-of-water_no_bubbles.exr <file>
"""
import argparse
import re
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--scenes", required=True, help="fetch cache of prism-rt-test-data (PRISM_TEST_DATA_CACHE)")
    args = parser.parse_args()
    folder = Path(args.scenes) / "resources-glass-of-water" / "glass-of-water"
    text = (folder / "scene_v3.xml").read_text(encoding="utf-8")
    text = re.sub(r'<rfilter\s+type="[^"]*"\s*(/>|>.*?</rfilter>)', '<rfilter type="box"/>', text, flags=re.S)
    no_bubbles = re.sub(r'\s*<shape type="obj" id="AirIce_\d+">.*?</shape>', "", text, flags=re.S)
    ior1 = text.replace('<float name="int_ior" value="0.763" />', '<float name="int_ior" value="1.0" />')
    floor = re.search(r'<bsdf type="twosided" id="FloorBSDF">.*?</bsdf>\s*</bsdf>', text, flags=re.S)
    if no_bubbles == text or ior1 == text or not floor:
        raise SystemExit("unexpected scene_v3.xml: no AirIce shapes or no FloorBSDF")
    smooth = floor.group(0).replace('type="roughconductor"', 'type="conductor"')
    smooth = re.sub(r'\s*<float name="alpha"[^>]*/>|\s*<string name="distribution"[^>]*/>', "", smooth)
    smooth_floor = text[:floor.start()] + smooth + text[floor.end():]
    (folder / "variant_no_bubbles.xml").write_text(no_bubbles, encoding="utf-8")
    (folder / "variant_bubbles_ior1.xml").write_text(ior1, encoding="utf-8")
    (folder / "variant_smooth_floor.xml").write_text(smooth_floor, encoding="utf-8")
    print("wrote variant_no_bubbles.xml, variant_bubbles_ior1.xml and variant_smooth_floor.xml in", folder)


if __name__ == "__main__":
    main()
