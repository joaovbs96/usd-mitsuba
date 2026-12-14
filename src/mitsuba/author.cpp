// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/author.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <pxr/base/gf/range3f.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usdGeom/basisCurves.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xform.h>
#include <pxr/usd/usdRender/product.h>
#include <pxr/usd/usdRender/var.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/usd/usdRender/tokens.h>

#include "mitsuba/materials.h"
#include "usd_scene_import/usd/author.h"
#include "usd_scene_import/io/radiometry.h"
#include "usd_scene_import/usd/convert.h"
#include "usd_scene_import/usd/emission.h"
#include "usd_scene_import/usd/format_support.h"
#include "usd_scene_import/usd/lights.h"
#include "usd_scene_import/usd/mtlx.h"
#include "usd_scene_import/usd/render_settings.h"
#include "usd_scene_import/usd/surface_material.h"

PXR_NAMESPACE_USING_DIRECTIVE

namespace usd_mitsuba {

namespace {

using usd_scene_import::Mat4;
using usd_scene_import::NamePool;
using usd_scene_import::ToGf;

// Radius of the sphere light that stands for a point or spot light.
constexpr double kPointLightRadius = 0.01;

// Full opening angle in degrees of the distant light that stands for a
// directional light: about the sun's (0.53 degrees). A much smaller cone is
// not representable in single precision (the cosine of its half angle is 1 to
// within a few ulps), which makes renderers that sample the cone with float
// cosines over- or under-light.
constexpr double kDistantLightAngle = 0.5;

bool IsIdentity(const Mat4& m) { return m == usd_scene_import::Mat4Identity(); }

void SetLocal(const UsdGeomXformable& xformable, const Mat4& m) {
  if (!IsIdentity(m)) xformable.AddTransformOp().Set(ToGf(m));
}

void SetExtent(const UsdGeomBoundable& boundable, double half) {
  const float h = static_cast<float>(half);
  boundable.CreateExtentAttr().Set(VtVec3fArray{GfVec3f(-h), GfVec3f(h)});
}

class Author {
 public:
  Author(const SceneDescription& scene, const AuthorOptions& options, const UsdStageRefPtr& stage)
      : scene_(scene), options_(options), stage_(stage) {}

  void Run() {
    AuthorRoot();
    AuthorMaterial();
    AuthorGroups();
    AuthorShapes();
    AuthorCameras();
    AuthorLights();
    AuthorRender();
  }

 private:
  const SceneDescription& scene_;
  const AuthorOptions& options_;
  UsdStageRefPtr stage_;
  NamePool names_;
  SdfPath root_{"/Scene"};
  UsdShadeMaterial material_;
  std::vector<UsdShadeMaterial> materials_;
  SdfPath materials_scope_;
  std::vector<SdfPath> group_paths_;
  std::vector<SdfPath> camera_paths_;
  std::map<std::string, int> counters_;

  std::string NameFor(const std::string& id, const std::string& type) {
    if (!id.empty()) return id;
    return type + "_" + std::to_string(counters_[type]++);
  }

  SdfPath Scope(const char* name) {
    const SdfPath path = root_.AppendChild(TfToken(name));
    UsdGeomScope::Define(stage_, path);
    return path;
  }

  void AuthorRoot() {
    Mat4 conversion = usd_scene_import::Mat4Identity();
    if (options_.convert) {
      usd_scene_import::SetStageMetadata(stage_, 'Y', 1.0);
      usd_scene_import::UpAxisConversion(options_.source_up_axis, 'Y',
                                         options_.source_meters_per_unit, &conversion);
    } else {
      usd_scene_import::SetStageMetadata(stage_, options_.source_up_axis,
                                         options_.source_meters_per_unit);
    }
    // One transform under the default prim carries the conversion; the
    // content below keeps the source's own coordinates.
    const GfMatrix4d gf = ToGf(conversion);
    UsdGeomXform scene = usd_scene_import::DefineXform(stage_, root_, &gf);
    stage_->SetDefaultPrim(scene.GetPrim());

    VtDictionary inner;
    inner["version"] = VtValue(scene_.version);
    if (!scene_.dropped.empty())
      inner["dropped"] = VtValue(VtStringArray(scene_.dropped.begin(), scene_.dropped.end()));
    if (!scene_.notes.empty())
      inner["notes"] = VtValue(VtStringArray(scene_.notes.begin(), scene_.notes.end()));
    VtDictionary custom;
    custom["mitsuba"] = VtValue(inner);
    stage_->GetRootLayer()->SetCustomLayerData(custom);
  }

