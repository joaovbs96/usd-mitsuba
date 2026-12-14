// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Shapes, shape groups, sensors and the list of what is dropped: scene text to
// SceneDescription.

#include <algorithm>
#include <cmath>
#include <string>

#include "mitsuba/parser.h"
#include "mitsuba/shapes.h"
#include "test_helpers.h"

using namespace usd_mitsuba;
using namespace helpers;
using usd_scene_import::HasError;

namespace {

bool Read(const std::string& body, SceneDescription* scene, Problems* problems,
          ParseOptions options = ParseOptions()) {
  // A sensor is added unless the body has one, so only the tested warnings remain.
  const std::string sensor = body.find("<sensor") == std::string::npos ? "<sensor type=\"perspective\"/>" : "";
  problems->clear();
  return ParseMitsubaScene("<scene version=\"3.0.0\">" + body + sensor + "</scene>", options,
                           scene, problems);
}

bool Read05(const std::string& body, SceneDescription* scene, Problems* problems) {
  return ParseMitsubaScene("<scene version=\"0.5.0\">" + body + "</scene>", ParseOptions(), scene,
                           problems);
}

const char* kCubeObj =
    "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\nv -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
    "f 1 4 3 2\nf 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf 4 1 5 8\n";

MemoryFiles WithObj() {
  MemoryFiles fs;
  fs.files["d/cube.obj"] = kCubeObj;
  fs.files["d/quad_vn.obj"] =
      "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvn 0 0 1\nf 1//1 2//1 3//1 4//1\n";
  fs.files["d/sub/cube.obj"] =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0.25\nvt 1 0.25\nvt 0 1\nf 1/1 2/2 3/3\n";
  return fs;
}

}  // namespace

// ---- rectangle, cube, sphere, disk, cylinder

TEST(RectangleIsOneQuadFacingPlusZ) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"rectangle\"/>", &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 1u);
  if (scene.shapes.empty()) return;
  const usd_scene_import::MeshData& m = scene.shapes[0].mesh;
  CHECK_EQ(m.points.size(), 4u);
  CHECK_EQ(m.face_vertex_counts.size(), 1u);
  CHECK_EQ(m.face_vertex_counts[0], 4);
  // Counter-clockwise from +z: twice the area is 8 for the 2 x 2 square.
  double twice_area = 0;
  for (int i = 0; i < 4; ++i) {
    const auto& a = m.points[static_cast<size_t>(m.face_vertex_indices[static_cast<size_t>(i)])];
    const auto& b =
        m.points[static_cast<size_t>(m.face_vertex_indices[static_cast<size_t>((i + 1) % 4)])];
    twice_area += a[0] * b[1] - a[1] * b[0];
  }
  CHECK_NEAR(twice_area, 8, 1e-6);
  CHECK_NEAR(m.min[0], -1, 0);
  CHECK_NEAR(m.max[1], 1, 0);
  CHECK(m.normals_per_corner);
  CHECK_NEAR(m.normals[0][2], 1, 0);
  // Mitsuba's uv with the image's top row at v = 0: stored st has v flipped.
  CHECK_NEAR(m.uvs[0][0], 0, 1e-6);
  CHECK_NEAR(m.uvs[0][1], 1, 1e-6);
  CHECK_NEAR(m.uvs[2][0], 1, 1e-6);
  CHECK_NEAR(m.uvs[2][1], 0, 1e-6);
  // A rotation of 90 degrees about +x tilts the normal to -y, as the transform
  // authored on the prim does.
  CHECK(Read("<shape type=\"rectangle\"><transform name=\"to_world\"><rotate x=\"1\" "
             "angle=\"90\"/></transform></shape>",
             &scene, &problems));
  CHECK_VEC(usd_scene_import::TransformDirection(scene.shapes[0].local, (Vec3{0, 0, 1})),
            (Vec3{0, -1, 0}));
}

TEST(CubeAndSphereAreGprimsWhenTheTransformAllowsIt) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"cube\" id=\"c\"><transform name=\"to_world\"><scale x=\"2\" y=\"3\" "
             "z=\"4\"/></transform></shape>"
             "<shape type=\"sphere\" id=\"s\"><point name=\"center\" x=\"1\" y=\"2\" z=\"3\"/>"
             "<float name=\"radius\" value=\"2\"/><transform name=\"to_world\"><scale "
             "value=\"3\"/></transform></shape>",
             &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 2u);
  if (scene.shapes.size() != 2) return;
  CHECK(scene.shapes[0].kind == ShapeDesc::Kind::kCube);  // any affine map of a box is exact
  CHECK(scene.shapes[1].kind == ShapeDesc::Kind::kSphere);
  CHECK_NEAR(scene.shapes[1].radius, 2, 0);
  // The centre is inside to_world: (1, 2, 3) scaled by 3.
  CHECK_VEC(Apply(scene.shapes[1].local, (Vec3{0, 0, 0})), (Vec3{3, 6, 9}));
  CHECK_VEC(Apply(scene.shapes[1].local, (Vec3{1, 0, 0})), (Vec3{6, 6, 9}));  // radius * scale = 6
  CHECK_EQ(CountWarnings(problems), 0);
}

