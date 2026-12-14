// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/interpret.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <set>

#include "mitsuba/emitters.h"
#include "mitsuba/materials.h"
#include "mitsuba/shapes.h"
#include "usd_scene_import/io/curves.h"
#include "usd_scene_import/io/mesh_file.h"
#include "usd_scene_import/io/normals.h"
#include "usd_scene_import/io/number.h"

namespace usd_mitsuba {

namespace {

namespace fs = std::filesystem;
using usd_scene_import::AddError;
using usd_scene_import::AddDropped;
using usd_scene_import::AddWarning;
using usd_scene_import::Mat4;
using usd_scene_import::Mat4Identity;
using usd_scene_import::Mat4Multiply;
using usd_scene_import::MeshData;
using usd_scene_import::Vec3;

// Plugin types Mitsuba defines. Only these are quoted in messages; any other
// text from the file is never repeated.
const std::set<std::string>& KnownShapeTypes() {
  static const std::set<std::string> s = {
      "obj",       "ply",        "serialized", "rectangle",   "cube",   "sphere",
      "disk",      "cylinder",   "shapegroup", "instance",    "merge",  "hair",
      "bsplinecurve", "linearcurve", "sdfgrid", "heightfield", "ellipsoids"};
  return s;
}

const std::set<std::string>& KnownSensorTypes() {
  static const std::set<std::string> s = {"perspective", "thinlens",  "orthographic",
                                          "radiancemeter", "irradiancemeter", "fisheye",
                                          "spherical",   "batch"};
  return s;
}

std::string Quoted(const std::set<std::string>& known, const std::string& type) {
  return known.count(type) ? "\"" + type + "\"" : "an unrecognised";
}

struct Interpreter {
  const SceneTree& tree;
  const ParseOptions& options;
  SceneDescription* scene;
  usd_scene_import::Problems* problems;
  std::map<std::string, const Element*> by_id;
  std::map<const Element*, int> group_index;
  bool failed = false;
  std::unique_ptr<MaterialReader> materials;
  // Media imported as the interior of a dielectric; the others are reported
  // as not imported.
  std::set<const Element*> used_media;

  void Warn(const Element& el, const std::string& message) {
    AddDropped(problems, el.line, (el.file == 0 ? "" : "(in an included file) ") + message);
  }

  // An approximation: reported, not a dropped element.
  void Note(const Element& el, const std::string& message) {
    AddWarning(problems, el.line, (el.file == 0 ? "" : "(in an included file) ") + message);
  }

  // ---- ids and refs

  void CollectIds(const Element& el) {
    if (!el.id.empty()) {
      if (!by_id.emplace(el.id, &el).second) {
        AddError(problems, el.line, "two elements have the same id");
        failed = true;
      }
    }
    for (const Element& c : el.children) CollectIds(c);
  }

  // Ids of the emitters some shape refers to: they are that shape's own, not lights of the scene.
  std::set<std::string> shape_emitters;

  void CollectShapeEmitters(const Element& el) {
    if (el.tag == "shape")
      for (const Element* r : Referenced(el))
        if (r->tag == "emitter" && !r->id.empty()) shape_emitters.insert(r->id);
    for (const Element& c : el.children) CollectShapeEmitters(c);
  }

  // The elements `el` refers to, through unnamed and named <ref>s.
  std::vector<const Element*> Referenced(const Element& el) const {
    std::vector<const Element*> out;
    auto add = [&](const std::string& id) {
      auto it = by_id.find(id);
      if (it != by_id.end()) out.push_back(it->second);
    };
    for (const std::string& id : el.refs) add(id);
    for (const auto& kv : el.props)
      if (kv.second.kind == Value::Kind::kRef) add(kv.second.text);
    return out;
  }

  // ---- properties

  double Number(const Element& el, const char* name, double fallback) {
    const Value* v = FindProp(el, name);
    if (!v) return fallback;
    if (v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) return v->number;
    Warn(el, "a property that should be a number has another type and is ignored");
    return fallback;
  }

  // hide_emitters of an integrator or of one it nests (aov, moment, ...).
  bool HidesEmitters(const Element& el) {
    if (Bool(el, "hide_emitters", false)) return true;
    for (const Element& c : el.children)
      if (c.tag == "integrator" && HidesEmitters(c)) return true;
    return false;
  }

