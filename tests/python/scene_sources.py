# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Where the downloaded test scenes are.

Two layouts are read, the first one wins for a scene found in both:

- the folder in USD_SCENE_IMPORT_TEST_SCENES (<root>/<scene>/mitsuba/<scene>/scene*.xml,
  <root>/mitsuba-data/, <root>/mitsuba-tutorials/ and <root>/mitsuba-legacy/<scene>/<scene>/);
- the cache of prism-rt-test-data's tools/fetch.py, in PRISM_TEST_DATA_CACHE: archive
  recipes unpack into <cache>/<recipe>/ (marked by .fetched), git recipes into
  <cache>/git/<repository>-<commit>/. The entry file of each recipe is found by
  its name, so the recipes themselves are not needed.
"""

import glob
import os
import re

ROOT = os.environ.get("USD_SCENE_IMPORT_TEST_SCENES", "")
CACHE = os.environ.get("PRISM_TEST_DATA_CACHE", "")

# <cache> folder -> folder of the old layout
_CACHE_TO_OLD = ((r"^git/(mitsuba-data|mitsuba-tutorials)-[0-9a-f]+/", r"\1/"),
                 (r"^mitsuba-legacy-([^/]+)/", r"mitsuba-legacy/\1/"))
# old layout pattern -> pattern in the cache
_OLD_TO_CACHE = ((r"^(mitsuba-data|mitsuba-tutorials)/", r"git/\1-*/"),
                 (r"^mitsuba-legacy/\*/", r"mitsuba-legacy-*/"))


def _archive_ready(path):
    """A file of an archive recipe counts once the recipe's folder is marked .fetched."""
    parts = os.path.relpath(path, CACHE).replace(os.sep, "/").split("/")
    return parts[0] == "git" or os.path.exists(os.path.join(CACHE, parts[0], ".fetched"))


def _glob(base, pattern):
    if not base or not os.path.isdir(base):
        return []
    return sorted(glob.glob(os.path.join(base, pattern)))


def _glob_both(pattern):
    """{name in the old layout: path} of the files matching an old-layout pattern."""
    found = {}
    for path in _glob(ROOT, pattern):
        found[os.path.relpath(path, ROOT).replace(os.sep, "/")] = path
    cache_pattern = pattern
    for old, new in _OLD_TO_CACHE:
        cache_pattern = re.sub(old, new, cache_pattern)
    if cache_pattern != pattern:
        for path in _glob(CACHE, cache_pattern):
            if not _archive_ready(path):
                continue
            name = os.path.relpath(path, CACHE).replace(os.sep, "/")
            for new, old in _CACHE_TO_OLD:
                name = re.sub(new, old, name)
            found.setdefault(name, path)
    return found


NAMES = {}


def extended_scene_files(patterns):
    """Scene files of the mitsuba-data, mitsuba-tutorials and mitsuba-legacy folders
    that match the patterns (given for the old layout); name_of gives their name."""
    found = []
    for pattern in patterns:
        for name, path in sorted(_glob_both(pattern).items()):
            NAMES[path] = name
            found.append((name, path))
    return found


def resource_scene_files():
    """The scene*.xml files of the rendering-resources scenes."""
    found = {}
    for path in _glob(ROOT, os.path.join("*", "mitsuba", "*", "scene*.xml")):
        found[os.path.relpath(path, ROOT).replace(os.sep, "/")] = path
    # <cache>/resources-<scene>/<scene>/scene_v3.xml
    for path in _glob(CACHE, os.path.join("resources-*", "*", "scene*.xml")):
        if _archive_ready(path):
            name = os.path.relpath(path, CACHE).replace(os.sep, "/")
            found.setdefault(name, path)
    for name, path in found.items():
        NAMES[path] = name
    return sorted(found.values())


def resource_scene_path(scene, name):
    """A file of a rendering-resources scene; the old layout's path when it is in neither."""
    old = os.path.join(ROOT, scene, "mitsuba", scene, name)
    new = os.path.join(CACHE, "resources-" + scene, scene, name)
    if CACHE and not os.path.exists(old) and os.path.exists(new) and _archive_ready(new):
        return new
    return old


def name_of(path):
    return NAMES.get(path) or os.path.basename(path)