TEST(ASphereUnderAMirrorStaysASphereAndAnEllipsoidBecomesAMesh) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"sphere\"><transform name=\"to_world\"><scale x=\"-2\" y=\"2\" "
             "z=\"2\"/></transform></shape>",
             &scene, &problems));
  CHECK(scene.shapes.at(0).kind == ShapeDesc::Kind::kSphere);
  CHECK(Read("<shape type=\"sphere\"><transform name=\"to_world\"><scale x=\"1\" y=\"2\" "
             "z=\"1\"/></transform></shape>",
             &scene, &problems));
  CHECK(scene.shapes.at(0).kind == ShapeDesc::Kind::kMesh);
  CHECK_EQ(CountWarnings(problems), 1);
  const auto& m = scene.shapes.at(0).mesh;
  CHECK(!m.points.empty());
  // Every point is on the unit sphere (the ellipsoid comes from the transform).
  for (const auto& p : m.points) CHECK_NEAR(std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]), 1, 1e-5);
  // Outward normals: the corner normal is the position.
  size_t n = 0;
  for (int index : m.face_vertex_indices) {
    const auto& p = m.points[static_cast<size_t>(index)];
    const auto& nn = m.normals[n++];
    CHECK_NEAR(p[0] * nn[0] + p[1] * nn[1] + p[2] * nn[2], 1, 1e-5);
  }
  // Winding agrees with the normals.
  size_t at = 0;
  for (int count : m.face_vertex_counts) {
    const auto& a = m.points[static_cast<size_t>(m.face_vertex_indices[at])];
    const auto& b = m.points[static_cast<size_t>(m.face_vertex_indices[at + 1])];
    const auto& c = m.points[static_cast<size_t>(m.face_vertex_indices[at + 2])];
    const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    CHECK(nx * a[0] + ny * a[1] + nz * a[2] > 0);
    at += static_cast<size_t>(count);
  }
}

TEST(SphereWithABadRadiusIsDropped) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"sphere\"><float name=\"radius\" value=\"0\"/></shape>", &scene,
             &problems));
  CHECK(scene.shapes.empty());
  CHECK_EQ(CountWarnings(problems), 1);
}

TEST(DiskIsAFanFacingPlusZ) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"disk\"/>", &scene, &problems));
  const auto& m = scene.shapes.at(0).mesh;
  CHECK_EQ(m.points.size(), static_cast<size_t>(kDiskSegments + 1));
  CHECK_EQ(m.face_vertex_counts.size(), static_cast<size_t>(kDiskSegments));
  CHECK_NEAR(m.max[0], 1, 1e-6);
  double area2 = 0;
  for (size_t f = 0; f < m.face_vertex_counts.size(); ++f) {
    const auto& a = m.points[static_cast<size_t>(m.face_vertex_indices[f * 3])];
    const auto& b = m.points[static_cast<size_t>(m.face_vertex_indices[f * 3 + 1])];
    const auto& c = m.points[static_cast<size_t>(m.face_vertex_indices[f * 3 + 2])];
    area2 += (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    CHECK_NEAR(m.normals[f][2], 1, 0);
  }
  CHECK(area2 > 0);  // counter-clockwise from +z
  CHECK(!m.normals_per_corner);
}

TEST(ATexturedCubeIsMitsubasCubeMesh) {
  // A UsdGeomCube has no texture coordinates: with a checkerboard (or any
  // texture over uv) the cube is Mitsuba's 24-vertex mesh; otherwise a cube.
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"cube\"><bsdf type=\"diffuse\"><texture name=\"reflectance\" "
             "type=\"checkerboard\"/></bsdf></shape>"
             "<shape type=\"cube\"><bsdf type=\"diffuse\"><rgb name=\"reflectance\" "
             "value=\"0.5\"/></bsdf></shape>",
             &scene, &problems));
  CHECK(scene.shapes.at(0).kind == ShapeDesc::Kind::kMesh);
  CHECK(scene.shapes.at(1).kind == ShapeDesc::Kind::kCube);
  const auto& m = scene.shapes.at(0).mesh;
  CHECK_EQ(m.points.size(), static_cast<size_t>(24));
  CHECK_EQ(m.face_vertex_counts.size(), static_cast<size_t>(12));
  CHECK_EQ(m.uvs.size(), static_cast<size_t>(36));
  CHECK_EQ(m.normals.size(), static_cast<size_t>(12));
  CHECK_NEAR(m.min[0], -1, 0);
  CHECK_NEAR(m.max[2], 1, 0);
  for (size_t f = 0; f < 12; ++f) {
    // Flat outward normals: the normal points along the face centre.
    double c[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k)
      for (int i = 0; i < 3; ++i)
        c[i] += m.points[static_cast<size_t>(m.face_vertex_indices[f * 3 + static_cast<size_t>(k)])][static_cast<size_t>(i)] / 3;
    CHECK(m.normals[f][0] * c[0] + m.normals[f][1] * c[1] + m.normals[f][2] * c[2] > 0.3);
  }
  // Mitsuba's first side (y = -1): vertex (1, -1, -1) has uv (0, 1), st (0, 0);
  // (-1, -1, 1) has uv (1, 0), st (1, 1).
  CHECK_NEAR(m.uvs[0][0], 0, 0);
  CHECK_NEAR(m.uvs[0][1], 0, 0);
  CHECK_NEAR(m.uvs[2][0], 1, 0);
  CHECK_NEAR(m.uvs[2][1], 1, 0);
}

