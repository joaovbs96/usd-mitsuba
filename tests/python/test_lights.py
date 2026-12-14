# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Emitters on the authored stage: lights under /Scene/Lights, emissive
materials on area emitters, the radiometric values, and a golden file."""

import math
import os
import struct
import tempfile
import unittest

from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdShade

import usd_scene_import_test as t

# Keep in step with usd_scene_import/io/radiometry.h and mitsuba/emitters.h.
POINT_RADIUS = 0.01
DISTANT_ANGLE = 0.5


def luminance(rgb):
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]


def radiance_of(light):
    """color * intensity * 2^exposure, which is the radiance when normalize is false."""
    api = UsdLux.LightAPI(light)
    scale = api.GetIntensityAttr().Get() * 2 ** api.GetExposureAttr().Get()
    return tuple(c * scale for c in api.GetColorAttr().Get())


def shines(prim):
    """The world direction a UsdLux light shines along (its local -Z)."""
    xf = UsdGeom.Xformable(prim).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
    d = xf.TransformDir(Gf.Vec3d(0, 0, -1))
    return tuple(d.GetNormalized())


def position(prim):
    xf = UsdGeom.Xformable(prim).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
    return tuple(xf.Transform(Gf.Vec3d(0, 0, 0)))


def emission_of(stage, shape_path):
    """The radiance an emissive material binds to the shape: luminance * colour."""
    prim = stage.GetPrimAtPath(shape_path)
    material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
    surface = material.GetSurfaceOutput("mtlx").GetConnectedSources()[0][0].source
    lum = surface.GetInput("emission_luminance").Get()
    color = surface.GetInput("emission_color").Get()
    return tuple(lum * c for c in color), material.GetPath().pathString


class LightsFixtureTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("lights.xml"))

    def prim(self, path):
        prim = self.stage.GetPrimAtPath(path)
        self.assertTrue(prim, path)
        return prim

    def test_layout_and_names_from_ids(self):
        names = [p.GetName() for p in self.prim("/Scene/Lights").GetChildren()]
        self.assertEqual(names, ["Lamp", "Beam", "Sun", "Sky", "Env",
                                 "Atmosphere_sun", "Atmosphere_sky"])
        # no placeholder dome any more
        self.assertFalse(self.stage.GetPrimAtPath("/Scene/Lights/EnvironmentPlaceholder"))

    def test_every_light_authors_normalize_and_its_inputs(self):
        for prim in self.prim("/Scene/Lights").GetChildren():
            api = UsdLux.LightAPI(prim)
            for attr in (api.GetNormalizeAttr(), api.GetIntensityAttr(),
                         api.GetExposureAttr(), api.GetColorAttr()):
                self.assertTrue(attr.HasAuthoredValue(), (prim.GetName(), attr.GetName()))

    def test_point_light_has_the_intensity_of_the_file(self):
        lamp = self.prim("/Scene/Lights/Lamp")
        self.assertTrue(lamp.IsA(UsdLux.SphereLight))
        sphere = UsdLux.SphereLight(lamp)
        self.assertTrue(sphere.GetTreatAsPointAttr().Get())
        self.assertAlmostEqual(sphere.GetRadiusAttr().Get(), POINT_RADIUS, places=7)
        self.assertFalse(UsdLux.LightAPI(lamp).GetNormalizeAttr().Get())
        self.assertVecClose(position(lamp), (0, 3, 3))
        # radiant intensity of a sphere light: radiance * pi * r^2
        intensity = [c * math.pi * POINT_RADIUS ** 2 for c in radiance_of(lamp)]
        self.assertVecClose(intensity, (20, 10, 5), tol=1e-3)
        self.assertFalse(lamp.HasAPI(UsdLux.ShapingAPI))

    def test_spot_light_cone_and_direction(self):
        beam = self.prim("/Scene/Lights/Beam")
        self.assertTrue(beam.IsA(UsdLux.SphereLight))
        self.assertVecClose(position(beam), (0, 5, 0))
        self.assertVecClose(shines(beam), (0, -1, 0))
        shaping = UsdLux.ShapingAPI(beam)
        self.assertAlmostEqual(shaping.GetShapingConeAngleAttr().Get(), 30.0, places=5)
        # the falloff starts at the beam width: 30 * (1 - softness) = 20
        softness = shaping.GetShapingConeSoftnessAttr().Get()
        self.assertAlmostEqual(30 * (1 - softness), 20.0, places=4)
        intensity = [c * math.pi * POINT_RADIUS ** 2 for c in radiance_of(beam)]
        self.assertVecClose(intensity, (100, 100, 100), tol=1e-2)

    def test_directional_light_is_a_normalized_distant_light(self):
        sun = self.prim("/Scene/Lights/Sun")
        self.assertTrue(sun.IsA(UsdLux.DistantLight))
        self.assertTrue(UsdLux.LightAPI(sun).GetNormalizeAttr().Get())
        self.assertAlmostEqual(UsdLux.DistantLight(sun).GetAngleAttr().Get(), DISTANT_ANGLE, places=6)
        d = (0, -1 / math.sqrt(2), -1 / math.sqrt(2))
        self.assertVecClose(shines(sun), d)
        # with normalize on, intensity * color is the irradiance of the file
        self.assertVecClose(radiance_of(sun), (2, 2, 2), tol=1e-5)

    def test_constant_is_a_uniform_dome(self):
        sky = self.prim("/Scene/Lights/Sky")
        self.assertTrue(sky.IsA(UsdLux.DomeLight))
        self.assertFalse(UsdLux.DomeLight(sky).GetTextureFileAttr().HasAuthoredValue())
        self.assertVecClose(radiance_of(sky), (0.1, 0.1, 0.1), tol=1e-6)

    def test_envmap_references_the_original_image(self):
        env = UsdLux.DomeLight(self.prim("/Scene/Lights/Env"))
        self.assertEqual(env.GetTextureFileAttr().Get().path, "textures/sky.hdr")
        self.assertEqual(env.GetTextureFormatAttr().Get(), "latlong")
        # relative to the scene file, so it resolves to the fixture's image
        resolved = env.GetTextureFileAttr().Get().resolvedPath.replace(os.sep, "/")
        self.assertTrue(resolved.endswith("textures/sky.hdr") and os.path.exists(resolved), resolved)
        self.assertAlmostEqual(env.GetIntensityAttr().Get(), 2.0, places=6)
        self.assertVecClose(env.GetColorAttr().Get(), (1, 1, 1))
        # image centre (+Z of the dome) faces the world +X after rotate y 90, as in Mitsuba
        xf = UsdGeom.Xformable(env.GetPrim()).ComputeLocalToWorldTransform(Usd.TimeCode.Default())
        self.assertVecClose(xf.TransformDir(Gf.Vec3d(0, 0, 1)), (1, 0, 0))

    def test_sunsky_is_a_distant_light_and_a_dome(self):
        sun = self.prim("/Scene/Lights/Atmosphere_sun")
        self.assertTrue(sun.IsA(UsdLux.DistantLight))
        self.assertVecClose(shines(sun), (0, -1, 0))
        self.assertTrue(self.prim("/Scene/Lights/Atmosphere_sky").IsA(UsdLux.DomeLight))

    def test_area_emitters_stay_geometry_with_emissive_materials(self):
        radiance, material = emission_of(self.stage, "/Scene/Shapes/Panel")
        self.assertVecClose(radiance, (10, 20, 30), tol=1e-3)
        self.assertEqual(material, "/Scene/Materials/Panel_Emission")
        self.assertTrue(self.prim("/Scene/Shapes/Panel").IsA(UsdGeom.Mesh))
        radiance, _ = emission_of(self.stage, "/Scene/Shapes/Bulb")
        # A uniform emission spectrum is equal-energy white of luminance 40 in
        # Mitsuba's RGB variants.
        self.assertVecClose(radiance, (40 * 1.20479, 40 * 0.948291, 40 * 0.908916), tol=0.02)
        self.assertTrue(self.prim("/Scene/Shapes/Bulb").IsA(UsdGeom.Sphere))
        # a shape without an emitter keeps the neutral material
        plain = UsdShade.MaterialBindingAPI(self.prim("/Scene/Shapes/Plain")).ComputeBoundMaterial()[0]
        self.assertEqual(plain.GetPath().pathString, "/Scene/Materials/Default")

    def test_emissive_luminance_is_in_nits_and_the_colour_has_luminance_one(self):
        prim = self.prim("/Scene/Shapes/Panel")
        material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
        surface = material.GetSurfaceOutput("mtlx").GetConnectedSources()[0][0].source
        self.assertAlmostEqual(surface.GetInput("emission_luminance").Get(),
                               luminance((10, 20, 30)), places=4)
        self.assertAlmostEqual(luminance(surface.GetInput("emission_color").Get()), 1.0, places=5)
        # the shape has no bsdf, so it also reflects as Mitsuba's default grey diffuse
        self.assertEqual(tuple(surface.GetInput("base_color").Get()), (0.5, 0.5, 0.5))
        self.assertEqual(surface.GetInput("specular_weight").Get(), 0)

    def test_approximations_and_drops_are_recorded(self):
        dropped = " ".join(self.stage.GetRootLayer().customLayerData["mitsuba"]["dropped"])
        self.assertIn("approximated", dropped)       # sun and sky
        self.assertIn("\"projector\"", dropped)
        self.assertIn("several dome lights", dropped)

    def test_usdchecker_passes(self):
        code, out, err = t.run_usdchecker(t.data("lights.xml"))
        self.assertEqual(code, 0, out + err)

    def test_flattened_stage_matches_the_golden_file(self):
        # The flattened text has the image's absolute path: assertGolden writes
        # the data folder as <DATA>.
        self.assertGolden(t.data("lights.xml"), t.data("lights.usda"))

    def test_the_output_is_deterministic(self):
        first = t.run_tool("usdcat", "--flatten", t.data("lights.xml"))
        second = t.run_tool("usdcat", "--flatten", t.data("lights.xml"))
        self.assertEqual(first[0], 0, first[2])
        self.assertEqual(first[1], second[1])


class TexturedAreaEmitterTest(unittest.TestCase):
    """An area emitter with a radiance texture emits the texture: the
    emission colour is connected to it, with a luminance of 1."""

    def test_the_emission_colour_reads_the_texture(self):
        with tempfile.TemporaryDirectory() as folder:
            scene = os.path.join(folder, "scene.xml")
            with open(scene, "w") as f:
                f.write('<scene version="3.0.0"><shape type="rectangle" id="Panel">'
                        '<emitter type="area"><texture type="checkerboard" name="radiance">'
                        '<rgb name="color0" value="0.1"/><rgb name="color1" value="2"/>'
                        '</texture></emitter></shape></scene>')
            stage = t.open_stage(scene)
            prim = next(p for p in stage.Traverse() if p.GetName() == "Panel")
            material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
            self.assertTrue(material.GetPath().name.endswith("_Emission"), material.GetPath())
            surface = material.GetSurfaceOutput("mtlx").GetConnectedSources()[0][0].source
            self.assertEqual(surface.GetInput("emission_luminance").Get(), 1)
            self.assertTrue(surface.GetInput("emission_color").HasConnectedSource())
            dropped = " ".join(stage.GetRootLayer().customLayerData.get("mitsuba", {})
                               .get("dropped", []))
            self.assertNotIn("radiance", dropped)


class EnvmapExrColourSpaceTest(unittest.TestCase):
    """Mitsuba converts an EXR with other chromaticities to Rec. 709 on load.
    The image is not rewritten: the dome's texture carries the colour space."""

    @staticmethod
    def exr_header(chromaticities):
        # A well-formed header (one half R, G, B pixel, no compression); the
        # importer reads only the header.
        def attribute(name, kind, value):
            return name + b"\0" + kind + b"\0" + struct.pack("<i", len(value)) + value
        channels = b"".join(c + b"\0" + struct.pack("<4i", 1, 0, 1, 1) for c in (b"B", b"G", b"R")) + b"\0"
        window = struct.pack("<4i", 0, 0, 0, 0)
        return (b"\x76\x2f\x31\x01\x02\x00\x00\x00" +
                attribute(b"channels", b"chlist", channels) +
                attribute(b"chromaticities", b"chromaticities", struct.pack("<8f", *chromaticities)) +
                attribute(b"compression", b"compression", b"\0") +
                attribute(b"dataWindow", b"box2i", window) +
                attribute(b"displayWindow", b"box2i", window) +
                attribute(b"lineOrder", b"lineOrder", b"\0") +
                attribute(b"pixelAspectRatio", b"float", struct.pack("<f", 1)) +
                attribute(b"screenWindowCenter", b"v2f", struct.pack("<2f", 0, 0)) +
                attribute(b"screenWindowWidth", b"float", struct.pack("<f", 1)) + b"\0")

    def dome_texture_space(self, chromaticities):
        with tempfile.TemporaryDirectory() as folder:
            with open(os.path.join(folder, "sky.exr"), "wb") as f:
                f.write(self.exr_header(chromaticities))
            scene = os.path.join(folder, "scene.xml")
            with open(scene, "w") as f:
                f.write('<scene version="3.0.0"><emitter type="envmap">'
                        '<string name="filename" value="sky.exr"/></emitter></scene>')
            stage = t.open_stage(scene)
            dome = next(p for p in stage.Traverse() if p.IsA(UsdLux.DomeLight))
            return dome.GetAttribute("inputs:texture:file").GetColorSpace()

    def test_p3_chromaticities_tag_the_texture(self):
        p3 = (0.68, 0.32, 0.265, 0.69, 0.15, 0.06, 0.3127, 0.3290)
        self.assertEqual(self.dome_texture_space(p3), "lin_p3d65")

    def test_rec709_chromaticities_leave_the_texture_untagged(self):
        rec709 = (0.64, 0.33, 0.30, 0.60, 0.15, 0.06, 0.3127, 0.3290)
        self.assertEqual(self.dome_texture_space(rec709), "")


class NoLightTest(t.StageTestCase):
    def test_a_scene_without_emitters_has_no_lights(self):
        stage = t.open_stage(t.data("instancing.xml"))
        self.assertFalse(stage.GetPrimAtPath("/Scene/Lights"))


if __name__ == "__main__":
    t.run()
