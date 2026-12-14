# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Materials on the authored stage: one material per bsdf, bindings, OpenPBR
inputs, texture nodes, emission on emitting shapes, dropped bsdfs, both values
of invalidValues, the checker and a golden file."""

import math
import os
import unittest

from pxr import Tf, Usd, UsdShade

import usd_scene_import_test as t

SURFACE_ID = "ND_open_pbr_surface_surfaceshader"


def luminance(rgb):
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]


def surface_of(material):
    return UsdShade.Shader(material.ComputeSurfaceSource("mtlx")[0].GetPrim())


def source_of(shader, name):
    """The shader an input is connected to, or None."""
    inp = shader.GetInput(name)
    if not inp:
        return None
    sources = inp.GetConnectedSources()[0]
    return UsdShade.Shader(sources[0].source.GetPrim()) if sources else None


def shader_id(shader):
    return shader.GetIdAttr().Get()


def value(shader, name):
    inp = shader.GetInput(name)
    return inp.Get() if inp else None


class MaterialsFixtureTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("materials.xml"))

    def material_of(self, shape):
        prim = self.stage.GetPrimAtPath("/Scene/Shapes/" + shape)
        self.assertTrue(prim, shape)
        return UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]

    def surface(self, shape):
        return surface_of(self.material_of(shape))

    def test_one_material_per_bsdf_named_by_its_id(self):
        names = [c.GetName() for c in self.stage.GetPrimAtPath("/Scene/Materials").GetChildren()]
        for bsdf in ("Matte", "Painted", "Floor", "Plastic", "Glass", "Frosted", "Pane", "Gold",
                     "Mirror", "Disney", "Leaf", "Mixed", "Bumpy", "Mapped", "Coated", "Ghost"):
            self.assertIn(bsdf, names)
        self.assertIn("Default", names)
        # an inline bsdf gets "<type>_<n>" and a shape without one the default
        self.assertIn("diffuse_0", names)
        # the unsupported bsdf has no material
        self.assertNotIn("Shiny", names)
        self.assertEqual(len(names), len(set(names)))

    def test_bindings_follow_the_bsdf_of_each_shape(self):
        self.assertEqual(self.material_of("MatteShape").GetPath(), "/Scene/Materials/Matte")
        # shapes that share a bsdf share the material
        self.assertEqual(self.material_of("SharedShape").GetPath(), "/Scene/Materials/Matte")
        self.assertEqual(self.material_of("InlineShape").GetPath(), "/Scene/Materials/diffuse_0")
        self.assertEqual(self.material_of("PlainShape").GetPath(), "/Scene/Materials/Default")
        # the unsupported bsdf leaves the shape on the default
        self.assertEqual(self.material_of("ShinyShape").GetPath(), "/Scene/Materials/Default")
        self.assertEqual(self.material_of("PaintedShape").GetPath(), "/Scene/Materials/Painted")

    def test_diffuse_constants_and_colour_space(self):
        s = self.surface("MatteShape")
        self.assertEqual(shader_id(s), SURFACE_ID)
        self.assertVecClose(s.GetInput("base_color").Get(), (0.2, 0.3, 0.4))
        self.assertEqual(s.GetInput("base_color").GetAttr().GetColorSpace(), "lin_rec709")
        self.assertEqual(value(s, "specular_weight"), 0)

    def test_default_material_is_half_grey_diffuse(self):
        s = surface_of(self.material_of("PlainShape"))
        self.assertVecClose(s.GetInput("base_color").Get(), (0.5, 0.5, 0.5))
        self.assertEqual(value(s, "specular_weight"), 0)

    def test_two_sided_bsdf_makes_the_prim_double_sided(self):
        for shape, want in (("PaintedShape", True), ("LeafShape", True), ("MatteShape", False)):
            prim = self.stage.GetPrimAtPath("/Scene/Shapes/" + shape)
            self.assertEqual(prim.GetAttribute("doubleSided").Get(), want, shape)

    def test_bitmap_albedo_is_an_srgb_image_with_the_files_path(self):
        image = source_of(self.surface("PaintedShape"), "base_color")
        self.assertEqual(shader_id(image), "ND_image_color3")
        path = value(image, "file").path
        self.assertEqual(path, "textures/albedo.png")
        self.assertTrue(os.path.exists(os.path.join(os.path.dirname(t.data("materials.xml")), path)))
        self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "srgb_texture")
        self.assertEqual(value(image, "uaddressmode"), "periodic")
        coords = source_of(image, "texcoord")
        self.assertEqual(shader_id(coords), "ND_geompropvalue_vector2")
        self.assertEqual(value(coords, "geomprop"), "st")

    def test_checkerboard_is_a_parity_mix_of_floor_of_the_scaled_uv(self):
        mix = source_of(self.surface("FloorShape"), "base_color")
        self.assertEqual(shader_id(mix), "ND_mix_color3")
        # mix(bg, fg, parity): even cells (color0) are the background
        self.assertVecClose(mix.GetInput("bg").Get(), (0.7, 0.7, 0.7))
        self.assertVecClose(mix.GetInput("fg").Get(), (0.2, 0.2, 0.2))
        parity = source_of(mix, "mix")
        self.assertEqual(shader_id(parity), "ND_modulo_float")
        cell = source_of(source_of(parity, "in1"), "in1")
        self.assertEqual(shader_id(cell), "ND_floor_vector2")
        # cells of 2 * 8 * uv with v flipped to Mitsuba's row order: (16 u, 16 - 16 v)
        offset = source_of(cell, "in")
        self.assertEqual(shader_id(offset), "ND_add_vector2")
        self.assertEqual(tuple(offset.GetInput("in2").Get()), (0.0, 16.0))
        scale = source_of(offset, "in1")
        self.assertEqual(shader_id(scale), "ND_multiply_vector2")
        self.assertEqual(tuple(scale.GetInput("in2").Get()), (16.0, -16.0))

    def test_plastic_maps_ior_roughness_and_an_albedo_match(self):
        s = self.surface("PlasticShape")
        self.assertAlmostEqual(value(s, "specular_ior"), 1.49 / 1.000277, places=5)
        self.assertAlmostEqual(value(s, "specular_roughness"), 0.3, places=6)  # sqrt(0.09)
        self.assertEqual(value(s, "specular_weight"), 1)
        base = s.GetInput("base_color").Get()
        # the diffuse reflectance 0.8 is renormalised for the interface losses
        self.assertTrue(0.7 < base[0] < 1.0, base)
        self.assertTrue(0.05 < base[1] < 0.2, base)

    def test_dielectrics(self):
        glass = self.surface("GlassShape")
        self.assertEqual(value(glass, "transmission_weight"), 1)
        self.assertAlmostEqual(value(glass, "specular_ior"), 1.333 / 1.00028, places=5)
        self.assertEqual(value(glass, "specular_roughness"), 0)
        self.assertFalse(value(glass, "geometry_thin_walled"))
        self.assertTrue(value(self.surface("PaneShape"), "geometry_thin_walled"))

    def test_textured_alpha_is_the_square_root_of_the_texture(self):
        power = source_of(self.surface("FrostedShape"), "specular_roughness")
        self.assertEqual(shader_id(power), "ND_power_float")
        self.assertEqual(value(power, "in2"), 0.5)
        scaled = source_of(power, "in1")
        self.assertEqual(shader_id(scaled), "ND_multiply_float")
        extract = source_of(scaled, "in1")
        self.assertEqual(shader_id(extract), "ND_extract_color3")
        # the luminance of the colour the image decodes to
        luma = source_of(extract, "in")
        self.assertEqual(shader_id(luma), "ND_luminance_color3")
        image = source_of(luma, "in")
        self.assertEqual(shader_id(image), "ND_image_color3")
        # a raw image is data
        self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "raw")

    def test_conductors_use_the_table_and_the_edge_tint(self):
        gold = self.surface("GoldShape")
        self.assertEqual(value(gold, "base_metalness"), 1)
        base = gold.GetInput("base_color").Get()
        # gold: high red, lower green and blue reflectance at normal incidence
        self.assertTrue(base[0] > 0.9 and base[2] < base[1] < base[0], base)
        self.assertTrue(all(0 <= c <= 1 for c in gold.GetInput("specular_color").Get()))
        # Beckmann alpha 0.1 as the GGX alpha of the same highlight core
        self.assertAlmostEqual(value(gold, "specular_roughness"),
                               math.sqrt(0.1 / 1.1), places=6)
        mirror = self.surface("MirrorShape")
        self.assertVecClose(mirror.GetInput("base_color").Get(), (1, 1, 1))
        self.assertFalse(mirror.GetInput("specular_color"))
        self.assertEqual(value(mirror, "specular_roughness"), 0)

    def test_principled_parameters(self):
        s = self.surface("DisneyShape")
        self.assertAlmostEqual(value(s, "base_metalness"), 0.4, places=6)
        self.assertAlmostEqual(value(s, "specular_roughness"), 0.3, places=6)
        # Mitsuba weights the clearcoat lobe by 0.25.
        self.assertAlmostEqual(value(s, "coat_weight"), 0.25 * 0.5, places=6)
        self.assertEqual(value(s, "coat_darkening"), 0)
        # gloss 0.8: alpha = lerp(0.1, 0.001, 0.8) = 0.0208
        self.assertAlmostEqual(value(s, "coat_roughness"), math.sqrt(0.0208), places=5)

    def test_mask_is_an_opacity_texture_on_a_double_sided_surface(self):
        s = self.surface("LeafShape")
        image = source_of(source_of(source_of(s, "geometry_opacity"), "in"), "in")
        self.assertEqual(shader_id(image), "ND_image_color3")
        self.assertEqual(value(image, "file").path, "textures/mask.png")
        self.assertVecClose(s.GetInput("base_color").Get(), (0.1, 0.5, 0.1))

    def test_blend_is_a_mix_of_two_surfaces(self):
        mix = surface_of(self.material_of("MixedShape"))
        self.assertEqual(shader_id(mix), "ND_mix_surfaceshader")
        self.assertAlmostEqual(value(mix, "mix"), 0.3, places=6)
        first, second = source_of(mix, "bg"), source_of(mix, "fg")
        self.assertAlmostEqual(first.GetInput("base_color").Get()[0], 0.2, places=6)  # Matte
        self.assertEqual(value(second, "base_metalness"), 1)                   # Gold

    def test_bump_and_normal_maps_connect_to_geometry_normal(self):
        bump = source_of(self.surface("BumpyShape"), "geometry_normal")
        self.assertEqual(shader_id(bump), "ND_bump_vector3")
        # 0.5 * 16 over the rectangle's length of 2 per unit of st.
        self.assertAlmostEqual(value(bump, "scale"), 4, places=5)
        height = source_of(source_of(source_of(bump, "height"), "in"), "in")
        self.assertEqual(shader_id(height), "ND_image_color3")
        normal = source_of(self.surface("MappedShape"), "geometry_normal")
        # Green along Mitsuba's n x dp/du: the bitangent of the flipped st is negated.
        self.assertEqual(shader_id(normal), "ND_normalmap_vector2")
        self.assertEqual(tuple(value(normal, "scale")), (1, -1))
        image = source_of(normal, "in")
        self.assertEqual(shader_id(image), "ND_image_vector3")
        self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "raw")

    def test_coating_adds_a_tinted_coat_over_the_nested_bsdf(self):
        s = self.surface("CoatedShape")
        self.assertEqual(value(s, "coat_weight"), 1)
        self.assertAlmostEqual(value(s, "coat_ior"), 1.7 / 1.000277, places=5)
        color = s.GetInput("coat_color").Get()
        for got, sigma in zip(color, (0.1, 0.2, 0.5)):
            self.assertAlmostEqual(got, math.exp(-2 * sigma * 5), places=5)
        self.assertEqual(value(s, "base_metalness"), 1)  # still gold below

    def test_null_is_invisible(self):
        self.assertEqual(value(self.surface("GhostShape"), "geometry_opacity"), 0)

    def test_an_emitting_shape_keeps_its_bsdf_and_adds_emission(self):
        material = self.material_of("LampShape")
        self.assertEqual(material.GetPath(), "/Scene/Materials/LampShape_Emission")
        s = surface_of(material)
        self.assertAlmostEqual(value(s, "emission_luminance"), 5.0, places=5)
        self.assertAlmostEqual(luminance(s.GetInput("emission_color").Get()), 1.0, places=5)
        # it still reflects like the plastic it was bound to
        plastic = self.surface("PlasticShape")
        self.assertEqual(tuple(s.GetInput("base_color").Get()),
                         tuple(plastic.GetInput("base_color").Get()))
        self.assertAlmostEqual(value(s, "specular_ior"), value(plastic, "specular_ior"), places=6)

    def test_every_texture_file_resolves_next_to_the_scene(self):
        folder = os.path.dirname(t.data("materials.xml"))
        found = 0
        for prim in self.stage.GetPrimAtPath("/Scene/Materials").GetChildren():
            for node in Usd.PrimRange(prim):
                shader = UsdShade.Shader(node)
                inp = shader.GetInput("file") if shader else None
                if inp:
                    found += 1
                    self.assertTrue(os.path.exists(os.path.join(folder, inp.Get().path)),
                                    inp.Get().path)
        self.assertGreaterEqual(found, 5)

    def test_unsupported_bsdfs_and_unused_values_are_recorded(self):
        dropped = " ".join(self.stage.GetRootLayer().customLayerData["mitsuba"]["dropped"])
        self.assertIn("\"hk\" bsdf is not supported", dropped)
        self.assertIn("flatness", dropped)

    def test_usdchecker_passes(self):
        code, out, err = t.run_usdchecker(t.data("materials.xml"))
        self.assertEqual(code, 0, out + err)

    def test_the_output_is_deterministic(self):
        a = t.flattened_usda(t.data("materials.xml"))
        b = t.flattened_usda(t.data("materials.xml"))
        self.assertEqual(a, b)

    def test_flattened_stage_matches_the_golden_file(self):
        # Texture files are absolute paths: assertGolden writes the data folder
        # as <DATA>.
        self.assertGolden(t.data("materials.xml"), t.data("materials.usda"))


class InvalidValuesWithMaterialsTest(t.StageTestCase):
    def test_drop_keeps_the_shape_with_the_default_material(self):
        stage = t.open_stage(t.data("materials.xml"), invalidValues="drop")
        prim = stage.GetPrimAtPath("/Scene/Shapes/ShinyShape")
        self.assertTrue(prim)
        material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
        self.assertEqual(material.GetPath(), "/Scene/Materials/Default")

    def test_refuse_refuses_an_unsupported_bsdf(self):
        with self.assertRaises(Tf.ErrorException) as context:
            t.open_stage(t.data("materials.xml"), invalidValues="refuse")
        self.assertIn("refused", str(context.exception))

    def test_refuse_accepts_a_file_whose_bsdfs_all_map(self):
        stage = t.open_stage(t.data("material_ok.xml"), invalidValues="refuse")
        self.assertTrue(stage.GetPrimAtPath("/Scene/Materials/Wood"))

    def test_approximations_are_recorded_but_do_not_refuse(self):
        # Beckmann and roughdiffuse are rendered approximately; that is not a drop
        stage = t.open_stage(t.data("material_ok.xml"), invalidValues="refuse")
        notes = " ".join(stage.GetRootLayer().customLayerData["mitsuba"]["dropped"])
        self.assertIn("Beckmann", notes)
        self.assertIn("roughdiffuse", notes)


if __name__ == "__main__":
    t.run()