TEST(ATexturedSphereIsAMeshWithMitsubasSphereUv) {
  // A UsdGeomSphere has no texture coordinates: with a texture over uv the
  // sphere is a mesh whose st is Mitsuba's (phi / 2 pi, theta / pi), v
  // flipped; otherwise a sphere.
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"sphere\"><bsdf type=\"diffuse\"><texture name=\"reflectance\" "
             "type=\"checkerboard\"/></bsdf></shape>"
             "<shape type=\"sphere\"><bsdf type=\"diffuse\"><rgb name=\"reflectance\" "
             "value=\"0.5\"/></bsdf></shape>",
             &scene, &problems));
  CHECK_EQ(CountWarnings(problems), 0);
  CHECK(scene.shapes.at(0).kind == ShapeDesc::Kind::kMesh);
  CHECK(scene.shapes.at(1).kind == ShapeDesc::Kind::kSphere);
  const auto& m = scene.shapes.at(0).mesh;
  CHECK_EQ(m.uvs.size(), m.face_vertex_indices.size());
  CHECK_EQ(m.normals.size(), m.face_vertex_indices.size());
  CHECK(m.normals_per_corner);
  size_t at = 0;
  for (int count : m.face_vertex_counts) {
    double max_u = 0;
    for (int k = 0; k < count; ++k) max_u = std::max(max_u, static_cast<double>(m.uvs[at + static_cast<size_t>(k)][0]));
    for (int k = 0; k < count; ++k) {
      const auto& p = m.points[static_cast<size_t>(m.face_vertex_indices[at + static_cast<size_t>(k)])];
      const auto& uv = m.uvs[at + static_cast<size_t>(k)];
      CHECK_NEAR(uv[1], 1 - std::acos(std::max(-1.0, std::min(1.0, static_cast<double>(p[2])))) / usd_scene_import::kPi, 1e-5);
      if (std::fabs(p[2]) > 1 - 1e-6) continue;  // a pole: the middle u of its triangle
      double u = std::atan2(p[1], p[0]) / (2 * usd_scene_import::kPi);
      if (u < 0) u += 1;
      if (u < 1e-6 && max_u > 0.5) u = 1;  // the seam side of a face next to it
      CHECK_NEAR(uv[0], u, 1e-5);
    }
    at += static_cast<size_t>(count);
  }
}

TEST(DiskAndCylinderCarryMitsubasTextureCoordinates) {
  // Mitsuba's disk uv is (r, phi / 2 pi) and its cylinder uv (phi / 2 pi,
  // height / length); st is (u, 1 - v), as for mesh files.
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"disk\"/><shape type=\"cylinder\"/>", &scene, &problems));
  const auto& disk = scene.shapes.at(0).mesh;
  CHECK_EQ(disk.uvs.size(), disk.face_vertex_indices.size());
  for (size_t c = 0; c < disk.uvs.size(); ++c) {
    const auto& p = disk.points[static_cast<size_t>(disk.face_vertex_indices[c])];
    const double r = std::sqrt(p[0] * p[0] + p[1] * p[1]);
    CHECK_NEAR(disk.uvs[c][0], r, 1e-5);
    if (r > 0.5) {
      double phi = std::atan2(p[1], p[0]) / (2 * usd_scene_import::kPi);
      if (phi < 0) phi += 1;
      // The closing corner of the last triangle takes v = 1, not 0.
      const double v = 1 - disk.uvs[c][1];
      CHECK(std::abs(v - phi) < 1e-5 || std::abs(v - phi - 1) < 1e-5);
    }
  }
  const auto& tube = scene.shapes.at(1).mesh;
  CHECK_EQ(tube.uvs.size(), tube.face_vertex_indices.size());
  for (size_t c = 0; c < tube.uvs.size(); ++c) {
    const auto& p = tube.points[static_cast<size_t>(tube.face_vertex_indices[c])];
    CHECK_NEAR(1 - tube.uvs[c][1], p[2], 1e-5);  // p0 = (0, 0, 0), p1 = (0, 0, 1)
  }
  // A quarter turn round the default axis is u = 0.25 (Mitsuba's frame about +z
  // starts on +x): the corner at (0, 1, 0).
  bool found = false;
  for (size_t c = 0; c < tube.uvs.size(); ++c) {
    const auto& p = tube.points[static_cast<size_t>(tube.face_vertex_indices[c])];
    if (std::abs(p[1] - 1) < 1e-5 && std::abs(p[0]) < 1e-5) {
      found = true;
      CHECK_NEAR(tube.uvs[c][0], 0.25, 1e-5);
    }
  }
  CHECK(found);
}

