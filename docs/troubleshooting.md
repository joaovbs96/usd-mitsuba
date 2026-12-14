# Troubleshooting

## The `.xml` file does not open

`PXR_PLUGINPATH_NAME` must name the folder with `plugInfo.json`
([Install](building.md#install)). List the folders OpenUSD reads:

```
TF_DEBUG=PLUG_INFO_SEARCH usdcat --flatten scene.xml             # bash, zsh
$env:TF_DEBUG = "PLUG_INFO_SEARCH"; usdcat --flatten scene.xml   # PowerShell
```

A file without a `<scene>` root is an error. If another plugin also registers
`.xml`, remove one from `PXR_PLUGINPATH_NAME`. If the folder is listed but the
library did not load:

- "Entry point not found", 0xc0000139 or an undefined symbol: another OpenUSD
  was loaded. Check with
  `python -c "from pxr import Usd; print(Usd.GetVersion(), Usd.__file__)"` and
  put the OpenUSD that built the plugin first on `PATH` and `PYTHONPATH`; the
  `usd-core` wheel does not work.
- A missing DLL, `.so` or `.dylib`: add OpenUSD, TBB and zlib to the
  [loader path](building.md#run-time-environment). Find it with
  `dumpbin /dependents`, `ldd` or `otool -L`.
- A crash on `import pxr`: use OpenUSD's Python (and virtual environment), and
  check for a second TBB (`TBB_DIR`).

## CMake fails

- `external/core is empty`: run `git submodule update --init`.
- `built without MaterialX support`: build OpenUSD with MaterialX.
- OpenSubdiv is not found: pass the OpenUSD folder as `CMAKE_PREFIX_PATH` too.
- A TBB version warning, or TBB not found: set `TBB_DIR` to OpenUSD's TBB.

## Objects or materials are missing

Read the warnings, or print the report with
[examples/report.py](../examples/report.py). To stop at the first problem, use
[`invalidValues=refuse`](conversion.md#file-format-arguments).

- `.serialized` and `.gz` meshes need zlib.
- Grey surfaces: their bsdf is not supported ([Limitations](limitations.md)),
  or the viewer does not support MaterialX OpenPBR.
- Textures missing from a converted `.usda`: write it next to the `.xml`.

## Wrong rotation or scale

Set `mitsubaSourceUpAxis=Z` or `mitsubaSourceMetersPerUnit=<n>`
([arguments](conversion.md#file-format-arguments)).
