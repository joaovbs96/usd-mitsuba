# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression scenes: every supported bsdf, the principled models and the
approximated Phong and Ward bsdfs."""

import math

from pxr import UsdShade

import usd_scene_import_test as t
import regression_support as r
from regression_support import value


class BasicBsdfsTest(r.SceneTestCase):
    scene_name = "bsdf_basic"

    def test_diffuse(self):
        s = self.surface("MatteShape")
        self.assertVecClose(value(s, "base_color"), (0.2, 0.4, 0.6))
        self.assertEqual(value(s, "specular_weight"), 0)
        self.assertEqual(s.GetInput("base_color").GetAttr().GetColorSpace(), "lin_rec709")
        self.assertIn("roughdiffuse", self.dropped())

    def test_dielectrics(self):
        glass = self.surface("GlassShape")
        self.assertEqual(value(glass, "transmission_weight"), 1)
        self.assertAlmostEqual(value(glass, "specular_ior"), 1.333 / 1.000277, places=5)
        # GGX keeps its alpha: roughness = sqrt(alpha)
        self.assertAlmostEqual(value(self.surface("FrostedShape"), "specular_roughness"),
                               math.sqrt(0.2), places=6)
        self.assertTrue(value(self.surface("PaneShape"), "geometry_thin_walled"))

    def test_conductors(self):
        self.assertEqual(value(self.surface("GoldShape"), "base_metalness"), 1)
        brushed = self.surface("BrushedShape")
        self.assertGreater(value(brushed, "specular_roughness_anisotropy"), 0.5)
        self.assertVecClose(value(self.surface("MirrorShape"), "base_color"), (1, 1, 1))

    def test_plastics(self):
        toy = self.surface("ToyShape")
        self.assertEqual(value(toy, "specular_roughness"), 0)
        self.assertAlmostEqual(value(toy, "specular_ior"), 1.49 / 1.000277, places=5)
        satin = self.surface("SatinShape")
        self.assertAlmostEqual(value(satin, "specular_roughness"),
                               math.sqrt(r.beckmann_to_ggx(0.15)), places=6)

    def test_null_is_invisible(self):
        self.assertEqual(value(self.surface("GhostShape"), "geometry_opacity"), 0)


# R 0.5 under a GGX alpha 0.2 interface at eta 1.49: 0.5 / (1 - Fdr_int) T^2 /
# eta^2 / (1 - E) with T 0.9154, Fdr_int 0.4873 and OpenPBR's specular albedo E
# 0.0582 at that roughness. The smooth interface's terms gave 0.484.
GGX_BASE_COLOR = 0.3908


class PlasticAlbedoTest(r.SceneTestCase):
    """Mitsuba's plastic: R / (1 - k Fdr_int) T^2 / eta^2 diffuse albedo, where a
    rough interface has its own single-scattering T and Fdr_int."""
    scene_name = "bsdf_plastic"

    def internal_reflectance(self, linear, nonlinear):
        # R 0.5: linear / nonlinear base_color = (1 - 0.5 Fdr) / (1 - Fdr)
        q = (value(self.surface(linear), "base_color")[0]
             / value(self.surface(nonlinear), "base_color")[0])
        return (q - 1) / (q - 0.5)

    def test_rough_interface_terms(self):
        # GGX alpha 0.2 at eta 1.49 (independent quadrature: 0.4872); the smooth
        # interface's Fdr_int is 0.5907.
        self.assertAlmostEqual(self.internal_reflectance("GgxShape", "GgxNonlinearShape"), 0.4873,
                               delta=0.003)
        ggx = value(self.surface("GgxShape"), "base_color")
        self.assertVecClose(ggx, (ggx[0],) * 3)
        self.assertAlmostEqual(ggx[0], GGX_BASE_COLOR, delta=0.002)
        # Beckmann's light tail loses less to shadowing than GGX's.
        self.assertGreater(value(self.surface("BeckmannShape"), "base_color")[0], ggx[0] * 1.1)

    def test_smooth_plastic_is_close_to_the_identity(self):
        smooth = self.surface("SmoothShape")
        self.assertAlmostEqual(value(smooth, "base_color")[0], 0.5, delta=0.005)
        self.assertEqual(value(smooth, "specular_roughness"), 0)


class NestedIorTest(r.SceneTestCase):
    """specular_ior is a material's own index: renderers that track nested
    dielectrics divide it by the enclosing material's index, as Mitsuba's
    int_ior / ext_ior does at each surface."""
    scene_name = "bsdf_nested_ior"

    def test_ambient_surfaces_keep_the_ratio(self):
        self.assertAlmostEqual(value(self.surface("IceShape"), "specular_ior"), 1.31, places=6)
        self.assertAlmostEqual(value(self.surface("WaterShape"), "specular_ior"), 1.33, places=6)

    def test_a_relative_index_below_1_is_an_air_bubble(self):
        # 0.763 = air / ice: the bubble holds air, and ice (1.31) surrounds it.
        self.assertAlmostEqual(value(self.surface("BubbleShape"), "specular_ior"), 1, places=6)
        self.assertIn("bubble of air in a material of index 1.31", self.dropped())

    def test_ext_ior_names_the_enclosing_medium(self):
        glass = self.surface("GlassShape")
        self.assertAlmostEqual(value(glass, "specular_ior"), 1.5, places=6)
        self.assertIn("int_ior 1.5, as renderers that track nested dielectrics", self.dropped())
        # A thin sheet has no interior: it keeps the ratio.
        self.assertAlmostEqual(value(self.surface("PaneShape"), "specular_ior"), 1.5 / 1.333,
                               places=5)

    def test_missing_surroundings_are_reported(self):
        self.assertAlmostEqual(value(self.surface("OrphanShape"), "specular_ior"), 1, places=6)
        self.assertAlmostEqual(value(self.surface("InOilShape"), "specular_ior"), 1.33, places=6)
        notes = self.dropped()
        self.assertIn("no dielectric in the scene has the index 2 ", notes)
        self.assertIn("no dielectric in the scene has the index 1.7 ", notes)
        # Ice and water are in the scene.
        self.assertNotIn("has the index 1.31 ", notes)
        self.assertNotIn("has the index 1.33 ", notes)


class PrincipledTest(r.SceneTestCase):
    scene_name = "bsdf_principled"

    def test_principled(self):
        s = self.surface("DisneyShape")
        self.assertAlmostEqual(value(s, "base_metalness"), 0.3, places=6)
        self.assertGreater(value(s, "specular_roughness_anisotropy"), 0)
        self.assertAlmostEqual(value(s, "coat_weight"), 0.25 * 0.6, places=6)
        self.assertAlmostEqual(value(s, "transmission_weight"), 0.2, places=6)
        # Each refraction is tinted by sqrt(base_color) in Mitsuba. The clearcoat
        # raises base_color and each refraction by the same factor f; the
        # specular layer raises base_color alone, by f_s (about 1.05 here), so
        # transmission_color^2 / base_color = f / f_s in every channel.
        t, b = value(s, "transmission_color"), value(s, "base_color")
        ratios = [t[i] ** 2 / b[i] for i in range(3)]
        for x in ratios:
            self.assertAlmostEqual(x, ratios[0], places=5)
        self.assertGreater(ratios[0], 0.92)
        self.assertLess(ratios[0], 1.0)
        self.assertAlmostEqual(value(s, "fuzz_weight"), 0.4, places=6)

    def test_principledthin_is_thin_walled_with_a_translucent_sheet(self):
        s = self.surface("LeafShape")
        self.assertTrue(value(s, "geometry_thin_walled"))
        self.assertAlmostEqual(value(s, "specular_ior"), 1.4, places=6)
        self.assertAlmostEqual(value(s, "specular_roughness"), 0.6, places=6)
        self.assertAlmostEqual(value(s, "transmission_weight"), 0.1, places=6)
        self.assertVecClose(value(s, "transmission_color"), (0.2, 0.6, 0.1))
        # diff_trans 1.5: the sheet sends 3/4 through, anisotropy 1.5 - 1.
        self.assertEqual(value(s, "subsurface_weight"), 1)
        self.assertVecClose(value(s, "subsurface_color"), (0.2, 0.6, 0.1))
        self.assertAlmostEqual(value(s, "subsurface_scatter_anisotropy"), 0.5, places=6)
        self.assertIn("diff_trans of principledthin", self.dropped())

    def test_principledthin_has_no_metallic(self):
        s = self.surface("CurtainShape")
        self.assertIsNone(value(s, "base_metalness"))
        self.assertIn('a "principledthin" bsdf has 1 property', self.dropped())


class GlossyTest(r.SceneTestCase):
    scene_name = "bsdf_glossy"

    def test_phong_exponent_becomes_a_ggx_roughness(self):
        s = self.surface("PhongShape")
        # Walter et al. 2007: alpha_beckmann = sqrt(2 / (n + 2)) = sqrt(0.02); the GGX
        # alpha of a Phong lobe is that over 1.8.
        alpha = math.sqrt(2 / 100.0) / 1.8
        self.assertAlmostEqual(value(s, "specular_roughness"), math.sqrt(alpha), places=6)

    def test_phong_specular_reflectance_is_the_normal_incidence_fresnel(self):
        s = self.surface("PhongShape")
        root = math.sqrt(0.2)
        self.assertAlmostEqual(value(s, "specular_ior"), (1 + root) / (1 - root), places=5)
        self.assertIsNone(value(s, "specular_color"))  # grey: no tint
        base = value(s, "base_color")
        # The diffuse base is renormalised for the specular layer's energy.
        for got, want in zip(base, (0.4, 0.2, 0.1)):
            self.assertGreater(got, want)
            self.assertLess(got, want * 1.5)

    def test_ward_alphas_give_an_anisotropic_tinted_highlight(self):
        s = self.surface("WardShape")
        self.assertGreater(value(s, "specular_roughness_anisotropy"), 0)
        tint = value(s, "specular_color")
        self.assertAlmostEqual(tint[2], 1, places=6)
        self.assertAlmostEqual(tint[0], 0.5, places=6)

    def test_the_approximation_is_noted_once_per_type(self):
        dropped = self.dropped()
        self.assertEqual(dropped.count('the "phong" bsdf is approximated'), 1)
        self.assertEqual(dropped.count('the "ward" bsdf is approximated'), 1)


class WrappersTest(r.SceneTestCase):
    scene_name = "bsdf_wrappers"

    def test_wrappers(self):
        self.assertTrue(self.shape("TwoSidedShape").GetAttribute("doubleSided").Get())
        self.assertAlmostEqual(value(self.surface("CutoutShape"), "geometry_opacity"), 0.25)
        blend = self.surface("BlendShape")
        self.assertEqual(r.shader_id(blend), "ND_mix_surfaceshader")
        self.assertAlmostEqual(value(blend, "mix"), 0.3, places=6)
        bump = r.source(self.surface("BumpyShape"), "geometry_normal")
        self.assertEqual(r.shader_id(bump), "ND_bump_vector3")
        normal = r.source(self.surface("MappedShape"), "geometry_normal")
        # Green along Mitsuba's n x dp/du: the bitangent of the flipped st is negated.
        self.assertEqual(r.shader_id(normal), "ND_normalmap_vector2")
        self.assertEqual(tuple(value(normal, "scale")), (1, -1))

    def test_coating_absorbs_on_both_passes(self):
        s = self.surface("LacquerShape")
        for got, sigma in zip(value(s, "coat_color"), (0.1, 0.2, 0.3)):
            self.assertAlmostEqual(got, math.exp(-2 * sigma * 0.5), places=5)
        self.assertAlmostEqual(value(s, "coat_roughness"),
                               math.sqrt(r.beckmann_to_ggx(0.05)), places=6)


class NormalMapShapesTest(r.SceneTestCase):
    """One normal map and one bump map shared by every shape type."""
    scene_name = "bsdf_normal_map_shapes"

    def normal_input(self, name):
        if name.endswith("Placed"):  # in the shapegroup, not below /Scene/Shapes
            shape = self.stage.GetPrimAtPath("/Scene/Prototypes/Group/" + name)
            material = UsdShade.MaterialBindingAPI(shape).ComputeBoundMaterial()[0]
            return r.source(material.ComputeSurfaceSource("mtlx")[0], "geometry_normal")
        return r.source(self.surface(name), "geometry_normal")

    def green(self, name):
        """The sign of the normal map's second axis on the shape `name`."""
        node = self.normal_input(name)
        if r.shader_id(node) == "ND_normalmap_float":
            return 1
        self.assertEqual(r.shader_id(node), "ND_normalmap_vector2")
        self.assertEqual(value(node, "scale")[0], 1)
        return value(node, "scale")[1]

    def slopes(self, name):
        """The scale of the shape's bump map along s and along t."""
        node = self.normal_input(name)
        if r.shader_id(node) == "ND_bump_vector3":
            return (value(node, "scale"),) * 2
        self.assertEqual(r.shader_id(node), "ND_normalmap_vector2")
        slope = r.source(node, "in")
        self.assertEqual(r.shader_id(slope), "ND_heighttonormal_vector3")
        self.assertIsNotNone(r.source(slope, "in"))
        return tuple(value(node, "scale"))

    def test_the_green_axis_follows_the_shape(self):
        # Mitsuba's green axis is n x dp/du. It is +t (no flip) where dp/ds, dp/dt
        # and the normal are right-handed.
        expected = {
            "Rectangle": -1, "Disk": -1, "Cylinder": -1, "Cube": 1, "Sphere": 1,
            "Obj": 1, "ObjUnflipped": -1, "Ply": -1, "PlyFlipped": 1,
            # A mirror reverses the tangents but not the normal; a sphere's and a
            # computed normal change side with it.
            "RectangleMirrored": 1, "ObjMirrored": -1, "ObjFlatMirrored": 1, "SphereMirrored": 1,
            # flip_normals turns the normal alone.
            "RectangleFlipped": 1,
            "ObjHalfMirrored": 1,  # the larger half decides
            "Placed": 1,  # a rectangle whose instances are mirrored
        }
        for name, sign in expected.items():
            with self.subTest(shape=name):
                self.assertEqual(self.green("Normal" + name), sign)

    def test_the_bump_scale_follows_the_shape(self):
        # 16 * scale (0.5) / |dp/ds| and / |dp/dt|.
        two_pi = 2 * math.pi
        sphere = math.exp(math.log(2) - 1)  # mean of sin(theta) over the sphere
        expected = {
            "Rectangle": (2, 2), "Cube": (2, 2), "Obj": (2, 2), "ObjUnflipped": (2, 2),
            "Ply": (2, 2), "PlyFlipped": (2, 2), "RectangleLarge": (20, 20),
            "RectangleWide": (20, 2), "RectangleMirrored": (2, 2),
            "Disk": (1, two_pi * math.exp(-0.5)), "Cylinder": (two_pi * 0.5, 3),
            "Sphere": (two_pi * sphere, math.pi),
            "Placed": (4, 4),  # a rectangle in instances of scale 1 and 4
        }
        for name, lengths in expected.items():
            with self.subTest(shape=name):
                for got, length in zip(self.slopes("Bump" + name), lengths):
                    # 2 %: the tessellation, and two lengths within 5 % count as one.
                    self.assertAlmostEqual(got * length / 8, 1, delta=0.026)

    def test_shapes_that_need_the_same_share_a_material(self):
        def bound(name):
            return UsdShade.MaterialBindingAPI(self.shape(name)).ComputeBoundMaterial()[0].GetPath()
        self.assertEqual(bound("NormalRectangle"), "/Scene/Materials/Mapped")
        self.assertEqual(bound("NormalDisk"), bound("NormalRectangle"))
        self.assertEqual(bound("NormalCube"), "/Scene/Materials/Mapped_uv_1")
        self.assertEqual(bound("NormalSphere"), bound("NormalCube"))
        self.assertEqual(bound("BumpRectangle"), "/Scene/Materials/Bumpy")
        self.assertEqual(bound("BumpCube"), bound("BumpRectangle"))
        self.assertEqual(bound("BumpRectangleMirrored"), bound("BumpRectangle"))
        self.assertEqual(bound("PlainCube"), "/Scene/Materials/Base")
        names = [p.GetName() for p in self.stage.GetPrimAtPath("/Scene/Materials").GetChildren()]
        self.assertEqual([n for n in names if n.startswith("Mapped")], ["Mapped", "Mapped_uv_1"])
        self.assertEqual([n for n in names if n.startswith("Base")], ["Base"])

    def test_every_layer_of_a_blend_and_an_emitter_follow_the_shape(self):
        blend = self.surface("BlendWide")
        bumps = [value(r.source(r.source(blend, side), "geometry_normal"), "scale")
                 for side in ("bg", "fg")]
        for scale, strength in zip(bumps, (0.5, 1.0)):
            self.assertAlmostEqual(scale[0], 16 * strength / 20, places=5)
            self.assertAlmostEqual(scale[1], 16 * strength / 2, places=5)
        self.assertEqual(self.green("NormalGlowingCube"), 1)
        for got, want in zip(self.slopes("BumpGlowingWide"), (0.4, 4)):
            self.assertAlmostEqual(got, want, places=5)

    def test_what_one_material_cannot_fit_is_noted(self):
        with open(r.scene(self.scene_name), encoding="utf-8") as f:
            lines = f.read().split("\n")
        for text, element in (("mirrored texture coordinates", 'id="NormalObjHalfMirrored"'),
                              ("instances of different scales", 'id="Group"')):
            noted = [d for d in self.stage.GetRootLayer().customLayerData["mitsuba"]["dropped"]
                     if text in d]
            self.assertEqual(len(noted), 1)
            line = int(noted[0].split()[1].rstrip(":"))
            self.assertIn(element, lines[line - 1])


if __name__ == "__main__":
    t.run()