  // max_depth of an integrator, else of the first integrator it nests that has
  // one. 0 when there is none or it is unlimited (-1).
  int MaxDepth(const Element& el) {
    const Value* v = FindProp(el, "max_depth");
    if (v && v->kind == Value::Kind::kInteger) return v->number >= 1 ? static_cast<int>(v->number) : 0;
    for (const Element& c : el.children)
      if (c.tag == "integrator")
        if (int d = MaxDepth(c)) return d;
    return 0;
  }

  bool Bool(const Element& el, const char* name, bool fallback) {
    const Value* v = FindProp(el, name);
    if (!v) return fallback;
    if (v->kind == Value::Kind::kBoolean) return v->boolean;
    Warn(el, "a property that should be a boolean has another type and is ignored");
    return fallback;
  }

  Vec3 Point(const Element& el, const char* name, const Vec3& fallback) {
    const Value* v = FindProp(el, name);
    if (!v) return fallback;
    if (v->kind == Value::Kind::kPoint || v->kind == Value::Kind::kVector) return v->vec;
    Warn(el, "a property that should be a point has another type and is ignored");
    return fallback;
  }

  Mat4 ToWorld(const Element& el) {
    const Value* v = FindProp(el, "to_world");
    if (!v) return Mat4Identity();
    if (v->kind == Value::Kind::kTransform) return v->matrix;
    Warn(el, "to_world is not a transform and is ignored");
    return Mat4Identity();
  }

  std::string String(const Element& el, const char* name) {
    const Value* v = FindProp(el, name);
    return v && v->kind == Value::Kind::kString ? v->text : std::string();
  }

  // ---- mesh files

  bool ReadRelative(const Element& el, const std::string& name, std::string* bytes,
                    std::string* error) {
    if (!options.reader || options.source_path.empty()) {
      *error = "a mesh file needs a file location for the scene and none is known";
      return false;
    }
    std::string last;
    for (const std::string& dir : tree.file_dirs[static_cast<size_t>(el.file)]) {
      const std::string path =
          (fs::u8path(dir) / fs::u8path(name)).lexically_normal().u8string();
      if (options.reader(path, usd_scene_import::kMaxMeshBytes, bytes, &last)) return true;
    }
    *error = last;
    return false;
  }

  bool LoadMeshFile(const Element& el, ShapeDesc* shape) {
    const std::string filename = String(el, "filename");
    if (filename.empty()) {
      Warn(el, "a mesh shape has no filename and is dropped");
      return false;
    }
    std::string bytes, error;
    if (!ReadRelative(el, filename, &bytes, &error)) {
      Warn(el, "a mesh file cannot be read and the shape is dropped: " + error);
      return false;
    }
    // Only .serialized files hold several meshes; shape_index picks one.
    size_t shape_index = 0;
    if (shape->type == "serialized") {
      const double index = Number(el, "shape_index", 0);
      if (!(index >= 0) || index != std::floor(index) || index > 4294967295.0) {
        Warn(el, "shape_index is not a non-negative integer and the shape is dropped");
        return false;
      }
      shape_index = static_cast<size_t>(index);
    }
    usd_scene_import::Problems mesh_problems;
    if (!usd_scene_import::ReadMeshBytes(bytes, filename, &shape->mesh, &mesh_problems,
                                         shape_index)) {
      std::string why = "the mesh format is not supported";
      for (const auto& p : mesh_problems) why = p.message;
      Warn(el, "a mesh file cannot be used and the shape is dropped: " + why);
      return false;
    }
    for (const auto& p : mesh_problems)
      if (p.severity == usd_scene_import::Severity::kWarning) Warn(el, "mesh file: " + p.message);
    MeshData& mesh = shape->mesh;
    // Mitsuba's v = 0 is the image's top row, USD's is the bottom: with
    // flip_tex_coords (default true for obj) the file's v is already USD's.
    const bool flip_default = shape->type == "obj";
    if (!Bool(el, "flip_tex_coords", flip_default))
      for (auto& uv : mesh.uvs) uv[1] = 1.0f - uv[1];
    if (Bool(el, "face_normals", false)) {
      SetFlatNormals(&mesh);
      shape->mirror_turns_normals = true;
    } else if (mesh.normals.empty()) {
      // Mitsuba computes smooth vertex normals when the file has none.
      usd_scene_import::SmoothNormals(&mesh, 180.0);
      shape->mirror_turns_normals = true;
    }
    return true;
  }

