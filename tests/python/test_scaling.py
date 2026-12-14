# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Large scenes convert in near-linear time."""

import os
import tempfile
import time
import unittest

import usd_scene_import_test as t

SHAPES = 30000
DEFAULTS = 60000


class ScalingTest(t.StageTestCase):
    def convert(self, body):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "large.xml")
            with open(path, "w") as scene:
                scene.write('<scene version="3.0.0">\n' + body + "</scene>\n")
            start = time.monotonic()
            stage = t.open_stage(path)
            # Generous: the quadratic versions took a minute or more.
            self.assertLess(time.monotonic() - start, 40)
            return stage

    def test_many_shapes_with_materials(self):
        stage = self.convert("".join(
            '<shape type="rectangle"><bsdf type="diffuse"><rgb name="reflectance" '
            'value="%f,0.2,0.3"/></bsdf></shape>\n' % (i / SHAPES) if i % 10 == 0
            else '<shape type="rectangle"/>\n' for i in range(SHAPES)))
        self.assertEqual(len(stage.GetPrimAtPath("/Scene/Shapes").GetChildren()), SHAPES)

    def test_many_parameters(self):
        body = "".join('<default name="d%d" value="%d"/>\n' % (i, i) for i in range(DEFAULTS))
        body += "".join('<shape type="sphere"><float name="radius" value="$d%d"/></shape>\n' % i
                        for i in range(1, DEFAULTS, 6))
        stage = self.convert(body)
        shapes = stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
        self.assertEqual(len(shapes), DEFAULTS // 6)
        self.assertEqual(shapes[-1].GetAttribute("radius").Get(), DEFAULTS - 5)


if __name__ == "__main__":
    unittest.main()