TEST(CylinderIsAnOpenTubeWithOutwardNormals) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"cylinder\"><point name=\"p0\" x=\"1\" y=\"0\" z=\"0\"/>"
             "<point name=\"p1\" x=\"4\" y=\"0\" z=\"0\"/><float name=\"radius\" value=\"0.5\"/>"
             "</shape>",
             &scene, &problems));
  const auto& m = scene.shapes.at(0).mesh;
  // Two rings and one quad per segment: no end caps.
  CHECK_EQ(m.points.size(), static_cast<size_t>(2 * kCylinderSegments));
  CHECK_EQ(m.face_vertex_counts.size(), static_cast<size_t>(kCylinderSegments));
  CHECK_NEAR(m.min[0], 1, 1e-6);
  CHECK_NEAR(m.max[0], 4, 1e-6);
  CHECK_NEAR(m.max[1], 0.5, 1e-5);
  size_t n = 0;
  for (size_t f = 0; f < m.face_vertex_counts.size(); ++f) {
    // The face normal from the winding points away from the axis, like the corner normals.
    const auto& a = m.points[static_cast<size_t>(m.face_vertex_indices[f * 4])];
    const auto& b = m.points[static_cast<size_t>(m.face_vertex_indices[f * 4 + 1])];
    const auto& d = m.points[static_cast<size_t>(m.face_vertex_indices[f * 4 + 3])];
    const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const double vx = d[0] - a[0], vy = d[1] - a[1], vz = d[2] - a[2];
    const double ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    CHECK(ny * a[1] + nz * a[2] > 0);
    for (int k = 0; k < 4; ++k, ++n) {
      const auto& p = m.points[static_cast<size_t>(m.face_vertex_indices[f * 4 + static_cast<size_t>(k)])];
      CHECK_NEAR(m.normals[n][0], 0, 1e-6);
      CHECK_NEAR(m.normals[n][1] * p[1] + m.normals[n][2] * p[2], 0.5, 1e-5);
    }
  }
  CHECK(Read("<shape type=\"cylinder\"><float name=\"radius\" value=\"-1\"/></shape>", &scene,
             &problems));
  CHECK(scene.shapes.empty());
  CHECK(Read("<shape type=\"cylinder\"><point name=\"p1\" x=\"0\" y=\"0\" z=\"0\"/></shape>",
             &scene, &problems));
  CHECK(scene.shapes.empty());
}

TEST(SimilarityTest) {
  CHECK(IsSimilarity(usd_scene_import::ScaleMatrix(2, 2, 2)));
  CHECK(IsSimilarity(usd_scene_import::ScaleMatrix(-2, 2, 2)));
  CHECK(IsSimilarity(usd_scene_import::RotateMatrix(33, 1, 2, 3)));
  CHECK(!IsSimilarity(usd_scene_import::ScaleMatrix(1, 2, 1)));
  CHECK(!IsSimilarity(usd_scene_import::ScaleMatrix(0, 1, 1)));
  Mat4 shear = usd_scene_import::Mat4Identity();
  shear[4] = 0.5;  // column 1 gets an x component
  CHECK(!IsSimilarity(shear));
  // The rounding noise real scenes carry (4.37114e-008) is accepted.
  Mat4 noisy = usd_scene_import::RotateMatrix(90, 1, 0, 0);
  noisy[1] += 4.37114e-8;
  CHECK(IsSimilarity(noisy));
}

// ---- mesh files

TEST(ObjWithoutNormalsGetsSmoothNormalsAndFaceNormalsFlatOnes) {
  MemoryFiles fs = WithObj();
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"obj\"><string name=\"filename\" value=\"cube.obj\"/></shape>"
             "<shape type=\"obj\"><string name=\"filename\" value=\"cube.obj\"/>"
             "<boolean name=\"face_normals\" value=\"true\"/></shape>",
             &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 2u);
  if (scene.shapes.size() != 2) return;
  const auto& smooth = scene.shapes[0].mesh;
  CHECK(smooth.normals_per_corner);
  CHECK_EQ(smooth.normals.size(), smooth.face_vertex_indices.size());
  // A smooth cube corner normal points along the diagonal.
  CHECK_NEAR(std::fabs(smooth.normals[0][0]), 1 / std::sqrt(3.0), 1e-3);
  const auto& flat = scene.shapes[1].mesh;
  CHECK(!flat.normals_per_corner);
  CHECK_EQ(flat.normals.size(), flat.face_vertex_counts.size());
  CHECK_NEAR(flat.normals[0][2], -1, 1e-6);  // face 1 is the -z face
  CHECK_NEAR(flat.normals[1][2], 1, 1e-6);
}

TEST(FaceNormalsKeepTheFilesNormalsAsData) {
  MemoryFiles fs = WithObj();
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"obj\"><string name=\"filename\" value=\"quad_vn.obj\"/>"
             "<boolean name=\"face_normals\" value=\"true\"/></shape>"
             "<shape type=\"obj\"><string name=\"filename\" value=\"quad_vn.obj\"/></shape>"
             "<shape type=\"obj\"><string name=\"filename\" value=\"cube.obj\"/>"
             "<boolean name=\"face_normals\" value=\"true\"/></shape>",
             &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 3u);
  if (scene.shapes.size() != 3) return;
  const auto& flat = scene.shapes[0].mesh;
  CHECK_EQ(flat.normals.size(), 1u);
  CHECK(!flat.normals_per_corner);
  CHECK_EQ(flat.file_normals.size(), 4u);
  CHECK(flat.file_normals_per_corner);
  // A mesh that keeps its normals has no second copy; a file without normals has none to keep.
  CHECK(scene.shapes[1].mesh.file_normals.empty());
  CHECK_EQ(scene.shapes[1].mesh.normals.size(), 4u);
  CHECK(scene.shapes[2].mesh.file_normals.empty());
}

