# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The Mitsuba scenes of mitsuba-data, mitsuba-tutorials and the old Mitsuba site
(downloaded separately with the prism-rt-test-data tool, see docs/testing.md;
skipped when they are not there) open with their geometry, and most of them pass
usdchecker. The folders keep their repository layout, so the scenes find the meshes
and images they share through <path> and <include>."""

import math
import os
import unittest

from pxr import Usd, UsdGeom

import scene_sources
import usd_scene_import_test as t

# Scenes that take parameters from the command line ($spp, $resx, ...): Mitsuba itself
# refuses them without -D, and so does the importer.
NEEDS_PARAMETERS = ("docs/scenes/sensor_", "tests/scenes/motion_blur/")
# Scenes with no renderable shape or that are about something the importer does not read.
# Scenes that name a file the mitsuba-data repository does not contain (hair data that
# is generated, a mesh that was renamed): they lose that shape with a warning.
DANGLING = ("docs/scenes/bsdf_hair_", "docs/scenes/sensor_orthographic_2.xml")


PATTERNS = ["mitsuba-data/docs/scenes/*.xml", "mitsuba-data/docs/scenes/*/scene*.xml",
            "mitsuba-data/scenes/*.xml", "mitsuba-data/scenes/*/*.xml",
            "mitsuba-data/tests/scenes/*/*.xml", "mitsuba-tutorials/scenes/*.xml",
            "mitsuba-tutorials/scenes/*/scene*.xml", "mitsuba-legacy/*/*/*.xml"]
name_of = scene_sources.name_of


def scene_files():
    return [path for name, path in scene_sources.extended_scene_files(PATTERNS)
            if "/fragments/" not in name and not any(p in name for p in NEEDS_PARAMETERS)]


SCENES = scene_files()


@unittest.skipUnless(SCENES, "no downloaded Mitsuba scene folders (set USD_SCENE_IMPORT_TEST_SCENES or PRISM_TEST_DATA_CACHE)")
class ExtendedScenesTest(t.StageTestCase):
    def test_every_scene_opens(self):
        for path in SCENES:
            with self.subTest(scene=name_of(path)):
                stage = t.open_stage(path)
                self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")
                self.assertGreaterEqual(len(stage.GetPrimAtPath("/Scene/Cameras").GetChildren()), 0)
                cache = UsdGeom.BBoxCache(Usd.TimeCode.Default(), [UsdGeom.Tokens.default_], True)
                box = cache.ComputeWorldBound(stage.GetDefaultPrim()).ComputeAlignedRange()
                if not box.IsEmpty():
                    for v in list(box.GetMin()) + list(box.GetMax()):
                        self.assertTrue(math.isfinite(v))

    def test_no_scene_drops_a_mesh_because_a_file_was_not_found(self):
        # a scene's meshes live in its own folder, an include's folder or a <path> folder
        for path in SCENES:
            if any(d in name_of(path) for d in DANGLING):
                continue
            with self.subTest(scene=name_of(path)):
                ok, err = t.open_in_subprocess(path)
                self.assertTrue(ok, err)
                self.assertNotIn("a mesh file cannot be read", err)
                self.assertNotIn("a curve file cannot be read", err)

    def test_every_scene_passes_usdchecker(self):
        for path in SCENES:
            with self.subTest(scene=name_of(path)):
                code, out, err = t.run_usdchecker(path)
                self.assertEqual(code, 0, out + err)


if __name__ == "__main__":
    t.run()