  // ---- curves

  // Mitsuba's curve file: one control point per line, "x y z radius"; an empty
  // line starts a new curve. Lines starting with '#' are skipped.
  bool LoadCurves(const Element& el, ShapeDesc* shape) {
    const std::string filename = String(el, "filename");
    if (filename.empty()) {
      Warn(el, "a curve shape has no filename and is dropped");
      return false;
    }
    const std::string packed = ".packed";
    if (filename.size() >= packed.size() &&
        filename.compare(filename.size() - packed.size(), packed.size(), packed) == 0) {
      Warn(el, "a curve shape read from a .packed container is not supported and is dropped");
      return false;
    }
    std::string bytes, error;
    if (!ReadRelative(el, filename, &bytes, &error)) {
      Warn(el, "a curve file cannot be read and the shape is dropped: " + error);
      return false;
    }
    usd_scene_import::CurvesData& c = shape->curves;
    c.basis = shape->type == "bsplinecurve" ? usd_scene_import::CurvesData::Basis::kBspline
                                            : usd_scene_import::CurvesData::Basis::kLinear;
    int open = 0;  // points of the curve being read
    auto close = [&]() {
      if (open > 0) c.vertex_counts.push_back(open);
      open = 0;
    };
    size_t start = 0;
    while (start <= bytes.size()) {
      size_t end = bytes.find('\n', start);
      if (end == std::string::npos) end = bytes.size();
      std::string_view line(bytes.data() + start, end - start);
      start = end + 1;
      while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
        line.remove_suffix(1);
      size_t lead = 0;
      while (lead < line.size() && std::isspace(static_cast<unsigned char>(line[lead]))) ++lead;
      line.remove_prefix(lead);
      if (line.empty()) {
        close();
        continue;
      }
      if (line.front() == '#') continue;
      double v[4];
      int n = 0;
      while (!line.empty()) {
        double number = 0;
        size_t used = 0;
        if (n == 4 || !usd_scene_import::ParseCNumber(line, &number, &used) || used == 0) {
          n = -1;
          break;
        }
        v[n++] = number;
        line.remove_prefix(used);
        while (!line.empty() && (std::isspace(static_cast<unsigned char>(line.front())) ||
                                 line.front() == ','))
          line.remove_prefix(1);
      }
      if (n != 4) {
        Warn(el, "a line of the curve file is not four numbers (x y z radius) and the shape is "
                 "dropped");
        return false;
      }
      if (!(v[3] >= 0)) {
        Warn(el, "a curve radius is negative or not a number and the shape is dropped");
        return false;
      }
      c.points.push_back({static_cast<float>(v[0]), static_cast<float>(v[1]),
                          static_cast<float>(v[2])});
      c.widths.push_back(static_cast<float>(2 * v[3]));
      ++open;
    }
    close();
    std::string why;
    if (!usd_scene_import::ValidateCurves(c, &why)) {
      Warn(el, "the curve file cannot be used and the shape is dropped: " + why +
                   (shape->type == "bsplinecurve" ? " (a B-spline needs 4 points per curve)"
                                                  : " (a linear curve needs 2 points per curve)"));
      return false;
    }
    // The radii do not change with to_world. A similarity keeps the transform
    // on the prim with the widths divided by its scale; any other transform
    // is baked into the points so the widths stay as written.
    const Mat4& m = shape->local;
    if (IsSimilarity(m)) {
      const double scale = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
      if (scale > 0 && scale != 1)
        for (float& w : c.widths) w = static_cast<float>(w / scale);
    } else {
      for (auto& p : c.points) {
        const Vec3 q = usd_scene_import::TransformPoint(m, {p[0], p[1], p[2]});
        p = {static_cast<float>(q[0]), static_cast<float>(q[1]), static_cast<float>(q[2])};
      }
      shape->local = Mat4Identity();
    }
    return true;
  }

