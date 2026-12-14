# Tests

```
ctest --test-dir build -C Release --output-on-failure
```

The tests set their own paths.

- `tests/unit/` (`mitsuba_parser`, `mitsuba_shapes`, ...): the parser and
  conversion, without OpenUSD.
- `tests/python/` (`mitsuba_test_*`): stages in Python. `mitsuba_test_real_scenes`
  and `mitsuba_test_extended_scenes` use the [test scenes](#test-scenes) and
  are skipped without them.
- `tests/regression/` (label `regression`): one small scene per feature against
  its golden file.
- `tests/docs/` (`mitsuba_docs_test_examples`): every script in `examples/` is
  shown in a document after `<!-- example: examples/<file> -->`, equals it, and
  runs.

Files in `tests/data` and `tests/regression/scenes` were made for these tests.

## Golden files

When a change alters the output on purpose, rewrite and review them (this also
updates the golden files of `tests/python`):

```
USD_SCENE_IMPORT_UPDATE_GOLDEN=1 ctest --test-dir build -C Release -L regression
git diff tests/regression/golden
```

A new regression scene is `tests/regression/scenes/<area>_<feature>.xml` plus a
`SceneTestCase` with `scene_name = "<area>_<feature>"` in the matching
`test_*.py`.

## Test scenes

Real scenes are not in this repository; each has its own licence.
[prism-rt-test-data](https://github.com/joaovbs96/prism-rt-test-data) has their
sources and the download tool. Set `PRISM_TEST_DATA_CACHE` to its cache folder,
or `USD_SCENE_IMPORT_TEST_SCENES` to a folder with
`<scene>/mitsuba/<scene>/scene*.xml`, `mitsuba-data/`,
`mitsuba-tutorials/scenes/` and `mitsuba-legacy/<scene>/`.

## Comparison with Mitsuba

`tools/scene_set/` (needs Mitsuba 3 and numpy; `--set` is the scene set folder
and `--scenes` the download cache of prism-rt-test-data):

- `render_mitsuba.py`: renders the scenes with Mitsuba 3.
- `compare.py`: compares those renders with renders of the converted scenes.
- `glass_variants.py`: writes variants of the glass-of-water scene.

Mitsuba 3.9 from pip can crash on exit (0xC0000005 on Windows) when an LLVM
folder is on `PATH`; the image is complete. Remove the folder from `PATH` or
set `DRJIT_LIBLLVM_PATH` to a file that does not exist.
