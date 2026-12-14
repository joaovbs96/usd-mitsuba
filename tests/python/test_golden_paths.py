# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The checked-in .usda files carry no absolute paths: a golden file written
with one only matches on the machine that wrote it."""

import unittest

import usd_scene_import_test as t


class GoldenPathsTest(unittest.TestCase):
    def test_usda_files_are_portable(self):
        self.assertEqual(t.goldens_with_absolute_paths(t.data()), {})


if __name__ == "__main__":
    unittest.main()