TEST(ObjTextureCoordinatesFollowFlipTexCoords) {
  MemoryFiles fs = WithObj();
  SceneDescription scene;
  Problems problems;
  // Default for obj: Mitsuba flips v, which makes the file's v the one USD expects.
  CHECK(Read("<shape type=\"obj\"><string name=\"filename\" value=\"sub/cube.obj\"/></shape>"
             "<shape type=\"obj\"><string name=\"filename\" value=\"sub/cube.obj\"/>"
             "<boolean name=\"flip_tex_coords\" value=\"false\"/></shape>",
             &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 2u);
  if (scene.shapes.size() != 2) return;
  CHECK_NEAR(scene.shapes[0].mesh.uvs[0][1], 0.25, 1e-6);
  CHECK_NEAR(scene.shapes[1].mesh.uvs[0][1], 0.75, 1e-6);
}

TEST(FlipNormalsNegatesTheNormalsAndSetsTheFlag) {
  MemoryFiles fs = WithObj();
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"obj\"><string name=\"filename\" value=\"cube.obj\"/>"
             "<boolean name=\"face_normals\" value=\"true\"/>"
             "<boolean name=\"flip_normals\" value=\"true\"/></shape>"
             "<shape type=\"rectangle\"><boolean name=\"flip_normals\" value=\"true\"/></shape>"
             "<shape type=\"cube\"><boolean name=\"flip_normals\" value=\"true\"/></shape>",
             &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 3u);
  if (scene.shapes.size() != 3) return;
  CHECK(scene.shapes[0].flip_normals);
  CHECK_NEAR(scene.shapes[0].mesh.normals[0][2], 1, 1e-6);  // was -z
  CHECK_NEAR(scene.shapes[1].mesh.normals[0][2], -1, 0);
  CHECK(scene.shapes[2].flip_normals);
}

TEST(MeshPathsAreRelativeToTheFileThatNamesThem) {
  MemoryFiles fs;
  fs.files["d/parts/inc.xml"] =
      "<scene version=\"3.0.0\"><shape type=\"obj\" id=\"m\"><string name=\"filename\" "
      "value=\"m.obj\"/></shape></scene>";
  fs.files["d/parts/m.obj"] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<include filename=\"parts/inc.xml\"/>", &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 1u);
  CHECK_EQ(CountWarnings(problems), 0);
}

TEST(PlyMeshesAreRead) {
  MemoryFiles fs;
  fs.files["d/t.ply"] =
      "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\n"
      "property float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n"
      "0 0 0\n1 0 0\n0 1 0\n3 0 1 2\n";
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"ply\"><string name=\"filename\" value=\"t.ply\"/></shape>", &scene,
             &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 1u);
  if (scene.shapes.empty()) return;
  CHECK_EQ(scene.shapes[0].mesh.points.size(), 3u);
  CHECK_EQ(scene.shapes[0].mesh.normals.size(), 3u);  // smooth normals were computed
}

TEST(UnreadableMeshesDropTheShapeWithAWarning) {
  MemoryFiles fs = WithObj();
  fs.files["d/bad.ply"] = "ply\nformat ascii 1.0\nelement vertex 3\n";
  fs.files["d/binary.bin"] = std::string("\0\1\2\3\4", 5);
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"obj\"><string name=\"filename\" value=\"missing.obj\"/></shape>"
             "<shape type=\"ply\"><string name=\"filename\" value=\"bad.ply\"/></shape>"
             "<shape type=\"obj\"><string name=\"filename\" value=\"binary.bin\"/></shape>"
             "<shape type=\"obj\"/>"
             "<shape type=\"cube\"/>",
             &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 1u);  // only the cube
  CHECK_EQ(CountWarnings(problems) >= 4, true);
  CHECK(!HasError(problems));
  // Without a reader (text with no location) mesh shapes are dropped as well.
  scene = SceneDescription();
  problems.clear();
  CHECK(Read("<shape type=\"obj\"><string name=\"filename\" value=\"cube.obj\"/></shape>", &scene,
             &problems));
  CHECK(scene.shapes.empty());
  CHECK(MessageContains(problems, "file location"));
}

// Two meshes (a quad and a triangle) in a version 3 file, zlib compressed.
const unsigned char kTwoMeshes[] = {
    0x1c, 0x04, 0x03, 0x00, 0x78, 0xda, 0x63, 0x10, 0x60, 0x60, 0x60, 0x61, 0x80, 0x00, 0x26, 0x06, 0x6c, 0xa0, 0xc1, 0x1e, 0x3b, 0x1f, 0x44, 0x23, 0xe4, 0x18, 0xa1, 0xfa, 0x99, 0xa0, 0x6c, 0x66, 0x20, 0x06, 0x00, 0x81, 0xcc, 0x03, 0x1c, 0x1c, 0x04, 0x03, 0x00, 0x78, 0xda, 0x63, 0x10, 0x60, 0x60, 0x60, 0x66, 0x80, 0x00, 0x46, 0x06, 0xac, 0xc0, 0x01, 0x17, 0x1f, 0xa4, 0x9e, 0x09, 0x88, 0x01, 0x11, 0xfc, 0x00, 0x98, 0x00, 0x00, 0x00, 0x00, 0x27, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00};

