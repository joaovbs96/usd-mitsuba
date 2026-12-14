# Conversion

What the plugin makes of a Mitsuba scene. Materials: [materials.md](materials.md).
What is not converted: [limitations.md](limitations.md).

## The stage

```
/Scene                              default prim (Xform), with the axis and unit conversion
  Materials/Default                 grey, for shapes without a supported bsdf
  Materials/<bsdf id or type_n>     one open_pbr_surface material per bsdf
  Materials/<shape>_Emission        the same with emission, for a shape with an area emitter
  Shapes/<id or type_n>             the shapes
  Prototypes/<id or group_n>        the shapegroups, as class prims
  Cameras/<id or type_n>            one camera per sensor
  Lights/<id or type_n>             the other emitters
  Render/Settings                   the film size and the camera of the first sensor
  Render/Products/<camera>          one render product per sensor
  Render/Vars/color                 the colour output
```

- `type_n` is the plugin type and a number (`rectangle_0`). Each shape keeps
  its `to_world`. The same file always gives the same stage.
- The layout and arguments change only in a new major version; material and
  light values can change in a minor one.

## Warnings and notes

`customLayerData["mitsuba"]` holds `version`, `dropped` (not converted or
approximated, with line numbers; also USD warnings) and `notes`:

<!-- example: examples/report.py -->
```python
from pxr import Usd

stage = Usd.Stage.Open("scene.xml")
info = stage.GetRootLayer().customLayerData["mitsuba"]
print("version:", info["version"])
for message in info.get("dropped", []):
    print("dropped:", message)
for message in info.get("notes", []):
    print("note:", message)
```

## Renderer hints

On `Render/Settings`, for PrismRT; other renderers ignore them:

- `prism:paths:maxDepth`: the integrator's `max_depth` (unset when -1).
- `prism:domeLightCameraVisibility`: `false` with `hide_emitters` (domes only).

## Shapes

| Mitsuba | USD |
| --- | --- |
| `cube`, `sphere` | `Cube`, `Sphere`, or a `Mesh` when the material needs UVs (or the sphere's scale is not uniform) |
| `rectangle`, `disk`, `cylinder` | `Mesh` (the cylinder is open) |
| `obj`, `ply`, `serialized` | `Mesh`, smooth normals when the file has none; `.serialized` and `.gz` need zlib |
| `shapegroup`, `instance` | A prototype and native instances |
| `merge` | Its child shapes |
| `bsplinecurve`, `linearcurve` | `BasisCurves` (`.packed` files are not read) |

- `flip_normals`, `face_normals` (file normals kept as `mitsuba:fileNormals`)
  and `flip_tex_coords` are supported; UVs use USD's v = 0 at the bottom.
- Only shapes with a `twosided` bsdf are `doubleSided`.
- Vertex colours become `displayColor`; other PLY attributes become
  `vertex_<name>` and `face_<name>` primvars for `mesh_attribute`.

## Scene files

- `<default>`, `$name`, `<include>`, ids and `<ref>` are supported. Includes
  resolve relative to the including file, then its includers (at most 16
  levels, 256 includes).
- Malformed values are errors, as in Mitsuba. A `$name` without a default
  warns and stays as written.
- Files below version 2.0 are upgraded as Mitsuba 3 does (`camelCase` to
  `snake_case`, `to_uv`, `<lookAt>`, unit rotation axes). An included file keeps
  its own version.

## Cameras

| Mitsuba | USD |
| --- | --- |
| `perspective` | `fov` and `fov_axis`, or `focal_length` (35 mm equivalent, default 50 mm) |
| `thinlens` | The same with `fStop` and `focusDistance` |
| `orthographic` | Orthographic camera with the window of `to_world` |

`near_clip` and `far_clip` give the clipping range. The film gives only its
size (default 768 x 576); the first sensor is the render settings camera.

## Lights

Lights emit Mitsuba's radiance, intensity or irradiance.

| Mitsuba | USD |
| --- | --- |
| `area` | Emissive material ([area emitters](#area-emitters)) |
| `point` | `SphereLight` with `treatAsPoint`, radius 0.01 |
| `spot` | The same with `ShapingAPI` (`cutoff_angle`, `beam_width`); smooth edge where Mitsuba's is linear |
| `directional` | `DistantLight`, angle 0.5 degrees |
| `constant`, `envmap` | `DomeLight` ([environment maps](#environment-maps)) |
| `sun`, `sky`, `sunsky` | A `DistantLight` (only with `sun_direction`) and a uniform `DomeLight`: rough approximations |

An emitter without a value gets 1, with a warning (`spot`, whose documented
default is 1, without one). Several domes are all converted.

### Area emitters

The shape gets a copy of its material with emission, `<shape>_Emission`
([Emission](materials.md#emission)); the radiance can be a texture and
`flip_normals` changes the emitting side.

### Environment maps

The dome references the original image; `scale` is its intensity. The rotation
of `to_world` is kept, translation, scale and mirroring are dropped. 8-bit
images warn (the dome texture is read as linear). EXR files with Rec. 2020, P3
or AP0 chromaticities get the matching colour space tag.

### Colours and spectra

- `rgb` and numbers are linear Rec. 709; `srgb` and `#rrggbb` are decoded.
- A one-value `spectrum` is `(v, v, v)` on a material and equal-energy white on
  an emitter; wavelength lists are reduced to RGB with a warning; spectrum files
  are not read.
- `blackbody` gives only the colour times `scale`: **the light is much darker
  than in Mitsuba.**
- The Mitsuba variant does not matter; polarisation is ignored.

## File format arguments

| Argument | Values | Meaning |
| --- | --- | --- |
| `mitsubaSourceUpAxis` | `Y` (default), `Z` | The scene's up axis |
| `mitsubaSourceMetersPerUnit` | number, default 1 | Metres per scene unit |
| `mitsubaConvertAxes` | `1` (default), `0` | Convert to Y up and metres with a transform on `/Scene`, or keep the geometry and declare axis and unit |
| `invalidValues` | `drop` (default), `refuse` | Drop what cannot be converted, or refuse the file |

Wrong values of the first three warn and use the default; another
`invalidValues` is an error. Approximations and integrator, sampler and filter
messages never refuse a file; an unsupported medium on a shape and
`hide_emitters` do.

<!-- example: examples/format_args.py -->
```python
from pxr import Sdf, Usd

# Arguments in the path: the source is Z up and in centimetres.
stage = Usd.Stage.Open(
    "scene.xml:SDF_FORMAT_ARGS:mitsubaSourceUpAxis=Z&mitsubaSourceMetersPerUnit=0.01")

# Arguments as a dictionary: refuse the file if an element is unsupported or invalid.
layer = Sdf.Layer.FindOrOpen("scene.xml", {"invalidValues": "refuse"})
print(layer is not None)
```

## Using the stage in other layers

<!-- example: examples/reference.py -->
```python
from pxr import Usd

stage = Usd.Stage.CreateNew("shot.usda")
stage.DefinePrim("/World/Set").GetReferences().AddReference("scene.xml")
stage.GetRootLayer().Save()
```

`usdcat scene.xml -o scene.usda` gives a file that does not need the plugin.
Images stay separate files with paths relative to the `.xml`: **write the
`.usda` next to the `.xml`** (with `--flatten` the paths become absolute).

## File access

The plugin reads only the local regular files the scene names (includes,
meshes). Images are referenced, not copied.

## The .xml extension

Mitsuba files have no extension of their own, so the plugin registers `.xml`.
Only one loaded plugin can own it (with two, OpenUSD's choice is not
predictable). A file whose root element is not `<scene>` fails with an error.