  // Authors the material of `surface` at `path`.
  UsdShadeMaterial DefineMaterial(const SdfPath& path, const usd_scene_import::SurfaceSpec& surface,
                                  double bump_aspect) {
    UsdShadeMaterial material = usd_scene_import::DefineSurfaceMaterial(stage_, path, surface);
    if (bump_aspect != 1) SetBumpAspect(material, bump_aspect);
    return material;
  }

  // A bump node has one scale for both axes of st. Where they need two, each
  // bump node becomes the nodes of its own graph in the MaterialX library, a
  // heighttonormal into a normalmap, whose scale can be a vector2.
  static void SetBumpAspect(const UsdShadeMaterial& material, double aspect) {
    std::vector<UsdShadeShader> bumps;
    for (const UsdPrim& prim : UsdPrimRange(material.GetPrim())) {
      const UsdShadeShader shader(prim);
      TfToken id;
      if (shader && shader.GetShaderId(&id) && id == "ND_bump_vector3") bumps.push_back(shader);
    }
    for (UsdShadeShader& bump : bumps) {
      float scale = 1;
      bump.GetInput(TfToken("scale")).Get(&scale);
      const UsdShadeInput height = bump.GetInput(TfToken("height"));
      UsdPrim prim = bump.GetPrim();
      const UsdStagePtr stage = prim.GetStage();
      const std::string base = prim.GetName().GetString() + "_slope";
      SdfPath path = prim.GetPath().ReplaceName(TfToken(base));
      for (int i = 1; stage->GetPrimAtPath(path); ++i)
        path = prim.GetPath().ReplaceName(TfToken(base + "_" + std::to_string(i)));
      UsdShadeShader slope = UsdShadeShader::Define(stage, path);
      slope.CreateIdAttr(VtValue(TfToken("ND_heighttonormal_vector3")));
      UsdShadeInput in = slope.CreateInput(TfToken("in"), SdfValueTypeNames->Float);
      const UsdShadeSourceInfoVector sources = height.GetConnectedSources();
      if (!sources.empty()) in.ConnectToSource(sources.front());
      const UsdShadeOutput out = slope.CreateOutput(TfToken("out"), SdfValueTypeNames->Float3);

      prim.RemoveProperty(height.GetFullName());
      prim.RemoveProperty(bump.GetInput(TfToken("scale")).GetFullName());
      bump.GetIdAttr().Set(TfToken("ND_normalmap_vector2"));
      bump.CreateInput(TfToken("in"), SdfValueTypeNames->Float3).ConnectToSource(out);
      bump.CreateInput(TfToken("scale"), SdfValueTypeNames->Float2)
          .Set(GfVec2f(scale, static_cast<float>(scale * aspect)));
    }
  }

  void AuthorMaterial() {
    const SdfPath scope = Scope("Materials");
    materials_scope_ = scope;
    // The default: Mitsuba's diffuse 0.5 for shapes without a bsdf, and the
    // stand-in for bsdfs that are not supported.
    material_ = usd_scene_import::DefineSurfaceMaterial(
        stage_, names_.ChildPath(scope, "Default"), DefaultSurface());
    std::vector<usd_scene_import::PrimDesc> prims;
    for (const MaterialDesc& m : scene_.materials)
      prims.push_back(Prim(names_.ChildPath(scope, m.name), "Material"));
    usd_scene_import::CreatePrims(stage_, prims);
    for (size_t i = 0; i < scene_.materials.size(); ++i)
      materials_.push_back(DefineMaterial(prims[i].path, scene_.materials[i].surface,
                                          scene_.materials[i].bump_aspect));
  }