TEST(SerializedMeshesAreReadAndSelectedByShapeIndex) {
  MemoryFiles fs;
  fs.files["d/two.serialized"] =
      std::string(reinterpret_cast<const char*>(kTwoMeshes), sizeof(kTwoMeshes));
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"serialized\"><string name=\"filename\" value=\"two.serialized\"/>"
             "</shape>"
             "<shape type=\"serialized\"><string name=\"filename\" value=\"two.serialized\"/>"
             "<integer name=\"shape_index\" value=\"1\"/></shape>"
             "<shape type=\"serialized\"><string name=\"filename\" value=\"two.serialized\"/>"
             "<integer name=\"shape_index\" value=\"2\"/></shape>"
             "<shape type=\"serialized\"><string name=\"filename\" value=\"two.serialized\"/>"
             "<integer name=\"shape_index\" value=\"-1\"/></shape>",
             &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 2u);  // indices 2 and -1 are dropped
  CHECK_EQ(CountWarnings(problems), 2);
  if (scene.shapes.size() != 2) return;
  CHECK_EQ(scene.shapes[0].mesh.points.size(), 4u);
  CHECK_EQ(scene.shapes[1].mesh.points.size(), 3u);
  CHECK_EQ(scene.shapes[1].mesh.normals.size(), 3u);  // smooth normals were computed
}

TEST(SerializedAndUnknownShapesAreDroppedWithoutQuotingTheFile) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"serialized\"><string name=\"filename\" value=\"a.serialized\"/></shape>"
             "<shape type=\"hair\"/><shape type=\"SECRETPLUGIN\"/><shape type=\"cube\"/>",
             &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 1u);
  CHECK_EQ(CountWarnings(problems), 3);
  CHECK(MessageContains(problems, "a mesh file cannot be read"));
  CHECK(MessageContains(problems, "\"hair\""));
  CHECK(!MessageContains(problems, "SECRETPLUGIN"));
  CHECK_EQ(scene.dropped.size(), 3u);
}

// ---- curves and merge

TEST(CurveFilesAreSplitOnEmptyLinesAndBadFilesAreDropped) {
  MemoryFiles fs;
  fs.files["d/ok.txt"] = "# comment\n0 0 0 0.5\n1 0 0 0.5\n\n\n0 1 0 0.25\n1 1 0 0.25\n";
  fs.files["d/short.txt"] = "0 0 0 1\n1 0 0 1\n2 0 0 1\n";
  fs.files["d/bad.txt"] = "0 0 0\n1 0 0 1\n";
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"linearcurve\"><string name=\"filename\" value=\"ok.txt\"/></shape>"
             "<shape type=\"bsplinecurve\"><string name=\"filename\" value=\"short.txt\"/></shape>"
             "<shape type=\"linearcurve\"><string name=\"filename\" value=\"bad.txt\"/></shape>"
             "<shape type=\"bsplinecurve\"><string name=\"filename\" value=\"c.packed\"/></shape>",
             &scene, &problems, fs.Options()));
  CHECK_EQ(scene.shapes.size(), 1u);
  if (scene.shapes.empty()) return;
  const ShapeDesc& s = scene.shapes[0];
  CHECK(s.kind == ShapeDesc::Kind::kCurves);
  CHECK_EQ(s.curves.vertex_counts.size(), 2u);
  CHECK_NEAR(s.curves.widths[2], 0.5, 1e-6);  // the diameter
  CHECK(MessageContains(problems, "a B-spline needs 4 points per curve"));
  CHECK(MessageContains(problems, "not four numbers"));
  CHECK(MessageContains(problems, ".packed container"));
}

TEST(MergeChildrenAreImportedInGroupsToo) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"shapegroup\" id=\"g\"><shape type=\"merge\">"
             "<shape type=\"cube\"/><shape type=\"sphere\"/><bsdf type=\"diffuse\"/>"
             "</shape></shape><shape type=\"instance\"><ref id=\"g\"/></shape>",
             &scene, &problems));
  CHECK_EQ(scene.groups.size(), 1u);
  if (scene.groups.empty()) return;
  CHECK_EQ(scene.groups[0].shapes.size(), 2u);
  CHECK(MessageContains(problems, "a merge shape holds only shapes"));
}

// ---- shape groups and instances

TEST(ShapeGroupsAndInstances) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<shape type=\"instance\" id=\"i0\"><ref id=\"g\"/><transform name=\"to_world\">"
             "<translate x=\"5\"/></transform></shape>"
             "<shape type=\"shapegroup\" id=\"g\"><shape type=\"cube\"><transform "
             "name=\"to_world\"><translate y=\"1\"/></transform></shape>"
             "<shape type=\"sphere\"/><shape type=\"shapegroup\"/>"
             "<shape type=\"instance\"><ref id=\"g\"/></shape></shape>"
             "<shape type=\"instance\"><ref name=\"shapegroup\" id=\"g\"/></shape>"
             "<shape type=\"instance\"><ref id=\"nothing\"/></shape>"
             "<shape type=\"instance\"/>",
             &scene, &problems));
  CHECK_EQ(scene.groups.size(), 1u);
  if (scene.groups.empty()) return;
  CHECK_EQ(scene.groups[0].id, std::string("g"));
  CHECK_EQ(scene.groups[0].shapes.size(), 2u);  // a nested group and an instance are dropped
  // The group itself is not a shape of the scene; the two valid instances are.
  CHECK_EQ(scene.shapes.size(), 2u);
  CHECK(scene.shapes[0].kind == ShapeDesc::Kind::kInstance);  // defined before the group
  CHECK_EQ(scene.shapes[0].group, 0);
  CHECK_VEC(Apply(scene.shapes[0].local, (Vec3{0, 0, 0})), (Vec3{5, 0, 0}));
  CHECK_EQ(scene.shapes[1].group, 0);
  CHECK_VEC(Apply(scene.groups[0].shapes[0].local, (Vec3{0, 0, 0})), (Vec3{0, 1, 0}));
  CHECK_EQ(CountWarnings(problems), 4);
}

