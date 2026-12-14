# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The plugin opens Mitsuba scenes as USD stages."""

import os
import unittest

from pxr import Tf, Usd, UsdGeom

import usd_scene_import_test as t


class OpenTest(t.StageTestCase):
    def test_fixture_opens_as_a_stage(self):
        stage = t.open_stage(t.data("minimal.xml"))
        prim = stage.GetDefaultPrim()
        self.assertTrue(prim)
        self.assertEqual(prim.GetPath(), "/Scene")
        self.assertEqual(prim.GetTypeName(), "Xform")
        self.assertEqual(UsdGeom.GetStageUpAxis(stage), "Y")
        self.assertEqual(UsdGeom.GetStageMetersPerUnit(stage), 1.0)
        note = stage.GetRootLayer().customLayerData["mitsuba"]
        self.assertEqual(note["version"], "3.0.0")

    def test_old_scene_version_is_accepted_and_recorded(self):
        stage = t.open_stage(t.data("legacy_0_5.xml"))
        self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")
        self.assertEqual(stage.GetRootLayer().customLayerData["mitsuba"]["version"], "0.5.0")

    def test_the_format_is_the_mitsuba_one(self):
        from pxr import Sdf
        fmt = Sdf.FileFormat.FindByExtension("xml")
        self.assertTrue(fmt)
        self.assertEqual(fmt.formatId, "mitsuba")
        self.assertEqual(fmt.target, "usd")

    def test_flattened_stage_matches_the_golden_file(self):
        self.assertGolden(t.data("minimal.xml"), t.data("minimal.usda"))

    def test_usdcat_flattens(self):
        code, out, err = t.run_tool("usdcat", "--flatten", t.data("minimal.xml"))
        self.assertEqual(code, 0, err)
        self.assertIn('def Xform "Scene"', out)
        self.assertIn("upAxis", out)

    def test_usdcat_writes_a_usda_file_from_the_xml(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            target = os.path.join(folder, "scene.usda")
            code, out, err = t.run_tool("usdcat", t.data("minimal.xml"), "-o", target)
            self.assertEqual(code, 0, err)
            stage = Usd.Stage.Open(target)
            self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")

    def test_it_can_be_referenced_from_a_usd_file(self):
        stage = Usd.Stage.CreateInMemory()
        prim = stage.DefinePrim("/World/Imported", "Xform")
        prim.GetReferences().AddReference(t.data("minimal.xml"))
        self.assertTrue(stage.GetPrimAtPath("/World/Imported"))
        self.assertEqual(prim.GetTypeName(), "Xform")

    def test_it_cannot_be_written(self):
        stage = t.open_stage(t.data("minimal.xml"))
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaises(Exception):
                stage.GetRootLayer().Export(os.path.join(folder, "out.xml"), args={"format": "mitsuba"})


class RejectedFilesTest(t.StageTestCase):
    def assertRejected(self, name, fragment):
        ok, err = t.open_in_subprocess(t.data(name))
        self.assertFalse(ok, "%s opened" % name)
        self.assertIn(fragment, err)
        return err

    def test_another_xml_root_gives_a_clear_error(self):
        err = self.assertRejected("not_a_scene.xml", "not a Mitsuba scene")
        # The message names the problem, not the file's content (the root
        # element of the fixture is <robot>).
        self.assertNotIn("robot", err)

    def test_missing_version_is_an_error(self):
        self.assertRejected("no_version.xml", "no version attribute")

    def test_malformed_xml_is_an_error_with_a_line(self):
        err = self.assertRejected("malformed.xml", "well-formed")
        self.assertIn("line ", err)

    def test_empty_file_is_an_error(self):
        self.assertRejected("empty.xml", "well-formed")

    def test_in_process_open_raises(self):
        with self.assertRaises(Tf.ErrorException) as context:
            Usd.Stage.Open(t.data("not_a_scene.xml"))
        self.assertIn("not a Mitsuba scene", str(context.exception))


if __name__ == "__main__":
    t.run()