  // ---- media

  // The medium a shape names as `which` ("interior", "exterior"): a nested
  // <medium name="..."> or a named <ref>.
  const Element* MediumOf(const Element& el, const char* which) const {
    for (const Element& c : el.children)
      if (c.tag == "medium" && c.name == which) return &c;
    const Value* v = FindProp(el, which);
    if (v && v->kind == Value::Kind::kRef) {
      auto it = by_id.find(v->text);
      if (it != by_id.end() && it->second->tag == "medium") return it->second;
    }
    return nullptr;
  }

  // ---- shapes

  static void FlipNormals(MeshData* mesh) {
    for (auto& n : mesh->normals) n = {-n[0], -n[1], -n[2]};
  }

  WarnFn Warner() {
    return {[this](const Element& e, const std::string& m) { Warn(e, m); },
            [this](const Element& e, const std::string& m) { Note(e, m); }};
  }

  // The area emitter of a shape. Other emitter types are not allowed on
  // shapes, and Mitsuba does not instance emitters.
  void ReadShapeEmitters(const Element& el, bool in_group, ShapeDesc* s) {
    // The emitters written inside the shape, then those it refers to by id (an area emitter
    // defined once at the top of the file and shared by its shapes).
    std::vector<const Element*> emitters;
    for (const Element& c : el.children)
      if (c.tag == "emitter") emitters.push_back(&c);
    for (const Element* r : Referenced(el))
      if (r->tag == "emitter") emitters.push_back(r);
    for (const Element* emitter : emitters) {
      const Element& c = *emitter;
      if (c.type != "area") {
        Warn(c, "an emitter other than \"area\" on a shape is not valid and is dropped");
      } else if (in_group || el.type == "instance" || el.type == "shapegroup") {
        Warn(c, "an area emitter on an instanced shape or an instance is not supported (Mitsuba "
                "does not instance emitters) and is dropped");
      } else if (s->emissive) {
        Warn(c, "a shape has more than one emitter; the first is used");
      } else {
        // A textured radiance: the texture becomes the emission colour.
        bool textured = false;
        usd_scene_import::TexturePtr tex = materials->ReadColorTexture(c, "radiance", &textured);
        if (tex) {
          s->emissive = true;
          s->emission_texture = std::move(tex);
          continue;
        }
        if (textured) {
          Warn(c, "an area emitter whose radiance texture cannot be read is dropped");
          continue;
        }
        usd_scene_import::Vec3 radiance{};
        if (!ReadAreaRadiance(c, Warner(), &radiance)) continue;
        if (!(radiance[0] + radiance[1] + radiance[2] > 0)) continue;  // black: no emission
        s->emissive = true;
        s->emission = radiance;
      }
    }
  }