  void AuthorGroups() {
    if (scene_.groups.empty()) return;
    const SdfPath scope = Scope("Prototypes");
    std::vector<usd_scene_import::PrimDesc> prims;
    std::vector<PlacedShape> shapes;
    for (const GroupDesc& g : scene_.groups) {
      const SdfPath path = names_.ChildPath(scope, NameFor(g.id, "group"));
      // A class prim is not drawn on its own; only instances show it.
      prims.push_back(Prim(path, "Xform"));
      prims.back().is_class = true;
      group_paths_.push_back(path);
      for (const ShapeDesc& s : g.shapes) PlaceShape(s, path, &shapes, &prims);
    }
    usd_scene_import::CreatePrims(stage_, prims);
    for (const PlacedShape& s : shapes) AuthorShape(s);
  }

  void AuthorShapes() {
    if (scene_.shapes.empty()) return;
    const SdfPath scope = Scope("Shapes");
    std::vector<usd_scene_import::PrimDesc> prims;
    std::vector<PlacedShape> shapes;
    for (const ShapeDesc& s : scene_.shapes) PlaceShape(s, scope, &shapes, &prims);
    usd_scene_import::CreatePrims(stage_, prims);
    for (const PlacedShape& s : shapes) AuthorShape(s);
  }

  // A shape with its path, and its emission with the path of its own material.
  struct PlacedShape {
    const ShapeDesc* shape = nullptr;
    SdfPath path;
    SdfPath emission_path;  // empty: the shape emits nothing
    double luminance = 0;
    usd_scene_import::Vec3 color{};
  };

  static usd_scene_import::PrimDesc Prim(const SdfPath& path, const char* type) {
    usd_scene_import::PrimDesc prim;
    prim.path = path;
    prim.type = TfToken(type);
    return prim;
  }

  // Names a shape and its emission material and lists their prims.
  void PlaceShape(const ShapeDesc& s, const SdfPath& parent, std::vector<PlacedShape>* shapes,
                  std::vector<usd_scene_import::PrimDesc>* prims) {
    PlacedShape placed;
    placed.shape = &s;
    placed.path = names_.ChildPath(parent, NameFor(s.id, s.type));
    const bool instance = s.kind == ShapeDesc::Kind::kInstance;
    const char* type = "Mesh";
    switch (s.kind) {
      case ShapeDesc::Kind::kMesh: type = "Mesh"; break;
      case ShapeDesc::Kind::kCube: type = "Cube"; break;
      case ShapeDesc::Kind::kSphere: type = "Sphere"; break;
      case ShapeDesc::Kind::kCurves: type = "BasisCurves"; break;
      case ShapeDesc::Kind::kInstance: type = "Xform"; break;
    }
    prims->push_back(Prim(placed.path, type));
    prims->back().binds_material = !instance;
    if (instance) prims->back().instance_of = group_paths_[static_cast<size_t>(s.group)];
    if (!instance && s.emissive &&
        (s.emission_texture ||
         usd_scene_import::EmissionFromRadiance(s.emission, &placed.luminance, &placed.color))) {
      placed.emission_path =
          names_.ChildPath(materials_scope_, placed.path.GetName() + "_Emission");
      prims->push_back(Prim(placed.emission_path, "Material"));
    }
    shapes->push_back(std::move(placed));
  }

