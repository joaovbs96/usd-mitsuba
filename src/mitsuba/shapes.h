// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Meshes for the Mitsuba shapes that have no USD gprim (rectangle, disk, open
// cylinder), whose transform does not allow one (an ellipsoid) or whose
// material reads texture coordinates (cube, sphere). Counter-clockwise faces
// whose normals point where Mitsuba's do. No OpenUSD here.

#ifndef USD_MITSUBA_SHAPES_H
#define USD_MITSUBA_SHAPES_H

#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/mesh.h"

namespace usd_mitsuba {

// Segment counts of the tessellated round shapes.
constexpr int kDiskSegments = 64;
// The area-weighted geometric mean of the radius over the unit disk, exp(-1/2).
constexpr double kDiskMeanRadius = 0.60653065971263342;
constexpr int kCylinderSegments = 48;
constexpr int kSphereSegments = 48;
constexpr int kSphereRings = 24;

// [-1, 1]^2 in the XY plane, normal +Z: one quad. Texture coordinates follow
// Mitsuba's (x, y) / 2 + 1 / 2 with the image's top row at v = 0, so the
// stored `st` has v flipped.
usd_scene_import::MeshData MakeRectangleMesh();

// The unit disk in the XY plane, normal +Z: a triangle fan around the centre.
usd_scene_import::MeshData MakeDiskMesh();

// Mitsuba's cube as its mesh: [-1, 1]^3, two triangles per side, each side
// with its own 0..1 texture coordinates (st, v flipped as for mesh files) and
// a flat outward normal. Used when the cube's material reads texture
// coordinates, which a UsdGeomCube does not have.
usd_scene_import::MeshData MakeCubeMesh();

// An open tube from p0 to p1 with outward normals and no end caps. False for
// a zero-length axis or a radius that is not positive.
bool MakeCylinderMesh(const usd_scene_import::Vec3& p0, const usd_scene_import::Vec3& p1,
                      double radius, usd_scene_import::MeshData* out);

// A sphere with its poles on +/-Z, outward normals. With `with_uvs`, each
// corner carries Mitsuba's sphere texture coordinates (st, v flipped as for
// mesh files), for a sphere whose material reads them, which a UsdGeomSphere
// does not have.
usd_scene_import::MeshData MakeSphereMesh(const usd_scene_import::Vec3& center, double radius,
                                          bool with_uvs = false);

// Whether the upper-left 3x3 of `m` is a similarity (orthogonal columns of
// equal length, a mirror allowed): a sphere stays a sphere under it.
bool IsSimilarity(const usd_scene_import::Mat4& m, double tolerance = 1e-4);

// How a mesh's `st` lies on its surface, as the normal and bump maps of its
// material need it (docs/materials.md, "Tangent frame" and "Bump strength").
struct UvFrame {
  bool valid = false;  // the mesh has texture coordinates that span an area
  // dp/ds x dp/dt points against the shading normal: the bitangent along +t is
  // the opposite of n x dp/ds.
  bool reversed = false;
  // The length of the surface per unit of s, and per unit of t across it:
  // area-weighted geometric means over the mesh, after its transform.
  double stretch_s = 1, stretch_t = 1;
  // The share of the area whose handedness is not `reversed`'s.
  double mirrored_share = 0;
};

// Measures `mesh` under `to_world`. `mirror_turns_normals`: Mitsuba's normals
// change side under a mirroring `to_world` (normals it computes from the
// winding of the transformed vertices, and a sphere's), unlike transformed ones.
UvFrame MeasureUvFrame(const usd_scene_import::MeshData& mesh, const usd_scene_import::Mat4& to_world,
                       bool mirror_turns_normals);

// Flat per-face normals from the winding (one per face, "uniform").
void SetFlatNormals(usd_scene_import::MeshData* mesh);

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_SHAPES_H