  bool BuildShape(const Element& el, bool in_group, ShapeDesc* s) {
    s->id = el.id;
    s->type = el.type;
    s->line = el.line;
    s->flip_normals = Bool(el, "flip_normals", false);
    if (el.type != "instance" && el.type != "shapegroup") {
      const Element* interior = MediumOf(el, "interior");
      const MaterialBinding binding = materials->ForShape(el, interior);
      s->material = binding.material;
      s->double_sided = binding.double_sided;
      if (binding.interior_applied) used_media.insert(interior);
      if (const Element* exterior = MediumOf(el, "exterior"))
        Warn(*exterior, "an exterior medium is not imported (only interior media of dielectrics "
                        "are)");
    }
    ReadShapeEmitters(el, in_group, s);
    const Mat4 to_world = ToWorld(el);
    s->local = to_world;
    const std::string& t = el.type;
    if (t == "obj" || t == "ply" || t == "serialized") {
      if (!LoadMeshFile(el, s)) return false;
    } else if (t == "rectangle") {
      s->mesh = MakeRectangleMesh();
    } else if (t == "disk") {
      s->mesh = MakeDiskMesh();
    } else if (t == "cube") {
      // A UsdGeomCube has no texture coordinates: a cube whose material reads
      // them is authored as Mitsuba's cube mesh instead.
      if (materials->UsesTexcoords(s->material) || TextureUsesTexcoords(s->emission_texture))
        s->mesh = MakeCubeMesh();
      else
        s->kind = ShapeDesc::Kind::kCube;
    } else if (t == "sphere") {
      const Vec3 center = Point(el, "center", {0, 0, 0});
      const double radius = Number(el, "radius", 1.0);
      if (!(radius > 0) || !std::isfinite(radius)) {
        Warn(el, "a sphere with a radius that is not positive is dropped");
        return false;
      }
      // A UsdGeomSphere has no texture coordinates either: a sphere whose
      // material reads them is a mesh with Mitsuba's sphere uv.
      s->mirror_turns_normals = true;
      const bool textured =
          materials->UsesTexcoords(s->material) || TextureUsesTexcoords(s->emission_texture);
      if (textured && IsSimilarity(to_world)) {
        s->mesh = MakeSphereMesh(center, radius, true);
      } else if (IsSimilarity(to_world)) {
        s->kind = ShapeDesc::Kind::kSphere;
        s->radius = radius;
        s->local = Mat4Multiply(to_world,
                                usd_scene_import::TranslateMatrix(center[0], center[1], center[2]));
      } else {
        Note(el, "a sphere with a non-uniform scale or shear in to_world cannot be a USD sphere; "
                 "it is authored as a tessellated mesh");
        s->mesh = MakeSphereMesh(center, radius, textured);
      }
    } else if (t == "cylinder") {
      const double radius = Number(el, "radius", 1.0);
      if (!MakeCylinderMesh(Point(el, "p0", {0, 0, 0}), Point(el, "p1", {0, 0, 1}), radius,
                            &s->mesh)) {
        Warn(el, "a cylinder with no length or a radius that is not positive is dropped");
        return false;
      }
    } else if (t == "bsplinecurve" || t == "linearcurve") {
      s->kind = ShapeDesc::Kind::kCurves;
      if (!LoadCurves(el, s)) return false;
    } else if (t == "instance") {
      if (in_group) {
        Warn(el, "an \"instance\" inside a shapegroup is not allowed and is dropped");
        return false;
      }
      int group = -1;
      for (const Element* r : Referenced(el)) {
        auto it = group_index.find(r);
        if (it != group_index.end()) group = it->second;
      }
      if (group < 0) {
        Warn(el, "an \"instance\" does not refer to a shapegroup and is dropped");
        return false;
      }
      s->kind = ShapeDesc::Kind::kInstance;
      s->group = group;
      return true;
    } else {
      Warn(el, Quoted(KnownShapeTypes(), t) + " shape type is not supported and is dropped");
      return false;
    }
    if (s->kind == ShapeDesc::Kind::kMesh && s->flip_normals) FlipNormals(&s->mesh);
    return true;
  }

  // The shapes `el` stands for: itself, or the children of a `merge`, which
  // Mitsuba only combines into fewer meshes for speed; each child keeps its
  // own transform, bsdf and emitter, so importing the children as they are
  // renders the same.
  void BuildShapes(const Element& el, bool in_group, std::vector<ShapeDesc>* out, int depth = 0) {
    if (el.type != "merge") {
      ShapeDesc s;
      if (BuildShape(el, in_group, &s)) out->push_back(std::move(s));
      return;
    }
    if (depth > 16) {
      Warn(el, "merge shapes are nested too deeply and the inner one is dropped");
      return;
    }
    for (const Element& c : el.children) {
      if (c.tag != "shape") {
        Warn(c, "a merge shape holds only shapes; another element in it is dropped");
        continue;
      }
      if (c.type == "shapegroup" || c.type == "instance") {
        Warn(c, "a shapegroup or instance inside a merge shape is not supported and is dropped");
        continue;
      }
      BuildShapes(c, in_group, out, depth + 1);
    }
    for (const auto& kv : el.props)
      if (kv.first != "id")
        Warn(el, "a merge shape takes no properties; they are ignored");
  }

