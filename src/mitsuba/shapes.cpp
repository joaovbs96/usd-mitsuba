// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/shapes.h"

#include <array>
#include <cmath>
#include <utility>

namespace usd_mitsuba {

namespace {

using usd_scene_import::MeshData;
using usd_scene_import::Vec3;
using F3 = std::array<float, 3>;

Vec3 Cross(const Vec3& a, const Vec3& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double Dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
double Length(const Vec3& a) { return std::sqrt(Dot(a, a)); }

F3 ToF3(const Vec3& v) {
  return {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
}

// Duff et al.'s perpendicular vector, as Mitsuba's coordinate_system.
Vec3 PerpendicularTo(const Vec3& n) {
  const double sign = n[2] < 0 ? -1.0 : 1.0;
  const double a = -1.0 / (sign + n[2]);
  const double b = n[0] * n[1] * a;
  return {sign * n[0] * n[0] * a + 1.0, sign * b, -sign * n[0]};
}

}  // namespace

MeshData MakeRectangleMesh() {
  MeshData m;
  m.points = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
  m.face_vertex_counts = {4};
  m.face_vertex_indices = {0, 1, 2, 3};
  m.normals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
  m.normals_per_corner = true;
  for (const auto& p : m.points) m.uvs.push_back({(p[0] + 1) * 0.5f, 1.0f - (p[1] + 1) * 0.5f});
  m.ComputeExtent();
  return m;
}

MeshData MakeDiskMesh() {
  MeshData m;
  m.points.push_back({0, 0, 0});
  for (int i = 0; i < kDiskSegments; ++i) {
    const double t = 2 * usd_scene_import::kPi * i / kDiskSegments;
    m.points.push_back({static_cast<float>(std::cos(t)), static_cast<float>(std::sin(t)), 0});
  }
  // Mitsuba's disk uv is (r, phi / 2 pi), with v flipped into USD's st as for
  // mesh files; the centre takes the middle angle of its triangle.
  for (int i = 0; i < kDiskSegments; ++i) {
    m.face_vertex_counts.push_back(3);
    m.face_vertex_indices.push_back(0);
    m.face_vertex_indices.push_back(1 + i);
    m.face_vertex_indices.push_back(1 + (i + 1) % kDiskSegments);
    m.normals.push_back({0, 0, 1});
    const float v0 = static_cast<float>(i) / kDiskSegments;
    const float v1 = static_cast<float>(i + 1) / kDiskSegments;
    m.uvs.push_back({0.0f, 1.0f - 0.5f * (v0 + v1)});
    m.uvs.push_back({1.0f, 1.0f - v0});
    m.uvs.push_back({1.0f, 1.0f - v1});
  }
  m.normals_per_corner = false;
  m.ComputeExtent();
  return m;
}

MeshData MakeCubeMesh() {
  // Mitsuba's cube vertices and texture coordinates (cube.cpp), in its order.
  static const float kPositions[24][3] = {
      {1, -1, -1}, {1, -1, 1},  {-1, -1, 1}, {-1, -1, -1}, {1, 1, -1},  {-1, 1, -1},
      {-1, 1, 1},  {1, 1, 1},   {1, -1, -1}, {1, 1, -1},   {1, 1, 1},   {1, -1, 1},
      {1, -1, 1},  {1, 1, 1},   {-1, 1, 1},  {-1, -1, 1},  {-1, -1, 1}, {-1, 1, 1},
      {-1, 1, -1}, {-1, -1, -1}, {1, 1, -1}, {1, -1, -1},  {-1, -1, -1}, {-1, 1, -1}};
  static const float kTexcoords[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
  MeshData m;
  for (int i = 0; i < 24; ++i) m.points.push_back({kPositions[i][0], kPositions[i][1], kPositions[i][2]});
  for (int side = 0; side < 6; ++side) {
    const int b = 4 * side;
    const int tris[2][3] = {{b, b + 1, b + 2}, {b + 3, b, b + 2}};
    for (const auto& tri : tris) {
      m.face_vertex_counts.push_back(3);
      for (int v : tri) {
        m.face_vertex_indices.push_back(v);
        const float* uv = kTexcoords[v - b];
        m.uvs.push_back({uv[0], 1.0f - uv[1]});
      }
      const auto& p0 = m.points[static_cast<size_t>(tri[0])];
      const auto& p1 = m.points[static_cast<size_t>(tri[1])];
      const auto& p2 = m.points[static_cast<size_t>(tri[2])];
      const Vec3 n = Cross({p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]},
                           {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]});
      const double len = Length(n);
      // + 0.0 turns the -0 components into 0.
      m.normals.push_back(ToF3({n[0] / len + 0.0, n[1] / len + 0.0, n[2] / len + 0.0}));
    }
  }
  m.normals_per_corner = false;
  m.ComputeExtent();
  return m;
}

bool MakeCylinderMesh(const Vec3& p0, const Vec3& p1, double radius, MeshData* out) {
  Vec3 d{p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
  const double length = Length(d);
  if (!(length > 0) || !std::isfinite(length) || !(radius > 0) || !std::isfinite(radius))
    return false;
  for (double& c : d) c /= length;
  const Vec3 u = PerpendicularTo(d);
  const Vec3 v = Cross(d, u);
  MeshData m;
  std::vector<Vec3> radial;
  for (int i = 0; i < kCylinderSegments; ++i) {
    const double t = 2 * usd_scene_import::kPi * i / kCylinderSegments;
    radial.push_back({u[0] * std::cos(t) + v[0] * std::sin(t), u[1] * std::cos(t) + v[1] * std::sin(t),
                      u[2] * std::cos(t) + v[2] * std::sin(t)});
  }
  for (const Vec3* end : {&p0, &p1})
    for (const Vec3& r : radial)
      m.points.push_back(ToF3({(*end)[0] + radius * r[0], (*end)[1] + radius * r[1],
                               (*end)[2] + radius * r[2]}));
  const int n = kCylinderSegments;
  for (int i = 0; i < n; ++i) {
    const int j = (i + 1) % n;
    const int quad[4] = {i, j, n + j, n + i};
    const int radial_of[4] = {i, j, j, i};
    // Mitsuba's cylinder uv is (phi / 2 pi, distance along the axis / length),
    // with v flipped into USD's st as for mesh files.
    const float corner_u[4] = {static_cast<float>(i) / n, static_cast<float>(i + 1) / n,
                               static_cast<float>(i + 1) / n, static_cast<float>(i) / n};
    const float corner_v[4] = {0, 0, 1, 1};
    m.face_vertex_counts.push_back(4);
    for (int k = 0; k < 4; ++k) {
      m.face_vertex_indices.push_back(quad[k]);
      m.normals.push_back(ToF3(radial[radial_of[k]]));
      m.uvs.push_back({corner_u[k], 1.0f - corner_v[k]});
    }
  }
  m.normals_per_corner = true;
  m.ComputeExtent();
  *out = std::move(m);
  return true;
}

MeshData MakeSphereMesh(const Vec3& center, double radius, bool with_uvs) {
  MeshData m;
  auto point = [&](int ring, int seg) {
    const double phi = usd_scene_import::kPi * ring / kSphereRings;
    const double theta = 2 * usd_scene_import::kPi * (seg % kSphereSegments) / kSphereSegments;
    return Vec3{std::sin(phi) * std::cos(theta), std::sin(phi) * std::sin(theta), std::cos(phi)};
  };
  // Vertices: the poles once, the other rings one per segment.
  std::vector<int> ring_start(kSphereRings + 1, 0);
  auto add = [&](const Vec3& unit) {
    m.points.push_back(ToF3({center[0] + radius * unit[0], center[1] + radius * unit[1],
                             center[2] + radius * unit[2]}));
  };
  add(point(0, 0));
  for (int r = 1; r < kSphereRings; ++r) {
    ring_start[r] = static_cast<int>(m.points.size());
    for (int s = 0; s < kSphereSegments; ++s) add(point(r, s));
  }
  const int south = static_cast<int>(m.points.size());
  add(point(kSphereRings, 0));
  auto index = [&](int ring, int seg) {
    if (ring == 0) return 0;
    if (ring == kSphereRings) return south;
    return ring_start[ring] + seg % kSphereSegments;
  };
  // Mitsuba's sphere uv is (phi / 2 pi, theta / pi), phi from +X towards +Y
  // in [0, 2 pi) and theta from the +Z pole, with v flipped into USD's st as
  // for mesh files. The corners on the seam take u = 1, and a pole takes the
  // middle u of its triangle.
  auto corner = [&](int ring, int seg, int face_seg) {
    m.face_vertex_indices.push_back(index(ring, seg));
    m.normals.push_back(ToF3(point(ring, seg)));
    if (!with_uvs) return;
    const bool pole = ring == 0 || ring == kSphereRings;
    const float u = pole ? (face_seg + 0.5f) / kSphereSegments
                         : static_cast<float>(seg) / kSphereSegments;
    m.uvs.push_back({u, 1.0f - static_cast<float>(ring) / kSphereRings});
  };
  for (int r = 0; r < kSphereRings; ++r) {
    for (int s = 0; s < kSphereSegments; ++s) {
      // Corners A (ring, seg), D (ring + 1, seg), C (ring + 1, seg + 1) and
      // B (ring, seg + 1); the wound order A, D, C, B points outward.
      if (r == 0) {
        m.face_vertex_counts.push_back(3);
        corner(0, s, s), corner(1, s, s), corner(1, s + 1, s);
      } else if (r == kSphereRings - 1) {
        m.face_vertex_counts.push_back(3);
        corner(r, s, s), corner(r + 1, s, s), corner(r, s + 1, s);
      } else {
        m.face_vertex_counts.push_back(4);
        corner(r, s, s), corner(r + 1, s, s), corner(r + 1, s + 1, s), corner(r, s + 1, s);
      }
    }
  }
  m.normals_per_corner = true;
  m.ComputeExtent();
  return m;
}

bool IsSimilarity(const usd_scene_import::Mat4& m, double tolerance) {
  const Vec3 c0{m[0], m[1], m[2]}, c1{m[4], m[5], m[6]}, c2{m[8], m[9], m[10]};
  const double l0 = Length(c0), l1 = Length(c1), l2 = Length(c2);
  if (!(l0 > 0) || !(l1 > 0) || !(l2 > 0)) return false;
  const double scale = (l0 + l1 + l2) / 3;
  if (std::fabs(l0 - scale) > tolerance * scale || std::fabs(l1 - scale) > tolerance * scale ||
      std::fabs(l2 - scale) > tolerance * scale)
    return false;
  const double s2 = scale * scale;
  return std::fabs(Dot(c0, c1)) <= tolerance * s2 && std::fabs(Dot(c0, c2)) <= tolerance * s2 &&
         std::fabs(Dot(c1, c2)) <= tolerance * s2;
}

UvFrame MeasureUvFrame(const MeshData& mesh, const usd_scene_import::Mat4& to_world,
                       bool mirror_turns_normals) {
  UvFrame out;
  if (mesh.uvs.size() != mesh.face_vertex_indices.size()) return out;
  const bool mirrored = usd_scene_import::Mat3Determinant(to_world) < 0;
  double total = 0, against = 0, log_s = 0, log_t = 0;
  size_t at = 0;
  for (size_t f = 0; f < mesh.face_vertex_counts.size(); ++f) {
    const size_t count = static_cast<size_t>(mesh.face_vertex_counts[f]);
    for (size_t k = 1; k + 1 < count; ++k) {
      const size_t corner[3] = {at, at + k, at + k + 1};
      Vec3 p[3];
      double uv[3][2];
      for (int i = 0; i < 3; ++i) {
        const auto& q = mesh.points[static_cast<size_t>(mesh.face_vertex_indices[corner[i]])];
        p[i] = {q[0], q[1], q[2]};
        uv[i][0] = mesh.uvs[corner[i]][0];
        uv[i][1] = mesh.uvs[corner[i]][1];
      }
      const double s1 = uv[1][0] - uv[0][0], t1 = uv[1][1] - uv[0][1];
      const double s2 = uv[2][0] - uv[0][0], t2 = uv[2][1] - uv[0][1];
      const double det = s1 * t2 - s2 * t1;
      // A sliver in st gives no direction.
      if (!(std::fabs(det) > 1e-9 * (std::fabs(s1 * t2) + std::fabs(s2 * t1)))) continue;
      const Vec3 e1{p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
      const Vec3 e2{p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
      const Vec3 w1 = usd_scene_import::TransformDirection(to_world, e1);
      const Vec3 w2 = usd_scene_import::TransformDirection(to_world, e2);
      const double area = Length(Cross(w1, w2));  // twice the triangle's
      const Vec3 dp_ds{(t2 * w1[0] - t1 * w2[0]) / det, (t2 * w1[1] - t1 * w2[1]) / det,
                       (t2 * w1[2] - t1 * w2[2]) / det};
      const double along_s = Length(dp_ds);
      if (!(area > 0) || !(along_s > 0) || !std::isfinite(area) || !std::isfinite(along_s)) continue;
      // |dp/ds x dp/dt| = area / |det|: across s, dp/dt covers that over |dp/ds|.
      const double across_s = area / std::fabs(det) / along_s;
      if (!(across_s > 0) || !std::isfinite(across_s)) continue;
      // The normal before the transform; none on the mesh: the winding's.
      Vec3 n{0, 0, 0};
      if (mesh.normals_per_corner && mesh.normals.size() == mesh.uvs.size()) {
        for (size_t c : corner)
          for (size_t i = 0; i < 3; ++i) n[i] += mesh.normals[c][i];
      } else if (f < mesh.normals.size()) {
        n = {mesh.normals[f][0], mesh.normals[f][1], mesh.normals[f][2]};
      }
      const Vec3 face = Cross(e1, e2);
      const bool behind = Dot(face, n) < 0;
      total += area;
      if ((det < 0) != behind) against += area;
      log_s += area * std::log(along_s);
      log_t += area * std::log(across_s);
    }
    at += count;
  }
  if (!(total > 0)) return out;
  out.valid = true;
  out.reversed = 2 * against > total;
  out.mirrored_share = (out.reversed ? total - against : against) / total;
  out.stretch_s = std::exp(log_s / total);
  out.stretch_t = std::exp(log_t / total);
  if (mirrored && !mirror_turns_normals) out.reversed = !out.reversed;
  return out;
}

void SetFlatNormals(MeshData* mesh) {
  // The file's normals are replaced; they stay on the mesh as data.
  if (!mesh->normals.empty()) {
    mesh->file_normals = std::move(mesh->normals);
    mesh->file_normals_per_corner = mesh->normals_per_corner;
  }
  mesh->normals.clear();
  mesh->normals_per_corner = false;
  size_t at = 0;
  for (int count : mesh->face_vertex_counts) {
    // Newell's method: right for any polygon.
    Vec3 n{0, 0, 0};
    for (int i = 0; i < count; ++i) {
      const auto& a = mesh->points[mesh->face_vertex_indices[at + i]];
      const auto& b = mesh->points[mesh->face_vertex_indices[at + (i + 1) % count]];
      n[0] += (static_cast<double>(a[1]) - b[1]) * (static_cast<double>(a[2]) + b[2]);
      n[1] += (static_cast<double>(a[2]) - b[2]) * (static_cast<double>(a[0]) + b[0]);
      n[2] += (static_cast<double>(a[0]) - b[0]) * (static_cast<double>(a[1]) + b[1]);
    }
    const double len = Length(n);
    if (len > 0 && std::isfinite(len))
      mesh->normals.push_back(ToF3({n[0] / len, n[1] / len, n[2] / len}));
    else
      mesh->normals.push_back({0, 0, 1});
    at += static_cast<size_t>(count);
  }
}

}  // namespace usd_mitsuba
