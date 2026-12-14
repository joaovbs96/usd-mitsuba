# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""A host's number locale does not change what a scene means: Qt applications
(usdview, usdrecord) call setlocale(LC_ALL, "") at start, and with a
comma-decimal LC_NUMERIC the C library reads "0.5" as 0 and writes 0.5 as
"0,5". Each fixture is opened in a child process that adopts such a locale the
same way, and its flattened stage must equal the one opened in the C locale.
Skipped where no comma-decimal locale is installed."""

import locale
import os
import subprocess
import sys
import unittest

import usd_scene_import_test as t

COMMA_LOCALES = ("de_DE.UTF-8", "de_DE.utf8", "de_DE", "German_Germany.1252")
# Materials, emitters, shapes and transforms.
FIXTURES = ("materials.xml", "lights.xml", "shapes.xml", "instancing.xml")

CHILD = (
    "import locale, sys\n"
    "locale.setlocale(locale.LC_ALL, sys.argv[1])\n"
    "from pxr import Usd\n"
    "stage = Usd.Stage.Open(sys.argv[2])\n"
    "sys.stdout.write(stage.ExportToString(addSourceFileComment=False) if stage else 'FAILED')\n"
)


def comma_locale():
    saved = locale.setlocale(locale.LC_NUMERIC)
    try:
        for name in COMMA_LOCALES:
            try:
                locale.setlocale(locale.LC_NUMERIC, name)
            except locale.Error:
                continue
            if locale.localeconv()["decimal_point"] == ",":
                return name
        return ""
    finally:
        locale.setlocale(locale.LC_NUMERIC, saved)


COMMA = comma_locale()


def flattened_in(locale_name, path):
    p = subprocess.run([sys.executable, "-c", CHILD, locale_name, path], capture_output=True,
                       text=True, encoding="utf-8", env=dict(os.environ))
    return p.stdout, p.stderr


@unittest.skipUnless(COMMA, "no comma-decimal locale is installed")
class LocaleTest(unittest.TestCase):
    def test_a_comma_decimal_locale_reads_every_fixture_the_same(self):
        for name in FIXTURES:
            with self.subTest(fixture=name):
                path = t.data(name)
                expected, expected_err = flattened_in("C", path)
                got, got_err = flattened_in(COMMA, path)
                self.assertNotEqual(expected, "FAILED", expected_err)
                self.assertEqual(expected, got, got_err)
                # The same problems are reported, worded the same.
                self.assertEqual(expected_err, got_err)


if __name__ == "__main__":
    t.run()