  // Sets the normal and bump maps of the shapes' materials for the st of each
  // shape. Mitsuba applies an instance's transform to the tangents too; a
  // group's shapes take the mean scale and the more frequent side of its
  // instances.
  void FitNormalMaps() {
    auto fit = [&](ShapeDesc* s, double scale, bool mirrored) {
      if (s->kind != ShapeDesc::Kind::kMesh || !materials->HasNormalMaps(s->material)) return;
      UvFrame frame = MeasureUvFrame(s->mesh, s->local, s->mirror_turns_normals);
      // A disk's dp/dv is proportional to the radius; the triangles of its fan
      // have the rim's everywhere.
      if (s->type == "disk") frame.stretch_t *= kDiskMeanRadius;
      frame.stretch_s *= scale;
      frame.stretch_t *= scale;
      if (mirrored) frame.reversed = !frame.reversed;
      const bool normal_map = materials->HasNormalMap(s->material);
      s->material = materials->ForUvFrame(s->material, frame);
      if (normal_map && frame.valid && frame.mirrored_share > 0.05)
        AddWarning(problems, s->line,
                   "part of the mesh has mirrored texture coordinates; its normal map's green axis "
                   "is reversed there");
    };
    struct Instances {
      double log_scale = 0, min_scale = 0, max_scale = 0;
      int count = 0, mirrored = 0;
    };
    std::vector<Instances> placed(scene->groups.size());
    for (ShapeDesc& s : scene->shapes) {
      if (s.kind != ShapeDesc::Kind::kInstance) {
        fit(&s, 1, false);
        continue;
      }
      const double det = usd_scene_import::Mat3Determinant(s.local);
      if (det == 0 || !std::isfinite(det)) continue;
      Instances& i = placed[static_cast<size_t>(s.group)];
      const double scale = std::cbrt(std::fabs(det));
      i.log_scale += std::log(scale);
      i.min_scale = i.count ? std::min(i.min_scale, scale) : scale;
      i.max_scale = std::max(i.max_scale, scale);
      i.mirrored += det < 0;
      ++i.count;
    }
    for (size_t g = 0; g < scene->groups.size(); ++g) {
      const Instances& i = placed[g];
      const bool mapped = std::any_of(
          scene->groups[g].shapes.begin(), scene->groups[g].shapes.end(),
          [&](const ShapeDesc& s) { return materials->HasNormalMaps(s.material); });
      if (mapped && ((i.mirrored > 0 && i.mirrored < i.count) || i.max_scale > 2 * i.min_scale))
        AddWarning(problems, scene->groups[g].line,
                   "a shapegroup with a normal or bump map has instances of different scales or "
                   "only some mirrored ones; its maps fit their mean scale and the more frequent "
                   "side");
      for (ShapeDesc& s : scene->groups[g].shapes)
        fit(&s, i.count ? std::exp(i.log_scale / i.count) : 1.0, 2 * i.mirrored > i.count);
    }
  }

  // ---- sensors