  void AuthorShape(const PlacedShape& placed) {
    const ShapeDesc& s = *placed.shape;
    const SdfPath& path = placed.path;
    UsdPrim prim;
    switch (s.kind) {
      case ShapeDesc::Kind::kMesh: {
        // Vertex and face attributes keep Mitsuba's names ("vertex_<name>",
        // "face_<name>"), which mesh_attribute textures read; face attributes
        // are "uniform" primvars.
        usd_scene_import::MeshInput in =
            usd_scene_import::MeshInputFromMeshData(s.mesh, "vertex_", "face_");
        // Mitsuba calls a mesh's colour vertex_color whether the file stores it
        // as red/green/blue or as color_0..2, and mesh_attribute vertex_color
        // reads displayColor: a colour stored the second way fills it too.
        if (in.display_color.empty()) {
          for (const usd_scene_import::MeshAttribute& a : s.mesh.attributes) {
            if (a.name != "color" || a.components < 3) continue;
            const size_t n = static_cast<size_t>(a.components);
            for (size_t i = 0; i + n <= a.values.size(); i += n)
              in.display_color.push_back(GfVec3f(a.values[i], a.values[i + 1], a.values[i + 2]));
            in.display_color_interpolation = UsdGeomTokens->faceVarying;
            break;
          }
        }
        in.double_sided = s.double_sided;
        in.left_handed = s.flip_normals;
        in.attribute_namespace = "mitsuba";
        UsdGeomMesh mesh = usd_scene_import::DefineMesh(stage_, path, in);
        SetLocal(mesh, s.local);
        prim = mesh.GetPrim();
        break;
      }
      case ShapeDesc::Kind::kCube: {
        UsdGeomCube cube = UsdGeomCube::Define(stage_, path);
        cube.CreateSizeAttr().Set(2.0);
        SetExtent(cube, 1.0);
        cube.CreateDoubleSidedAttr().Set(s.double_sided);
        if (s.flip_normals) cube.CreateOrientationAttr().Set(UsdGeomTokens->leftHanded);
        SetLocal(cube, s.local);
        prim = cube.GetPrim();
        break;
      }
      case ShapeDesc::Kind::kSphere: {
        UsdGeomSphere sphere = UsdGeomSphere::Define(stage_, path);
        sphere.CreateRadiusAttr().Set(s.radius);
        SetExtent(sphere, s.radius);
        sphere.CreateDoubleSidedAttr().Set(s.double_sided);
        if (s.flip_normals) sphere.CreateOrientationAttr().Set(UsdGeomTokens->leftHanded);
        SetLocal(sphere, s.local);
        prim = sphere.GetPrim();
        break;
      }
      case ShapeDesc::Kind::kCurves: {
        UsdGeomBasisCurves curves = usd_scene_import::DefineCurves(stage_, path, s.curves);
        SetLocal(curves, s.local);
        prim = curves.GetPrim();
        break;
      }
      case ShapeDesc::Kind::kInstance: {
        UsdGeomXform xform = UsdGeomXform::Define(stage_, path);
        SetLocal(xform, s.local);
        return;  // the prototype's shapes carry the material binding
      }
    }
    UsdShadeMaterial material = material_;
    const size_t index = s.material < 0 ? materials_.size() : static_cast<size_t>(s.material);
    if (index < materials_.size()) material = materials_[index];
    if (!placed.emission_path.IsEmpty()) {
      // The shape stays geometry (visible to the camera, one sided through
      // its orientation) and emits through its material. It still reflects
      // with its bsdf; the emission is added to it.
      const usd_scene_import::SurfaceSpec base =
          index < scene_.materials.size() ? scene_.materials[index].surface : DefaultSurface();
      material = DefineMaterial(
          placed.emission_path,
          s.emission_texture ? WithEmission(base, s.emission_texture)
                             : WithEmission(base, placed.luminance, placed.color),
          index < scene_.materials.size() ? scene_.materials[index].bump_aspect : 1.0);
    }
    usd_scene_import::BindMaterial(prim, material);
  }

  void AuthorCameras() {
    if (scene_.sensors.empty()) return;
    const SdfPath scope = Scope("Cameras");
    for (const SensorDesc& s : scene_.sensors) {
      usd_scene_import::CameraDesc desc;
      desc.orthographic = s.orthographic;
      desc.focal_length = s.lens.focal_length;
      desc.horizontal_aperture = s.lens.horizontal_aperture;
      desc.vertical_aperture = s.lens.vertical_aperture;
      desc.near_clip = s.near_clip;
      desc.far_clip = s.far_clip;
      desc.focus_distance = s.focus_distance;
      // USD lens values are in tenths of a scene unit, so the aperture
      // diameter is 20 * radius of them: f-stop = focal length / diameter.
      if (s.aperture_radius > 0) desc.f_stop = s.lens.focal_length / (20.0 * s.aperture_radius);
      const SdfPath path = names_.ChildPath(scope, NameFor(s.id, s.type));
      const GfMatrix4d local = ToGf(s.local);
      usd_scene_import::DefineCamera(stage_, path, desc, &local);
      camera_paths_.push_back(path);
    }
  }

  // Splits an RGB value into a colour with largest channel 1 and a scale.
  static void ColorAndScale(const usd_scene_import::Vec3& rgb, double extra,
                            usd_scene_import::LightInputs* in) {
    const double peak = std::max({rgb[0], rgb[1], rgb[2]});
    if (!(peak > 0)) {
      in->color = GfVec3f(0.0f);
      in->intensity = 0.0f;
      return;
    }
    in->color = GfVec3f(static_cast<float>(rgb[0] / peak), static_cast<float>(rgb[1] / peak),
                        static_cast<float>(rgb[2] / peak));
    in->intensity = static_cast<float>(peak * extra);
  }

