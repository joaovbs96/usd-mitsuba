# usd-mitsuba

An OpenUSD file format plugin that opens [Mitsuba 3](https://www.mitsuba-renderer.org/)
scenes as USD layers.

![The Wooden Staircase: Mitsuba 3 render, PrismRT render of the converted stage, and their difference](docs/images/staircase.png)
<sub>Left: Mitsuba 3. Middle: [PrismRT](https://github.com/joaovbs96/prism-rt), from the stage usd-mitsuba makes of the same file. Right: the [LDR-FLIP](https://github.com/NVlabs/flip) difference. Credits: [below](#licence-and-credits).</sub>

- Open Mitsuba `.xml` files (versions 0.5, 0.6 and 3.x) in `usdview`,
  `usdcat` or Python, or reference them from other stages. Import only: it
  does not write Mitsuba files.
- Primitives, OBJ, PLY and `.serialized` meshes, shape groups, instances and
  curves.
- Sensors, UsdLux lights, area emitters and environment maps.
- BSDFs as MaterialX OpenPBR, with textures, bump and normal maps and
  homogeneous media.
- A warning with the line number for each element it cannot convert.

Needs OpenUSD 26.08 built with MaterialX (not the `usd-core` pip package),
CMake 3.21+, a C++17 compiler, and zlib for `.serialized` meshes.

## Install

```
git clone --recurse-submodules https://github.com/joaovbs96/usd-mitsuba.git
cd usd-mitsuba
cmake --preset default -Dpxr_DIR=<usd> -DCMAKE_PREFIX_PATH=<usd>
cmake --build build --config Release --parallel
cmake --install build --config Release --prefix <prefix>
```

Use `--preset ninja` on Linux and macOS. `<usd>` is an OpenUSD built by
`build_usd.py`; other setups: [Building](docs/building.md).

## Use

Set `PXR_PLUGINPATH_NAME` to `<prefix>/plugin/usd/usdMitsuba/resources`, with
OpenUSD [on the paths](docs/building.md#run-time-environment). In `examples/`:

<!-- commands: examples -->
```
usdview scene.xml
usdcat scene.xml -o scene.usda
```

<!-- example: examples/open_stage.py -->
```python
from pxr import Usd

stage = Usd.Stage.Open("scene.xml")
print(stage.GetDefaultPrim().GetPath())  # /Scene
for prim in stage.Traverse():
    print(prim.GetPath(), prim.GetTypeName())
```

[File format arguments](docs/conversion.md#file-format-arguments) set the up
axis, the unit and error handling. The plugin owns the `.xml` extension; only
one loaded plugin can.

## Documentation

- [Building](docs/building.md) and [testing](docs/testing.md)
- [Conversion](docs/conversion.md): stage, shapes, cameras, lights, arguments
- [Materials](docs/materials.md) and their [formulas](docs/material-formulas.md)
- [Limitations](docs/limitations.md), [troubleshooting](docs/troubleshooting.md)
- [Contributing](CONTRIBUTING.md), [security](SECURITY.md)

[hdMitsuba](https://github.com/google/hdmitsuba) works the other way round
(renders USD with Mitsuba) and is an independent project.

## Licence and credits

Apache License 2.0 ([LICENSE](LICENSE), [NOTICE](NOTICE)). Binary distributions
also include the `LICENSE` and `NOTICE` of `external/core` and the licences of
the code it vendors (pugixml, tinyobjloader, tinyply, stb, tinyexr, miniz; in
`external/core/third_party`). The plugin contains no Mitsuba source code.

The image shows ["The Wooden Staircase"](http://www.blendswap.com/blends/view/77668)
by Wig42 ([CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)), in the
Mitsuba version from Benedikt Bitterli's
[Rendering Resources](https://benedikt-bitterli.me/resources/). It is a
modified render; the scene is not in this repository.