  bool BuildSensor(const Element& el, SensorDesc* s) {
    s->id = el.id;
    s->type = el.type;
    s->line = el.line;
    for (const Element& c : el.children) {
      if (c.tag != "film") continue;
      const double w = Number(c, "width", 768), h = Number(c, "height", 576);
      if (w >= 1 && h >= 1 && w <= 65536 && h <= 65536) {
        s->width = static_cast<int>(w);
        s->height = static_cast<int>(h);
      } else {
        Warn(c, "the film size is not valid and the default is used");
      }
    }
    const double aspect = static_cast<double>(s->width) / s->height;
    const Mat4 to_world = ToWorld(el);
    if (usd_scene_import::Mat3Determinant(to_world) < 0)
      Warn(el, "the sensor's to_world mirrors the image; the camera is authored unmirrored");
    s->local = usd_scene_import::MitsubaCameraToUsd(to_world);
    s->near_clip = Number(el, "near_clip", 0.01);
    s->far_clip = Number(el, "far_clip", 10000);
    if (!(s->near_clip > 0) || !(s->far_clip > s->near_clip)) {
      Warn(el, "the clipping range is not valid and the default is used");
      s->near_clip = 0.01;
      s->far_clip = 10000;
    }
    if (FindProp(el, "principal_point_offset_x") || FindProp(el, "principal_point_offset_y"))
      Warn(el, "the principal point offset is not imported");
    if (el.type == "orthographic") {
      // Mitsuba's orthographic camera sees x in [-1, 1] and y in
      // [-1 / aspect, 1 / aspect] of its local frame; to_world scales that
      // window. Its rays start at z = near_clip of the local frame (so
      // near_clip is scaled by to_world's z scale) and run far_clip -
      // near_clip further.
      auto length = [&](int column) {
        return std::sqrt(to_world[column * 4] * to_world[column * 4] +
                         to_world[column * 4 + 1] * to_world[column * 4 + 1] +
                         to_world[column * 4 + 2] * to_world[column * 4 + 2]);
      };
      const double sx = length(0), sy = length(1), sz = length(2);
      s->orthographic = true;
      s->lens = usd_scene_import::OrthographicLens(2 * sx, 2 * sy / aspect);
      if (std::fabs(sx - sy) > 1e-6 * std::max(sx, sy))
        Warn(el, "the orthographic window's aspect ratio is not the film's (to_world scales x "
                 "and y differently); hosts that conform the aperture to the image stretch or "
                 "crop it");
      const double near = s->near_clip * sz;
      s->far_clip = near + (s->far_clip - s->near_clip);
      s->near_clip = near;
      for (const char* ignored : {"fov", "focal_length", "fov_axis"})
        if (FindProp(el, ignored))
          Warn(el, "fov, fov_axis and focal_length are not used by an orthographic sensor");
      return true;
    }

    // The field of view: fov spans fov_axis; otherwise a 35 mm equivalent
    // focal length (default 50 mm) sets the field of view of the film diagonal.
    const bool has_fov = FindProp(el, "fov") != nullptr;
    if (has_fov && FindProp(el, "focal_length"))
      Warn(el, "both fov and focal_length are given; fov is used");
    if (has_fov) {
      double fov = Number(el, "fov", 90);
      if (!(fov > 0 && fov < 180)) {
        Warn(el, "fov is not between 0 and 180 degrees; 90 is used");
        fov = 90;
      }
      std::string axis = String(el, "fov_axis");
      for (char& ch : axis) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      usd_scene_import::FovAxis a = usd_scene_import::FovAxis::kX;
      if (axis == "y") a = usd_scene_import::FovAxis::kY;
      else if (axis == "diagonal") a = usd_scene_import::FovAxis::kDiagonal;
      else if (axis == "smaller") a = usd_scene_import::FovAxis::kSmaller;
      else if (axis == "larger") a = usd_scene_import::FovAxis::kLarger;
      else if (!axis.empty() && axis != "x")
        Warn(el, "fov_axis is not one of x, y, diagonal, smaller, larger; x is used");
      s->lens = usd_scene_import::LensForFov(fov, aspect, a);
    } else {
      double f = 50;
      const Value* v = FindProp(el, "focal_length");
      if (v) {
        std::string text = v->kind == Value::Kind::kString ? v->text : std::string();
        if (v->kind == Value::Kind::kFloat || v->kind == Value::Kind::kInteger) {
          f = v->number;
        } else {
          // "50mm" or "50".
          size_t used = 0;
          double parsed = 0;
          if (usd_scene_import::ParseCNumber(text, &parsed, &used) && parsed > 0) f = parsed;
          else Warn(el, "focal_length cannot be read; 50 mm is used");
        }
      }
      s->lens = usd_scene_import::LensForFov(usd_scene_import::FovFromFocalLength35mm(f), aspect,
                                             usd_scene_import::FovAxis::kDiagonal);
    }
    if (el.type == "thinlens") {
      s->aperture_radius = std::max(0.0, Number(el, "aperture_radius", 0));
      s->focus_distance = std::max(0.0, Number(el, "focus_distance", 0));
    }
    return true;
  }

  // ---- the walk

  struct Count {
    int n = 0;
    int line = 0;
  };

  void CountTags(const Element& el, std::map<std::string, Count>* counts) {
    for (const Element& c : el.children) {
      if (used_media.count(&c)) continue;  // imported, with its phase function
      Count& k = (*counts)[c.tag];
      if (k.n++ == 0) k.line = c.line;
      CountTags(c, counts);
    }
  }

