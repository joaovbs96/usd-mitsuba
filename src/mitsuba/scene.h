// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The scene description a Mitsuba file is read into: plain data with no
// OpenUSD types. The parser and interpreter fill it, the authoring step turns
// it into USD.

#ifndef USD_MITSUBA_SCENE_H
#define USD_MITSUBA_SCENE_H

#include <string>
#include <vector>

#include "usd_scene_import/io/curves.h"
#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/mesh.h"
#include "usd_scene_import/io/surface_spec.h"

namespace usd_mitsuba {

// One surface material: a name for the USD prim and the surface it describes.
struct MaterialDesc {
  std::string name;  // the bsdf's `id`, or "<type>_<n>" when it has none
  usd_scene_import::SurfaceSpec surface;
  // The slopes of the surface's bump maps across s over those along s: the
  // shape's st is stretched differently on its two axes (1: it is not).
  double bump_aspect = 1;
};

// One shape as it is authored: a prim with a local transform.
struct ShapeDesc {
  enum class Kind {
    kMesh,      // `mesh` holds the geometry (files and tessellated analytic shapes)
    kCube,      // UsdGeomCube of size 2
    kSphere,    // UsdGeomSphere of `radius`
    kInstance,  // a native instance of `groups[group]`
    kCurves,    // `curves` holds the control points (bsplinecurve, linearcurve)
  };
  Kind kind = Kind::kMesh;
  std::string id;    // the `id` attribute, empty when there is none
  std::string type;  // plugin type ("obj", "rectangle", ...), used for naming
  int line = 0;
  // The transform authored on the prim. For a sphere it includes the centre.
  usd_scene_import::Mat4 local = usd_scene_import::Mat4Identity();
  double radius = 1;
  usd_scene_import::MeshData mesh;
  usd_scene_import::CurvesData curves;
  // Mitsuba's flip_normals: authored normals are negated and the prim is
  // left-handed, so both shading and facing flip.
  bool flip_normals = false;
  // The shape's bsdf is a `twosided` one.
  bool double_sided = false;
  // Mitsuba's normals of the shape change side under a mirroring transform
  // (see MeasureUvFrame).
  bool mirror_turns_normals = false;
  // Index into SceneDescription::materials, or -1 for the default material
  // (a grey diffuse surface: Mitsuba's default for a shape without a bsdf,
  // and the stand-in for a bsdf that is not supported).
  int material = -1;
  // The shape carries an area emitter: it stays geometry and gets its
  // material plus emission with this radiance (linear RGB), or with the
  // colour texture `emission_texture` when that is set.
  bool emissive = false;
  usd_scene_import::Vec3 emission{0, 0, 0};
  usd_scene_import::TexturePtr emission_texture;
  int group = -1;  // kInstance
};

// One light that is not geometry. `radiance` is the value Mitsuba gives the
// emitter (intensity for point and spot lights, irradiance for directional
// ones, radiance for domes) as linear RGB, scale included.
struct LightDesc {
  enum class Kind {
    kPoint,
    kSpot,
    kDirectional,  // `local` shines along -Z, as every USD light
    kDome,         // uniform, or a lat-long image when `texture` is set
  };
  Kind kind = Kind::kPoint;
  std::string id;
  std::string type;  // Mitsuba plugin type, used for naming
  int line = 0;
  usd_scene_import::Mat4 local = usd_scene_import::Mat4Identity();
  usd_scene_import::Vec3 radiance{1, 1, 1};
  double cutoff_angle = 0;  // kSpot, degrees
  double beam_width = 0;    // kSpot, degrees
  std::string texture;      // kDome: asset path of the lat-long image
  std::string texture_color_space;  // kDome: colour space tag of the image; empty: linear Rec. 709
};

struct GroupDesc {
  std::string id;
  int line = 0;
  std::vector<ShapeDesc> shapes;
};

struct SensorDesc {
  std::string id;
  std::string type;  // "perspective", "thinlens" or "orthographic"
  int line = 0;
  // An orthographic camera: `lens` holds the apertures of its view window.
  bool orthographic = false;
  // Camera-to-world for a USD camera (looks down -Z, +Y up).
  usd_scene_import::Mat4 local = usd_scene_import::Mat4Identity();
  usd_scene_import::CameraLens lens;
  double near_clip = 0.01;
  double far_clip = 10000;
  double focus_distance = 0;
  double aperture_radius = 0;  // thinlens only, scene units
  int width = 768;             // the film, Mitsuba's default size when not given
  int height = 576;
};

struct SceneDescription {
  // The `version` attribute of <scene>, as written ("3.0.0", "0.5.0").
  std::string version;
  std::vector<ShapeDesc> shapes;    // document order; instances included
  std::vector<GroupDesc> groups;    // shapegroups, document order
  std::vector<SensorDesc> sensors;  // document order; the first is the default
  std::vector<LightDesc> lights;    // document order
  std::vector<MaterialDesc> materials;  // one per distinct bsdf, in order of first use
  // The integrator's hide_emitters (its own or a nested integrator's): camera
  // rays do not see the emitters, the domes among them.
  bool hide_emitters = false;
  // The integrator's max_depth (its own, else a nested integrator's), in
  // Mitsuba's counting: 1 shows emission only, 2 adds direct light. 0: none
  // given, or -1 (unlimited), and nothing is authored.
  int max_depth = 0;
  // The warnings about dropped elements, "line N: message", for the layer
  // metadata.
  std::vector<std::string> dropped;
  // Information about what was done (a setting authored as a renderer hint),
  // "line N: message"; not problems, so not in `dropped`.
  std::vector<std::string> notes;
};

}  // namespace usd_mitsuba

#endif  // USD_MITSUBA_SCENE_H
