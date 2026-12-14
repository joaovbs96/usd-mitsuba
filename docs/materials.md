# Materials

Each Mitsuba `bsdf` becomes one MaterialX `open_pbr_surface` in
`/Scene/Materials`. The models differ and the stage holds RGB, not spectra, so
results are approximations. Equations and sources:
[material-formulas.md](material-formulas.md).

| Mitsuba | OpenPBR |
| --- | --- |
| `diffuse`, `roughdiffuse` | Diffuse base |
| `dielectric`, `roughdielectric`, `thindielectric` | Transmission |
| `conductor`, `roughconductor` | Metal |
| `plastic`, `roughplastic`, `phong`, `ward` (0.x) | Diffuse base under a specular layer |
| `coating`, `roughcoating` (0.x) | A coat on the nested material |
| `principled`, `principledthin` | The matching OpenPBR inputs |
| `twosided`, `blendbsdf`, `mask`, `null`, `bumpmap`, `normalmap` | [Adapters](#adapters) on the nested material |
| `measured` | One fitted lobe |
| `hk`, `difftrans`, `hair`, `measured_polarized`, polarisers, `irawan`, `mixturebsdf`, `sssbsdf`, ... | Grey, with a warning |

Materials are named after the bsdf `id` or `<type>_<n>`; shapes without a bsdf
get `Default` (grey 0.5). Variants: `<shape>_Emission`, `<bsdf>_<medium id>`.
Property names are Mitsuba 3's (0.x files are
[upgraded](conversion.md#scene-files)). Colours and numbers can be textures
unless noted; unusable values warn and take the default; unsupported
properties warn once per bsdf. The shader prim is `Surface` (for `blendbsdf`,
the `mix` of `Surface_bg` and `Surface_fg`).

## Units and colour

- Colours are linear Rec. 709 (`lin_rec709`); spectra become RGB, as in
  Mitsuba's RGB variants ([Colours and spectra](conversion.md#colours-and-spectra)).
- Media depths are in scene units and do not follow
  `mitsubaSourceMetersPerUnit`.

## Roughness

`specular_roughness = sqrt(alpha)` (default 0.1). `ggx` is exact; `beckmann`
(the default) becomes GGX with `alpha / 1.1`. `alpha_u`/`alpha_v` set the
anisotropy (ignored by `roughplastic` and `roughcoating`). Rough metal and
glass are brighter than in Mitsuba, which loses multiple-scattered light.

## Index of refraction

`int_ior` and `ext_ior` are numbers or Mitsuba's names (`bk7`, `water`, ...).
In air, `specular_ior` is `int_ior / ext_ior`. Glass in another medium uses
`int_ior`, and a ratio below 1 (a bubble) uses 1, both with a warning. `thindielectric` always uses the
ratio.

## Diffuse, dielectrics, conductors

- `diffuse`: `reflectance` is `base_color`, exact. `roughdiffuse` becomes smooth
  diffuse with a warning.
- Dielectrics: `specular_transmittance` is `transmission_color`,
  `specular_reflectance` is `specular_color` (no textures, no tint inside the
  object); `thindielectric` is thin-walled.
- Conductors: `base_color` is the head-on reflectance, `specular_color` the
  edge. `material` takes Mitsuba's metal names (case-sensitive; unknown names
  give copper); `eta` and `k` override it (no textures; with only `k`, `eta`
  is 1). Nothing given is a perfect mirror (copper before 2.0).
  `specular_reflectance` multiplies the result; 0.x `ext_eta` divides `eta` and
  `k`.

## Plastics, coatings, phong and ward

- Plastics: `base_color` is solved so that diffuse light matches Mitsuba for
  uniform lighting (`nonlinear` included; clamped at 1 with a warning).
  `roughplastic` is brighter at grazing angles.
- `coating`, `roughcoating`: `coat_ior`, `coat_roughness`, and `coat_color` from
  `sigma_a` and `thickness` (no textures). The nested `base_color` keeps
  Mitsuba 0.6's diffuse light.
- `phong`, `ward`: a specular layer over `diffuse_reflectance`, with a warning;
  edges are brighter and saturated specular colours lose some colour.

## principled

`base_color`, `metallic`, `roughness`, `anisotropic`, `specular` or `eta`,
`spec_tint`, `sheen`, `clearcoat` and `spec_trans` map to the matching OpenPBR
inputs; `flatness` is dropped. `base_color` is raised for the light OpenPBR's
specular layer takes. Differences: `spec_tint` also tints metal edges, sheen is
stronger, clearcoat is darker head-on and brighter at grazing angles.
`anisotropic`, `spec_tint`, `sheen_tint`, `specular`, `eta` and
`clearcoat_gloss` cannot be textures.

`principledthin` is thin-walled (default `eta` 1.5); `diff_trans` becomes
thin-walled subsurface.

## Adapters

- `twosided`: the shape is `doubleSided`; a second bsdf for the back is not
  supported. **One-sided surfaces show their back** (black in Mitsuba).
- `blendbsdf`: a MaterialX `mix`, `weight` is the share of the second bsdf.
- `mask`: `geometry_opacity` from `opacity`; `null`: opacity 0.
- `bumpmap`: a MaterialX `bump` node, strength per shape
  ([Bump strength](#textures)).
- `normalmap`: a MaterialX `normalmap` node with a `bitmap`, strength 1, green
  axis flipped per shape to match Mitsuba ([Tangent frame](#textures)).

A missing or unsupported nested bsdf gives grey.

## measured

The RGL tabulated BSDF (`filename`, resolved like an image) is reduced to one
lobe: diffuse when the highlight is wide, else dielectric or metal depending
on how the albedo changes towards grazing angles. It keeps the head-on colour,
brightness, highlight width and metal or dielectric look, not angle-dependent
colour or fine structure. RGB-only, missing or unreadable tables give grey.

## Interior media

A `homogeneous` medium inside a `dielectric` or `roughdielectric` becomes the
OpenPBR transmission volume, with exact coefficients (`sigma_t`, `albedo`,
`scale`, or 0.x `sigma_a`, `sigma_s`) and the `hg` phase function (others
isotropic). Its colour replaces `specular_transmittance`. Other media are
dropped.

## Textures

- `bitmap`: `to_uv`, `wrap_mode` (`repeat`, `mirror`, `clamp`), `filter_type`,
  `raw`; `gamma` and `channel` warn. `.png`, `.jpg`, `.tga`, `.bmp` are sRGB,
  other formats linear (**`.ppm` is linear here, sRGB in Mitsuba**). EXR
  chromaticities Rec. 2020, P3 and AP0 are tagged.
- `checkerboard` (textured colours allowed), 0.x `scale`, and `mesh_attribute`
  (`vertex_color`, `vertex_<name>`, `face_<name>` from PLY).
- Number images are decoded as colours, as in Mitsuba; use `raw` for 8-bit data.
- **Tangent frame.** Mitsuba's frame is `(dp/du, n x dp/du, n)`; MaterialX's
  bitangent follows +t of the authored `st`, which is Mitsuba's v flipped. The
  plugin measures each shape and flips the `normalmap` green axis where the
  frames disagree. With partly mirrored UVs the larger part decides, with a
  warning.
- **Bump strength.** The plugin writes `16 scale / length`, with the surface
  length per UV unit measured once per shape and axis (`heighttonormal` plus
  `normalmap` when the axes differ by more than 5%). Bumps on uneven UVs (a
  sphere, a disk) are too weak in places and too strong in others.
- **Shared maps.** Shapes that share a bsdf with a normal or bump map share the
  material when their lengths agree within 5%; others get `<name>_uv_<n>`
  copies.

## Emission

An `area` emitter sets `emission_color` and `emission_luminance`; their product
is Mitsuba's `radiance`. A coat darkens emission (Mitsuba's does not).

## Differences from Mitsuba

Reported approximations are in the [layer metadata](conversion.md#warnings-and-notes).
Unreported: rough metal and glass, backs of one-sided surfaces, emission under
a coat, `sheen` and `spec_tint` on metals, `.ppm` images, `roughcoating`'s
Beckmann conversion, conductors with only `k` or the default `ext_eta`, per-shape
bump strength, and media depth when the unit is not a metre.