  void ReportNotImported() {
    std::map<std::string, Count> counts;
    CountTags(tree.root, &counts);
    struct Note {
      const char* tag;
      const char* text;
    };
    static const Note notes[] = {
        {"medium", "not imported (only homogeneous media inside a dielectric are)"},
        {"phase", "not imported (only those of imported media are)"},
        {"volume", "not imported (volume data is not supported)"},
        {"integrator",
         "not imported (only max_depth is carried over, as a renderer hint; the integrator type "
         "and its other settings are not imported)"},
        {"sampler", "not imported (render settings are not read)"},
        {"rfilter", "not imported (render settings are not read)"},
    };
    for (const Note& note : notes) {
      auto it = counts.find(note.tag);
      if (it == counts.end()) continue;
      AddWarning(problems, it->second.line,
                 std::to_string(it->second.n) + " <" + note.tag + "> element" +
                     (it->second.n == 1 ? " is " : "s are ") + note.text);
    }
  }

  void Run() {
    CollectIds(tree.root);
    if (failed) return;
    materials = std::make_unique<MaterialReader>(tree, by_id, problems);
    CollectShapeEmitters(tree.root);
    // Groups first, so an instance can refer to one defined later.
    for (const Element& el : tree.root.children) {
      if (el.tag != "shape" || el.type != "shapegroup") continue;
      GroupDesc g;
      g.id = el.id;
      g.line = el.line;
      for (const Element& c : el.children) {
        if (c.tag != "shape") continue;
        if (c.type == "shapegroup") {
          Warn(c, "a shapegroup inside a shapegroup is not allowed and is dropped");
          continue;
        }
        BuildShapes(c, true, &g.shapes);
      }
      group_index[&el] = static_cast<int>(scene->groups.size());
      scene->groups.push_back(std::move(g));
    }
    for (const Element& el : tree.root.children) {
      if (el.tag == "shape") {
        if (el.type == "shapegroup") continue;
        BuildShapes(el, false, &scene->shapes);
      } else if (el.tag == "emitter") {
        if (!el.id.empty() && shape_emitters.count(el.id)) continue;
        InterpretEmitter(el, tree, Warner(), &scene->lights);
      } else if (el.tag == "sensor") {
        if (!KnownSensorTypes().count(el.type) ||
            (el.type != "perspective" && el.type != "thinlens" && el.type != "orthographic")) {
          Warn(el, Quoted(KnownSensorTypes(), el.type) +
                       " sensor type is not supported and is dropped (only perspective, "
                       "thinlens and orthographic are)");
          continue;
        }
        SensorDesc s;
        if (BuildSensor(el, &s)) scene->sensors.push_back(std::move(s));
      } else if (el.tag == "integrator") {
        if (scene->max_depth == 0) {
          scene->max_depth = MaxDepth(el);
          if (scene->max_depth)
            usd_scene_import::AddNote(
                problems, el.line,
                "max_depth " + std::to_string(scene->max_depth) +
                    " is authored as the renderer hint prism:paths:maxDepth on the render "
                    "settings; other renderers ignore it");
        }
        if (HidesEmitters(el)) {
          scene->hide_emitters = true;
          Warn(el, "hide_emitters hides the domes from the camera "
                   "(prism:domeLightCameraVisibility on the render settings); emitting shapes "
                   "stay visible");
        }
      }
    }
    int domes = 0;
    for (const LightDesc& l : scene->lights) domes += l.kind == LightDesc::Kind::kDome;
    if (domes > 1)
      AddWarning(problems, 0,
                 "the scene has several dome lights (Mitsuba sums them); a host that uses one "
                 "dome renders only one");
    if (scene->sensors.empty()) AddWarning(problems, 0, "the scene has no supported sensor, so no camera is authored");
    FitNormalMaps();
    scene->materials = materials->TakeMaterials();
    ReportNotImported();
  }
};

}  // namespace

bool InterpretScene(const SceneTree& tree, const ParseOptions& options, SceneDescription* scene,
                    usd_scene_import::Problems* problems) {
  scene->version = tree.version;
  Interpreter in{tree, options, scene, problems, {}, {}, false, nullptr, {}, {}};
  in.Run();
  return !in.failed;
}

}  // namespace usd_mitsuba