  void AuthorLights() {
    if (scene_.lights.empty()) return;
    const SdfPath scope = Scope("Lights");
    std::vector<usd_scene_import::PrimDesc> prims;
    for (const LightDesc& l : scene_.lights)
      prims.push_back(Prim(names_.ChildPath(scope, NameFor(l.id, l.type)),
                           l.kind == LightDesc::Kind::kDome          ? "DomeLight"
                           : l.kind == LightDesc::Kind::kDirectional ? "DistantLight"
                                                                     : "SphereLight"));
    usd_scene_import::CreatePrims(stage_, prims);
    size_t index = 0;
    for (const LightDesc& l : scene_.lights) {
      const SdfPath path = prims[index++].path;
      const GfMatrix4d local = ToGf(l.local);
      const GfMatrix4d* local_ptr = IsIdentity(l.local) ? nullptr : &local;
      usd_scene_import::LightInputs in;
      switch (l.kind) {
        case LightDesc::Kind::kDome: {
          usd_scene_import::DomeLightDesc dome;
          if (l.texture.empty()) {
            // Uniform: the radiance is the colour times the intensity.
            ColorAndScale(l.radiance, 1.0, &dome.inputs);
          } else {
            // Image: its texels are the radiance; the scale is the intensity.
            dome.inputs.intensity = static_cast<float>(l.radiance[0]);
            dome.texture = l.texture;
          }
          const auto light = usd_scene_import::DefineDomeLight(stage_, path, dome, local_ptr);
          if (!l.texture.empty() && !l.texture_color_space.empty())
            light.GetTextureFileAttr().SetColorSpace(TfToken(l.texture_color_space));
          break;
        }
        case LightDesc::Kind::kDirectional:
          // normalize on: the intensity is the irradiance on a surface facing
          // the light, whatever the opening angle.
          ColorAndScale(l.radiance, 1.0, &in);
          in.normalize = true;
          usd_scene_import::DefineDistantLight(stage_, path, in,
                                               kDistantLightAngle, local_ptr);
          break;
        case LightDesc::Kind::kPoint:
        case LightDesc::Kind::kSpot: {
          // A sphere light's intensity is its radiance times pi r^2.
          ColorAndScale(l.radiance,
                        usd_scene_import::SphereRadianceForIntensity(
                            1.0, kPointLightRadius),
                        &in);
          usd_scene_import::ConeShaping cone;
          if (l.kind == LightDesc::Kind::kSpot) {
            cone.angle = l.cutoff_angle;
            cone.softness = usd_scene_import::ConeSoftness(l.beam_width, l.cutoff_angle);
          }
          usd_scene_import::DefineSphereLight(stage_, path, in,
                                              kPointLightRadius, true, cone,
                                              local_ptr);
          break;
        }
      }
    }
  }

  void AuthorRender() {
    if (scene_.sensors.empty()) return;
    const SensorDesc& first = scene_.sensors.front();
    usd_scene_import::RenderSettingsDesc desc;
    desc.width = first.width;
    desc.height = first.height;
    desc.camera = camera_paths_.front();
    desc.max_depth = scene_.max_depth;
    for (size_t i = 0; i < scene_.sensors.size(); ++i) {
      const SensorDesc& s = scene_.sensors[i];
      desc.products.push_back({camera_paths_[i].GetName(), camera_paths_[i].GetName() + ".exr",
                               s.width, s.height, camera_paths_[i]});
    }
    UsdRenderSettings settings = usd_scene_import::DefineRenderSettings(stage_, Scope("Render"), desc);
    // hide_emitters: PrismRT's setting of Hydra's domeLightCameraVisibility.
    if (scene_.hide_emitters && settings)
      settings.GetPrim()
          .CreateAttribute(TfToken("prism:domeLightCameraVisibility"), SdfValueTypeNames->Bool)
          .Set(false);
  }
};

}  // namespace

void AuthorScene(const SceneDescription& scene, const AuthorOptions& options,
                 const UsdStageRefPtr& stage) {
  Author(scene, options, stage).Run();
}

}  // namespace usd_mitsuba