// ---- twosided and emitters

TEST(TwoSidedBsdfIsFoundNestedAndByReference) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<bsdf type=\"twosided\" id=\"ts\"><bsdf type=\"diffuse\"/></bsdf>"
             "<bsdf type=\"diffuse\" id=\"d\"/>"
             "<shape type=\"cube\"><ref id=\"ts\"/></shape>"
             "<shape type=\"cube\"><ref id=\"d\"/></shape>"
             "<shape type=\"cube\"><bsdf type=\"twosided\"><bsdf type=\"diffuse\"/></bsdf></shape>"
             "<shape type=\"cube\"><ref name=\"bsdf\" id=\"ts\"/></shape>",
             &scene, &problems));
  CHECK_EQ(scene.shapes.size(), 4u);
  if (scene.shapes.size() != 4) return;
  CHECK(scene.shapes[0].double_sided);
  CHECK(!scene.shapes[1].double_sided);
  CHECK(scene.shapes[2].double_sided);
  CHECK(scene.shapes[3].double_sided);
}

TEST(NotImportedElementsAreCountedOncePerKind) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<integrator type=\"path\"/><bsdf type=\"diffuse\" id=\"a\"/><bsdf type=\"diffuse\" "
             "id=\"b\"/><shape type=\"cube\"><texture type=\"bitmap\" name=\"t\"/></shape>",
             &scene, &problems));
  // bsdfs and textures are imported: only the render settings are listed.
  CHECK(!MessageContains(problems, "<bsdf>"));
  CHECK(MessageContains(problems, "1 <integrator> element is not imported"));
  CHECK_EQ(scene.dropped.size(), 1u);
}

// ---- sensors

TEST(PerspectiveSensorFieldOfViewOnTheFilmAxes) {
  SceneDescription scene;
  Problems problems;
  // A portrait film, 800 x 1000.
  auto focal = [&](const std::string& props) {
    CHECK(Read("<sensor type=\"perspective\">" + props +
                   "<film type=\"hdrfilm\"><integer name=\"width\" value=\"800\"/>"
                   "<integer name=\"height\" value=\"1000\"/></film></sensor>",
               &scene, &problems));
    return scene.sensors.at(0).lens.focal_length;
  };
  // x (default): 36 mm wide aperture, f = 18 / tan(45 deg) = 18
  CHECK_NEAR(focal("<float name=\"fov\" value=\"90\"/>"), 18, 1e-9);
  // y: half the height 45 / 2 = 22.5
  CHECK_NEAR(focal("<float name=\"fov\" value=\"90\"/><string name=\"fov_axis\" value=\"y\"/>"), 22.5,
             1e-9);
  CHECK_NEAR(focal("<float name=\"fov\" value=\"90\"/><string name=\"fov_axis\" value=\"smaller\"/>"),
             18, 1e-9);
  CHECK_NEAR(focal("<float name=\"fov\" value=\"90\"/><string name=\"fov_axis\" value=\"larger\"/>"),
             22.5, 1e-9);
  CHECK_NEAR(focal("<float name=\"fov\" value=\"90\"/><string name=\"fov_axis\" value=\"diagonal\"/>"),
             std::hypot(36, 45) / 2, 1e-9);
  CHECK_NEAR(scene.sensors[0].lens.vertical_aperture, 45, 1e-9);
  // A landscape film.
  CHECK(Read("<sensor type=\"perspective\"><float name=\"fov\" value=\"90\"/><string "
             "name=\"fov_axis\" value=\"y\"/><film type=\"hdrfilm\"><integer name=\"width\" "
             "value=\"1600\"/><integer name=\"height\" value=\"900\"/></film></sensor>",
             &scene, &problems));
  CHECK_NEAR(scene.sensors.at(0).lens.focal_length, 10.125, 1e-9);
  CHECK_EQ(scene.sensors[0].width, 1600);
}

TEST(FocalLengthIsA35mmDiagonalEquivalent) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<sensor type=\"perspective\"><string name=\"focal_length\" value=\"50mm\"/></sensor>",
             &scene, &problems));
  // The default film is 768 x 576: the 35 mm fov of the diagonal applies to its diagonal.
  const auto& lens = scene.sensors.at(0).lens;
  const double fov_diag = 2 * std::atan(std::hypot(36.0, 24.0) / 100);
  CHECK_NEAR(std::hypot(lens.horizontal_aperture, lens.vertical_aperture) / 2 / lens.focal_length,
             std::tan(fov_diag / 2), 1e-9);
  CHECK_EQ(scene.sensors[0].width, 768);
  CHECK_EQ(scene.sensors[0].height, 576);
  // No fov and no focal length means 50 mm.
  SceneDescription other;
  CHECK(Read("<sensor type=\"thinlens\"/>", &other, &problems));
  CHECK_NEAR(other.sensors.at(0).lens.focal_length, lens.focal_length, 1e-9);
}

