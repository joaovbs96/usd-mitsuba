# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The invalidValues file format argument, the colour space tag on colour
constants and the file's normals kept next to flat ones."""

import unittest

from pxr import Tf, UsdShade

import usd_scene_import_test as t


def surface_of(stage, material_path):
    material = UsdShade.Material(stage.GetPrimAtPath(material_path))
    return UsdShade.Shader(material.ComputeSurfaceSource("mtlx")[0].GetPrim())


class InvalidValuesTest(t.StageTestCase):
    def test_drop_is_the_default_and_keeps_the_rest(self):
        for args in ({}, {"invalidValues": "drop"}, {"invalidValues": "DROP"}):
            with self.subTest(args=args):
                stage = t.open_stage(t.data("unsupported.xml"), **args)
                self.assertTrue(stage.GetPrimAtPath("/Scene/Shapes/Ball"))
                self.assertFalse(stage.GetPrimAtPath("/Scene/Shapes/Fur"))
                dropped = stage.GetRootLayer().customLayerData["mitsuba"]["dropped"]
                self.assertEqual(len(dropped), 1)
                self.assertIn("hair", dropped[0])

    def test_refuse_refuses_a_file_with_a_dropped_element(self):
        for value in ("refuse", "Refuse"):
            with self.subTest(value=value):
                with self.assertRaises(Tf.ErrorException) as context:
                    t.open_stage(t.data("unsupported.xml"), invalidValues=value)
                self.assertIn("refused", str(context.exception))

    def test_refuse_opens_a_file_with_nothing_to_drop(self):
        stage = t.open_stage(t.data("minimal.xml"), invalidValues="refuse")
        self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")
        self.assertTrue(stage.GetPrimAtPath("/Scene/Shapes"))

    def test_an_unknown_value_is_an_error_that_does_not_echo_it(self):
        for value in ("zzmarker", "warn", "error", ""):
            with self.subTest(value=value):
                with self.assertRaises(Tf.ErrorException) as context:
                    t.open_stage(t.data("minimal.xml"), invalidValues=value)
                # USD adds its own line with the whole path; the plugin's line
                # names the argument and not the value.
                ours = [line for line in str(context.exception).splitlines()
                        if "must be drop or refuse" in line]
                self.assertEqual(len(ours), 1)
                self.assertIn("invalidValues", ours[0])
                self.assertNotIn("zzmarker", ours[0])

    def test_refuse_in_a_subprocess_names_the_argument(self):
        ok, err = t.open_in_subprocess(
            t.data("unsupported.xml") + ":SDF_FORMAT_ARGS:invalidValues=refuse")
        self.assertFalse(ok)
        self.assertIn("invalidValues=refuse", err)


class ColourSpaceTest(t.StageTestCase):
    def test_colour_constants_are_tagged_linear_rec709(self):
        stage = t.open_stage(t.data("lights.xml"))
        checked = 0
        for prim in stage.Traverse():
            if prim.GetPath().HasPrefix("/Scene/Materials") and prim.IsA(UsdShade.Shader):
                for shader_input in UsdShade.Shader(prim).GetInputs():
                    attr = shader_input.GetAttr()
                    if str(attr.GetTypeName()) == "color3f" and not shader_input.HasConnectedSource():
                        self.assertEqual(attr.GetColorSpace(), "lin_rec709", attr.GetPath())
                        checked += 1
        self.assertGreaterEqual(checked, 3)  # base_color and two emission colours

    def test_the_default_base_color_is_tagged(self):
        stage = t.open_stage(t.data("minimal.xml"))
        base = surface_of(stage, "/Scene/Materials/Default").GetInput("base_color")
        self.assertEqual(base.GetAttr().GetColorSpace(), "lin_rec709")


class FileNormalsTest(t.StageTestCase):
    def setUp(self):
        self.stage = t.open_stage(t.data("file_normals.xml"))

    def test_flat_normals_keep_the_files_normals_as_data(self):
        flat = self.stage.GetPrimAtPath("/Scene/Shapes/Flat")
        self.assertTrue(flat)
        attr = flat.GetAttribute("mitsuba:fileNormals")
        self.assertTrue(attr)
        self.assertEqual(str(attr.GetTypeName()), "normal3f[]")
        self.assertEqual(attr.GetMetadata("interpolation"), "faceVarying")
        self.assertEqual(len(attr.Get()), 4)
        self.assertEqual(tuple(attr.Get()[0]), (0, 0, 1))
        # The normals in use are the flat ones, one per face.
        normals = flat.GetAttribute("normals")
        self.assertEqual(normals.GetMetadata("interpolation"), "uniform")
        self.assertEqual(len(normals.Get()), 1)

    def test_a_mesh_that_keeps_its_normals_has_no_extra_attribute(self):
        kept = self.stage.GetPrimAtPath("/Scene/Shapes/Kept")
        self.assertFalse(kept.GetAttribute("mitsuba:fileNormals"))
        self.assertEqual(len(kept.GetAttribute("normals").Get()), 4)


if __name__ == "__main__":
    t.run()
