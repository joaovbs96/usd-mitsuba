# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression scenes: bitmaps (with the image orientation checked against
Mitsuba 3), checkerboards and mesh attributes."""

from pxr import UsdGeom

import usd_scene_import_test as t
import regression_support as r
from regression_support import source, shader_id, value


class BitmapTest(r.SceneTestCase):
    scene_name = "texture_bitmap"

    def test_wrap_filter_and_colour_space(self):
        image = source(self.surface("TiledShape"), "base_color")
        self.assertEqual(shader_id(image), "ND_image_color3")
        self.assertEqual(value(image, "uaddressmode"), "mirror")
        self.assertEqual(value(image, "filtertype"), "closest")
        self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "srgb_texture")
        hdr = source(self.surface("SkyShape"), "base_color")
        self.assertEqual(hdr.GetInput("file").GetAttr().GetColorSpace(), "lin_rec709")

    def test_raw_data_image_on_a_float_input(self):
        material = self.material_of("ScratchedShape")
        images = [s for s in r.shaders_in(material) if shader_id(s) == "ND_image_color3"]
        self.assertEqual(len(images), 1)
        self.assertEqual(images[0].GetInput("file").GetAttr().GetColorSpace(), "raw")
        self.assertEqual(value(images[0], "vaddressmode"), "clamp")

    def test_a_number_is_the_luminance_of_the_decoded_colour(self):
        # Mitsuba decodes an 8-bit bitmap as sRGB unless raw, then takes its
        # luminance, also when the value is used as a roughness.
        material = self.material_of("DecodedShape")
        shaders = r.shaders_in(material)
        images = [s for s in shaders if shader_id(s) == "ND_image_color3"]
        self.assertEqual(len(images), 1)
        self.assertEqual(images[0].GetInput("file").GetAttr().GetColorSpace(), "srgb_texture")
        self.assertTrue(any(shader_id(s) == "ND_luminance_color3" for s in shaders))


class OrientationTest(r.SceneTestCase):
    """Mitsuba 3 (scalar_rgb, 3.9) renders this scene with the rectangle blue
    and the OBJ quad red at their +y edge. The authored st and MaterialX's
    convention (v = 0 is the bottom row of an image) give the same."""

    scene_name = "texture_orientation"

    def st_at_top(self, name):
        mesh = UsdGeom.Mesh(self.shape(name))
        points = mesh.GetPointsAttr().Get()
        indices = mesh.GetFaceVertexIndicesAttr().Get()
        st = UsdGeom.PrimvarsAPI(mesh).GetPrimvar("st").Get()
        return {round(st[i][1], 6) for i, v in enumerate(indices) if points[v][1] > 0}

    def test_the_rectangle_shows_the_images_bottom_row_at_its_top_edge(self):
        self.assertEqual(self.st_at_top("Rectangle"), {0.0})

    def test_the_obj_quad_shows_the_images_top_row_at_its_top_edge(self):
        self.assertEqual(self.st_at_top("Quad"), {1.0})

    def test_the_lookup_does_not_flip_again(self):
        image = source(self.surface("Rectangle"), "base_color")
        self.assertEqual(shader_id(source(image, "texcoord")), "ND_geompropvalue_vector2")


class CheckerboardTest(r.SceneTestCase):
    scene_name = "texture_checkerboard"

    def test_checkerboard_with_a_nested_bitmap(self):
        mix = source(self.surface("FloorShape"), "base_color")
        self.assertEqual(shader_id(mix), "ND_mix_color3")
        self.assertVecClose(value(mix, "bg"), (0.9, 0.9, 0.9))
        self.assertEqual(shader_id(source(mix, "fg")), "ND_image_color3")

    def test_checkerboard_on_a_float(self):
        material = self.material_of("PatchyShape")
        ids = {shader_id(s) for s in r.shaders_in(material)}
        self.assertIn("ND_mix_float", ids)


class MeshAttributeTest(r.SceneTestCase):
    scene_name = "texture_mesh_attribute"

    def primvar_readers(self, shape):
        return [s for s in r.shaders_in(self.material_of(shape))
                if shader_id(s).startswith("ND_geompropvalue_")
                and value(s, "geomprop") != "st"]

    def test_vertex_color_reads_display_color(self):
        reader = source(self.surface("Painted"), "base_color")
        self.assertEqual(shader_id(reader), "ND_geompropvalue_color3")
        self.assertEqual(value(reader, "geomprop"), "displayColor")
        self.assertTrue(UsdGeom.PrimvarsAPI(self.shape("Painted")).GetPrimvar("displayColor"))

    def test_a_colour_stored_as_color_channels_fills_display_color(self):
        reader = source(self.surface("Channels"), "base_color")
        self.assertEqual(value(reader, "geomprop"), "displayColor")
        colours = UsdGeom.PrimvarsAPI(self.shape("Channels")).GetPrimvar("displayColor").Get()
        self.assertEqual([tuple(c) for c in colours], [(1, 0, 0), (0, 1, 0), (0, 0, 1)])

    def test_other_vertex_attributes_read_a_primvar_of_the_same_name(self):
        readers = self.primvar_readers("Heat")
        self.assertEqual([value(s, "geomprop") for s in readers], ["vertex_temperature"])
        self.assertEqual(shader_id(readers[0]), "ND_geompropvalue_float")
        flow = source(self.surface("Flow"), "base_color")
        self.assertEqual(value(flow, "geomprop"), "vertex_flow")
        self.assertTrue(UsdGeom.PrimvarsAPI(self.shape("Flow")).GetPrimvar("vertex_flow"))

    def test_face_attributes_read_a_uniform_primvar_of_the_same_name(self):
        self.assertNotIn("face attribute", self.dropped())
        reader = source(self.surface("Faces"), "base_color")
        self.assertEqual(shader_id(reader), "ND_geompropvalue_color3")
        self.assertEqual(value(reader, "geomprop"), "face_color")
        colours = UsdGeom.PrimvarsAPI(self.shape("Faces")).GetPrimvar("face_color")
        self.assertEqual(colours.GetInterpolation(), UsdGeom.Tokens.uniform)
        self.assertEqual([tuple(c) for c in colours.Get()], [(1, 0.5, 0), (0, 0.5, 1)])
        weights = self.primvar_readers("FaceWeight")
        self.assertEqual([value(s, "geomprop") for s in weights], ["face_weight"])
        weight = UsdGeom.PrimvarsAPI(self.shape("FaceWeight")).GetPrimvar("face_weight")
        self.assertEqual(weight.GetInterpolation(), UsdGeom.Tokens.uniform)
        self.assertEqual(list(weight.Get()), [0.25, 0.75])


if __name__ == "__main__":
    t.run()
