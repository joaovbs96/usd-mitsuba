# Limitations

The plugin only imports. Everything it drops, and every reported
approximation, gives a warning with the line number and is listed in the
[layer metadata](conversion.md#warnings-and-notes).

## Not converted

- Shapes: `hair`, `heightfield`, `sdfgrid`, `ellipsoids`, `.packed` curves.
- Sensors other than `perspective`, `thinlens`, `orthographic`. Render settings
  other than the film size, `max_depth` and `hide_emitters`.
- Emitters: `projector`, `directionalarea`, area emitters on instanced shapes,
  `bitmap` and `data` environment maps.
- BSDFs: `hair`, `measured_polarized`, `hk`, `difftrans`, `polarizer` and
  others (grey; see [materials](materials.md)).
- Textures other than `bitmap`, `checkerboard`, `mesh_attribute` and 0.x
  `scale`. Media other than `homogeneous` inside a dielectric. Spectrum files.

## Approximated

- Materials: see [the list](materials.md#differences-from-mitsuba); `measured`
  becomes one fitted lobe.
- Bump and normal maps: one strength per shape; partly mirrored UVs reverse the
  normal map in the smaller part ([Textures](materials.md#textures)).
- One-sided surfaces show their back (black in Mitsuba).
- Spectra become RGB; `blackbody` keeps only the colour, so it is much darker.
- `point` and `spot` are small spheres; `directional` has a 0.5 degree angle;
  `sun`, `sky`, `sunsky` become one distant light and a uniform dome.
- Media densities do not follow `mitsubaSourceMetersPerUnit`.

## Extension

- Only one loaded plugin can own the [`.xml` extension](conversion.md#the-xml-extension).
