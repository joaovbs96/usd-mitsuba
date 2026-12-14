# Building

## Requirements

- OpenUSD 26.08 built with MaterialX 1.39.0 or later (`usdMtlx`); CMake warns
  about other versions.
- CMake 3.21 (the Python tests need 3.22), a C++17 compiler, Ninja on Linux
  and macOS, and OpenUSD's Python with its development files for the tests.
- The `external/core` submodule (usd-scene-import-core). A ZIP download lacks
  it: clone the repository.
- zlib, recommended: without it `.serialized` and `.gz` meshes are dropped, and
  most old Mitsuba scenes use `.serialized`.

Build OpenUSD from its sources (on Windows, in an x64 Visual Studio prompt):

```
python build_scripts/build_usd.py --materialx <usd>
```

## Build and test

```
git submodule update --init
# Windows
cmake --preset default -Dpxr_DIR=<usd> -DCMAKE_PREFIX_PATH=<usd>
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
# Linux, macOS
cmake --preset ninja -Dpxr_DIR=<usd> -DCMAKE_PREFIX_PATH=<usd>
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Dependencies are found through `-D` options on the configure line or through
`CMAKE_PREFIX_PATH` (a list of install prefixes):

- `pxr_DIR` (the folder with `pxrConfig.cmake`; or `OPENUSD_ROOT` in the
  environment).
- `TBB_DIR`: only for an OpenUSD built with oneTBB; otherwise CMake can find a
  different TBB.
- `OpenSubdiv_DIR`, `MaterialX_DIR`, `Python3_ROOT_DIR`, `ZLIB_ROOT`: when not
  found next to OpenUSD.

Project options, also passed as `-D` options:

- `BUILD_TESTING` (on), `USD_SCENE_IMPORT_PYTHON`,
  `USD_SCENE_IMPORT_PXR_PYTHON_DIR`, `USD_SCENE_IMPORT_RUNTIME_DIRS`,
  `USD_SCENE_IMPORT_TEST_SCENES` ([test scenes](testing.md#test-scenes)).

To keep machine paths out of the command line, put them in a
`CMakeUserPresets.json` next to `CMakePresets.json` (git ignores it) with a
preset that inherits `default` or `ninja`:

```json
{
  "version": 3,
  "configurePresets": [
    {
      "name": "local",
      "inherits": "ninja",
      "cacheVariables": { "pxr_DIR": "<usd>", "CMAKE_PREFIX_PATH": "<usd>" }
    }
  ]
}
```

Configure with `cmake --preset local`, then build and test as above.

## Install

```
cmake --install build --config Release --prefix <prefix>
```

`PXR_PLUGINPATH_NAME` must name `<prefix>/plugin/usd/usdMitsuba/resources`. To
use the build tree instead:

```
export PXR_PLUGINPATH_NAME=<repo>/build/plugin/Release/usdMitsuba/resources
```

## Run-time environment

The plugin works only with the OpenUSD that built it.

- `PATH`: `<usd>/bin`; on Windows also `<usd>\lib` and the TBB and zlib
  folders.
- `LD_LIBRARY_PATH` (Linux) or `DYLD_LIBRARY_PATH` (macOS): `<usd>/lib` and the
  other library folders. macOS strips `DYLD_LIBRARY_PATH` from protected
  shells; set it on the command line.
- `PYTHONPATH`: `<usd>/lib/python`. `usdview` also needs PySide6 and PyOpenGL.