TEST(InvalidFieldOfViewFallsBackWithAWarning) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<sensor type=\"perspective\"><float name=\"fov\" value=\"200\"/></sensor>", &scene,
             &problems));
  CHECK_NEAR(scene.sensors.at(0).lens.focal_length, 18 / std::tan(usd_scene_import::kPi / 4), 1e-9);
  CHECK_EQ(CountWarnings(problems), 1);
}

TEST(OurCameraSeesTheMitsubaImageUnmirrored) {
  SceneDescription scene;
  Problems problems;
  const std::string lookat = "<lookat origin=\"1, 2, -5\" target=\"0, 0.5, 0\" up=\"0, 1, 0\"/>";
  CHECK(Read("<sensor type=\"perspective\"><transform name=\"to_world\">" + lookat +
                 "</transform></sensor>"
                 "<shape type=\"cube\"><transform name=\"to_world\">" + lookat +
                 "</transform></shape>",
             &scene, &problems));
  const Mat4 to_world = scene.shapes.at(0).local;
  const Mat4& cam = scene.sensors.at(0).local;
  CHECK_NEAR(usd_scene_import::Mat3Determinant(cam), 1, 1e-9);
  Mat4 view, local;
  CHECK(usd_scene_import::Mat4Invert(cam, &view));
  CHECK(usd_scene_import::Mat4Invert(to_world, &local));
  for (const Vec3& p : {Vec3{0.3, 0.1, 0.2}, Vec3{-0.4, 0.9, 0.5}, Vec3{0.0, -0.2, -0.6}}) {
    const Vec3 q = Apply(local, p);  // Mitsuba camera space: +z forward, +x image left
    const Vec3 v = Apply(view, p);   // USD: -z forward, +x image right
    CHECK_NEAR(v[0] / -v[2], -q[0] / q[2], 1e-9);
    CHECK_NEAR(v[1] / -v[2], q[1] / q[2], 1e-9);
  }
}

TEST(ThinLensGivesApertureAndFocus) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<sensor type=\"thinlens\"><float name=\"fov\" value=\"40\"/><float "
             "name=\"aperture_radius\" value=\"0.25\"/><float name=\"focus_distance\" "
             "value=\"6\"/><float name=\"near_clip\" value=\"0.1\"/><float name=\"far_clip\" "
             "value=\"500\"/></sensor>",
             &scene, &problems));
  const SensorDesc& s = scene.sensors.at(0);
  CHECK_NEAR(s.aperture_radius, 0.25, 0);
  CHECK_NEAR(s.focus_distance, 6, 0);
  CHECK_NEAR(s.near_clip, 0.1, 0);
  CHECK_NEAR(s.far_clip, 500, 0);
}

TEST(SensorsAreAllKeptInOrderAndOthersAreDropped) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<sensor type=\"perspective\" id=\"a\"/><sensor type=\"fisheye\"/>"
             "<sensor type=\"thinlens\" id=\"b\"/>",
             &scene, &problems));
  CHECK_EQ(scene.sensors.size(), 2u);
  CHECK_EQ(scene.sensors[0].id, std::string("a"));
  CHECK_EQ(scene.sensors[1].id, std::string("b"));
  CHECK(MessageContains(problems, "\"fisheye\" sensor type is not supported"));
}

TEST(AMirroringSensorTransformIsAuthoredUnmirroredWithAWarning) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read("<sensor type=\"perspective\"><transform name=\"to_world\"><scale x=\"-1\"/>"
             "</transform></sensor>",
             &scene, &problems));
  CHECK_NEAR(usd_scene_import::Mat3Determinant(scene.sensors.at(0).local), 1, 1e-9);
  CHECK(MessageContains(problems, "mirrors"));
}

// ---- version 0.5 end to end

TEST(Version05SceneUsesTheUpgradedNames) {
  SceneDescription scene;
  Problems problems;
  CHECK(Read05("<sensor type=\"perspective\"><float name=\"fov\" value=\"30\"/><string "
               "name=\"fovAxis\" value=\"y\"/><transform name=\"toWorld\"><lookAt origin=\"0 0 5\" "
               "target=\"0 0 0\" up=\"0 1 0\"/></transform><film type=\"ldrfilm\"><integer "
               "name=\"width\" value=\"100\"/><integer name=\"height\" value=\"50\"/></film>"
               "</sensor><shape type=\"cube\"><transform name=\"toWorld\"><translate x=\"2\"/>"
               "</transform><boolean name=\"flipNormals\" value=\"true\"/></shape>",
               &scene, &problems));
  CHECK_EQ(scene.sensors.size(), 1u);
  CHECK_EQ(scene.shapes.size(), 1u);
  CHECK(scene.shapes.at(0).flip_normals);
  CHECK_VEC(Apply(scene.shapes[0].local, (Vec3{0, 0, 0})), (Vec3{2, 0, 0}));
  // fovAxis y with 30 degrees on a 2:1 film: half height is 36 / 2 / 2 / 2 = 4.5 mm.
  CHECK_NEAR(scene.sensors[0].lens.focal_length, 9 / std::tan(15 * usd_scene_import::kPi / 180),
             1e-9);
  CHECK_VEC(Apply(scene.sensors[0].local, (Vec3{0, 0, 0})), (Vec3{0, 0, 5}));
}

int main() { return RUN_ALL_TESTS(); }
