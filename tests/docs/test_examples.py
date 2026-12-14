# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The code in the documentation is the code in examples/, and it runs.

A fenced code block right after a line `<!-- example: <path> -->` in README.md,
CONTRIBUTING.md or docs/*.md must equal the file at <path> (relative to the
repository root). Each example script runs in a copy of examples/ with the
plugin loaded. A block after `<!-- commands: examples -->` holds command lines:
`usdcat` lines run in that copy; `usdview` lines are only checked (the file
they name exists), since usdview opens a window.
"""

import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

from pxr import Gf, Sdf, Tf, Usd, UsdGeom

import usd_scene_import_test as t

ROOT = t.data()
EXAMPLES = os.path.join(ROOT, "examples")

_BLOCK = re.compile(r"<!-- (example|commands): ([^ ]+) -->\r?\n```[a-z]*\r?\n(.*?)```",
                    re.DOTALL)


def markdown_files():
    files = [os.path.join(ROOT, "README.md"), os.path.join(ROOT, "CONTRIBUTING.md")]
    docs = os.path.join(ROOT, "docs")
    files += sorted(os.path.join(docs, f) for f in os.listdir(docs) if f.endswith(".md"))
    return files


def blocks(kind):
    """(markdown file, target, block text) for every marked block of `kind`."""
    found = []
    for md in markdown_files():
        with open(md, encoding="utf-8") as f:
            text = f.read().replace("\r\n", "\n")
        for k, target, body in _BLOCK.findall(text):
            if k == kind:
                found.append((os.path.relpath(md, ROOT), target, body))
    return found


def read_text(path):
    with open(path, encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


class ExampleTest(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.work = os.path.join(self.folder, "examples")
        shutil.copytree(EXAMPLES, self.work)

    def tearDown(self):
        shutil.rmtree(self.folder, ignore_errors=True)

    def run_example(self, name):
        p = subprocess.run([sys.executable, "-B", name], cwd=self.work,
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p.stdout

    def test_doc_blocks_equal_their_example_files(self):
        found = blocks("example")
        self.assertTrue(found, "no example blocks found")
        for md, target, body in found:
            path = os.path.join(ROOT, target)
            self.assertTrue(os.path.isfile(path), "%s names a missing file %s" % (md, target))
            self.assertEqual(body, read_text(path), "%s: block differs from %s" % (md, target))

    def test_every_example_script_is_shown_in_the_docs(self):
        shown = {os.path.normpath(target) for _, target, _ in blocks("example")}
        for name in os.listdir(EXAMPLES):
            if name.endswith(".py"):
                self.assertIn(os.path.normpath("examples/" + name), shown,
                              "examples/%s is not shown in any document" % name)

    def test_open_stage(self):
        out = self.run_example("open_stage.py").splitlines()
        self.assertEqual(out[0], "/Scene")
        for line in ("/Scene/Shapes/Ball Sphere", "/Scene/Cameras/Camera Camera",
                     "/Scene/Lights/constant_0 DomeLight",
                     "/Scene/Render/Settings RenderSettings"):
            self.assertIn(line, out)

    def test_format_args(self):
        self.assertEqual(self.run_example("format_args.py").strip(), "True")
        # The arguments in the path take effect: the Z-up, centimetre source
        # gets one transform on /Scene to the stage's Y up and metres.
        previous = os.getcwd()
        os.chdir(self.work)
        self.addCleanup(os.chdir, previous)
        stage = Usd.Stage.Open(
            "scene.xml:SDF_FORMAT_ARGS:mitsubaSourceUpAxis=Z&mitsubaSourceMetersPerUnit=0.01")
        m = UsdGeom.Xformable(stage.GetPrimAtPath("/Scene")).GetLocalTransformation()
        self.assertAlmostEqual(m.TransformDir(Gf.Vec3d(0, 0, 1))[1], 0.01)
        # invalidValues=refuse refuses a file with an element that cannot be
        # imported.
        with open("bad.xml", "w") as f:
            f.write('<scene version="3.0.0"><shape type="heightfield"/></scene>')
        with self.assertRaises(Tf.ErrorException):
            Sdf.Layer.FindOrOpen("bad.xml", {"invalidValues": "refuse"})

    def test_report(self):
        out = self.run_example("report.py").splitlines()
        self.assertEqual(out[0], "version: 3.0.0")
        self.assertTrue(any(l.startswith("dropped: line 13: 1 <sampler>") for l in out), out)
        self.assertTrue(any("prism:paths:maxDepth" in l for l in out if l.startswith("note:")), out)

    def test_reference(self):
        self.run_example("reference.py")
        stage = Usd.Stage.Open(os.path.join(self.work, "shot.usda"))
        self.assertTrue(stage.GetPrimAtPath("/World/Set/Shapes/Ball"))

    def test_command_blocks(self):
        found = blocks("commands")
        self.assertTrue(found, "no command blocks found")
        for md, target, body in found:
            self.assertEqual(target, "examples", md)
            for line in body.splitlines():
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                args = shlex.split(line)
                if args[0] == "usdview":
                    # Not run: it opens a window. The scene it names exists.
                    self.assertTrue(os.path.isfile(os.path.join(self.work, args[-1])), line)
                    continue
                self.assertEqual(args[0], "usdcat", "%s: unexpected command %s" % (md, line))
                exe = os.path.join(t.USD_BIN, "usdcat" + (".exe" if os.name == "nt" else ""))
                p = subprocess.run([exe] + args[1:], cwd=self.work, capture_output=True,
                                   text=True)
                self.assertEqual(p.returncode, 0, "%s: %s\n%s" % (md, line, p.stderr))
                if "-o" in args:
                    out = os.path.join(self.work, args[args.index("-o") + 1])
                    stage = Usd.Stage.Open(out)
                    self.assertTrue(stage.GetPrimAtPath("/Scene"), line)
                else:
                    self.assertIn('def Xform "Scene"', p.stdout, line)


if __name__ == "__main__":
    t.run()
