// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "mitsuba/tree.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <set>
#include <unordered_map>

#include <pugixml.hpp>

#include "usd_scene_import/io/number.h"

namespace usd_mitsuba {

namespace {

namespace fs = std::filesystem;
using usd_scene_import::AddError;
using usd_scene_import::AddDropped;
using usd_scene_import::AddWarning;
using usd_scene_import::Mat4;
using usd_scene_import::Vec3;

constexpr int kMaxXmlDepth = 64;
constexpr size_t kMaxIncludeBytes = size_t(1) << 28;

// The elements Mitsuba defines. Only these names are quoted in messages: a
// message names the construct, never other text from the file.
const std::set<std::string>& ObjectTags() {
  static const std::set<std::string> tags = {
      "bsdf",   "emitter", "film",    "integrator", "medium",  "phase",  "rfilter",
      "sampler", "sensor", "shape",   "texture",    "volume",  "postprocess"};
  return tags;
}

const std::set<std::string>& PropertyTags() {
  static const std::set<std::string> tags = {"float",  "integer", "boolean", "string",
                                             "rgb",    "srgb",    "spectrum", "blackbody",
                                             "point",  "vector",  "transform", "ref"};
  return tags;
}

const std::set<std::string>& KnownOtherTags() {
  static const std::set<std::string> tags = {"default", "include", "alias",  "animation",
                                             "import",  "path",    "scene"};
  return tags;
}

bool IsKnownTag(const std::string& tag) {
  return ObjectTags().count(tag) || PropertyTags().count(tag) || KnownOtherTags().count(tag);
}

std::string TagText(const std::string& tag) {
  return IsKnownTag(tag) ? "<" + tag + ">" : "an unrecognised element";
}

bool IsLowerAscii(char c) { return c >= 'a' && c <= 'z'; }
bool IsUpperAscii(char c) { return c >= 'A' && c <= 'Z'; }

std::string Trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

bool IEquals(const std::string& a, const char* b) {
  const size_t n = std::char_traits<char>::length(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != b[i]) return false;
  return true;
}

// The whole text is one number.
bool ParseDouble(const std::string& text, double* out) {
  size_t used = 0;
  if (!usd_scene_import::ParseCNumber(text, out, &used)) return false;
  while (used < text.size() && std::isspace(static_cast<unsigned char>(text[used]))) ++used;
  return used == text.size() && std::isfinite(*out);
}

bool ParseInteger(const std::string& text, double* out) {
  const std::string t = Trim(text);
  if (t.empty()) return false;
  size_t i = 0;
  if (t[0] == '-' || t[0] == '+') ++i;
  if (i >= t.size()) return false;
  for (size_t j = i; j < t.size(); ++j)
    if (t[j] < '0' || t[j] > '9') return false;
  size_t used = 0;
  return usd_scene_import::ParseCNumber(t, out, &used);
}

// Splits on whitespace and commas, as Mitsuba's tokenizer does.
std::vector<std::string> Tokens(const std::string& text) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : text) {
    if (std::isspace(static_cast<unsigned char>(c)) || c == ',') {
      if (!cur.empty()) out.push_back(cur), cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

bool ParseNumbers(const std::string& text, std::vector<double>* out) {
  out->clear();
  for (const std::string& t : Tokens(text)) {
    double v;
    if (!ParseDouble(t, &v)) return false;
    out->push_back(v);
  }
  return true;
}

// Mitsuba's coordinate_system: a unit vector perpendicular to `n`, used as the
// up vector of a lookat that has none.
Vec3 PerpendicularTo(Vec3 n) {
  const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
  if (len > 0)
    for (double& c : n) c /= len;
  const double sign = n[2] < 0 ? -1.0 : 1.0;
  const double a = -1.0 / (sign + n[2]);
  const double b = n[0] * n[1] * a;
  return {sign * n[0] * n[0] * a + 1.0, sign * b, -sign * n[0]};
}

struct Param {
  std::string name;
  std::string value;
};

struct FileState {
  int index = 0;
  int major = 3;
};

struct Context {
  const ParseOptions* options = nullptr;
  usd_scene_import::Problems* problems = nullptr;
  SceneTree* tree = nullptr;
  std::vector<Param> params;                     // longest name first
  // The same by name, the name lengths, and whether a value contains a '$'.
  std::unordered_map<std::string, std::string> param_values;
  std::set<size_t, std::greater<size_t>> param_lengths;
  bool param_value_has_dollar = false;
  std::vector<std::vector<size_t>> newlines;     // per file, offsets of '\n'
  std::vector<std::string> include_stack;        // normalised paths being read
  std::vector<std::string> search_dirs;          // from <path> elements, for every file
  int include_count = 0;
  bool failed = false;
};

int LineOf(const Context& ctx, int file, ptrdiff_t offset) {
  if (file < 0 || file >= static_cast<int>(ctx.newlines.size()) || offset < 0) return 0;
  const std::vector<size_t>& nl = ctx.newlines[file];
  return 1 + static_cast<int>(std::lower_bound(nl.begin(), nl.end(), static_cast<size_t>(offset)) -
                              nl.begin());
}

std::string Where(const Context& ctx, int file) {
  (void)ctx;
  return file == 0 ? std::string() : "(in an included file) ";
}

void Fail(Context& ctx, int file, int line, const std::string& message) {
  ctx.failed = true;
  AddError(ctx.problems, line, Where(ctx, file) + message);
}

void Warn(Context& ctx, int file, int line, const std::string& message) {
  AddDropped(ctx.problems, line, Where(ctx, file) + message);
}

void AddParam(Context& ctx, const std::string& name, const std::string& value) {
  if (!ctx.param_values.emplace(name, value).second) return;  // the first definition wins
  ctx.param_lengths.insert(name.size());
  if (value.find('$') != std::string::npos) ctx.param_value_has_dollar = true;
  Param p{name, value};
  const auto pos = std::upper_bound(
      ctx.params.begin(), ctx.params.end(), name.size(),
      [](size_t size, const Param& q) { return q.name.size() < size; });
  ctx.params.insert(pos, std::move(p));
}

// $name substitution, longest names first so $resx is not $res followed by
// "x". A backslash before the dollar sign escapes it.
std::string Substitute(Context& ctx, int file, int line, std::string value) {
  if (value.find('$') == std::string::npos) return value;
  // Looked up by name, one length after the other, unless a replacement could make a reference of its own
  // (a '$' in a value, or two in a row in the text): then the names are tried in order, one by one.
  const bool by_name = !ctx.param_value_has_dollar && value.find("$$") == std::string::npos;
  if (by_name) {
    for (const size_t length : ctx.param_lengths) {
      for (size_t pos = 0; (pos = value.find('$', pos)) != std::string::npos;) {
        const auto found = pos + 1 + length <= value.size()
                               ? ctx.param_values.find(value.substr(pos + 1, length))
                               : ctx.param_values.end();
        if (found == ctx.param_values.end() || (pos > 0 && value[pos - 1] == '\\')) {
          ++pos;
        } else {
          value.replace(pos, length + 1, found->second);
          pos += found->second.size();
        }
      }
    }
  }
  for (const Param& p : ctx.params) {
    if (by_name) break;
    const std::string key = "$" + p.name;
    size_t pos = 0;
    while ((pos = value.find(key, pos)) != std::string::npos) {
      if (pos > 0 && value[pos - 1] == '\\') {
        pos += key.size();
      } else {
        value.replace(pos, key.size(), p.value);
        pos += p.value.size();
      }
    }
  }
  bool unresolved = false;
  for (size_t pos = 0; (pos = value.find('$', pos)) != std::string::npos; ++pos)
    if (pos == 0 || value[pos - 1] != '\\') unresolved = true;
  if (unresolved)
    Warn(ctx, file, line, "a $name reference has no <default> value and is left as written");
  for (size_t pos = 0; (pos = value.find("\\$", pos)) != std::string::npos; ++pos)
    value.erase(pos, 1);
  return value;
}

class Attributes {
 public:
  Attributes(Context& ctx, const pugi::xml_node& node, int file, int line) {
    for (const pugi::xml_attribute& a : node.attributes())
      map_[a.name()] = Substitute(ctx, file, line, a.value());
  }
  bool Has(const char* name) const { return map_.count(name) > 0; }
  std::string Get(const char* name) const {
    auto it = map_.find(name);
    return it == map_.end() ? std::string() : it->second;
  }

 private:
  std::map<std::string, std::string> map_;
};

// One of x/y/z attributes or `value` (one number for all three, or three).
bool XyzOf(const Attributes& a, double fallback, Vec3* out) {
  if (a.Has("value")) {
    std::vector<double> v;
    if (!ParseNumbers(a.Get("value"), &v)) return false;
    if (v.size() == 1) {
      *out = {v[0], v[0], v[0]};
      return true;
    }
    if (v.size() == 3) {
      *out = {v[0], v[1], v[2]};
      return true;
    }
    return false;
  }
  const char* names[3] = {"x", "y", "z"};
  for (int i = 0; i < 3; ++i) {
    (*out)[i] = fallback;
    if (a.Has(names[i]) && !ParseDouble(a.Get(names[i]), &(*out)[i])) return false;
  }
  return true;
}

// Mitsuba 2 and 3 apply Rodrigues' formula to the axis as written, without
// normalising it: an axis that is not unit length also scales and shears, and
// the shape is placed where Mitsuba places it. Mitsuba 0.6 normalised the axis.
Mat4 RawAxisRotateMatrix(double degrees, const Vec3& a) {
  const double x = a[0], y = a[1], z = a[2];
  const double t = degrees * std::acos(-1.0) / 180.0;
  const double s = std::sin(t), c = std::cos(t), k = 1 - c;
  return {c + k * x * x,     k * x * y + z * s, k * x * z - y * s, 0,
          k * x * y - z * s, c + k * y * y,     k * y * z + x * s, 0,
          k * x * z + y * s, k * y * z - x * s, c + k * z * z,     0,
          0,                 0,                 0,                 1};
}

// `uv_matrix`: a 9 number <matrix> is a 3x3 texture coordinate matrix, whose
// translation is in its last column; it is read as rows and columns 0, 1 and 3
// of a 4x4 matrix, as Mitsuba does.
bool ParseTransform(Context& ctx, const pugi::xml_node& node, int file, bool legacy, bool uv_matrix,
                    Mat4* out) {
  Mat4 m = usd_scene_import::Mat4Identity();
  for (const pugi::xml_node& op : node.children()) {
    if (op.type() != pugi::node_element) continue;
    const int line = LineOf(ctx, file, op.offset_debug());
    const Attributes a(ctx, op, file, line);
    std::string tag = op.name();
    if (legacy && tag == "lookAt") tag = "lookat";
    Mat4 t = usd_scene_import::Mat4Identity();
    Vec3 v{0, 0, 0};
    if (tag == "translate") {
      if (!XyzOf(a, 0, &v)) {
        Fail(ctx, file, line, "<translate> has a malformed value");
        return false;
      }
      t = usd_scene_import::TranslateMatrix(v[0], v[1], v[2]);
    } else if (tag == "scale") {
      if (!XyzOf(a, 1, &v)) {
        Fail(ctx, file, line, "<scale> has a malformed value");
        return false;
      }
      t = usd_scene_import::ScaleMatrix(v[0], v[1], v[2]);
    } else if (tag == "rotate") {
      double angle = 0;
      if (!XyzOf(a, 0, &v) || !ParseDouble(a.Get("angle"), &angle)) {
        Fail(ctx, file, line, "<rotate> has a malformed axis or angle");
        return false;
      }
      if (v[0] == 0 && v[1] == 0 && v[2] == 0) {
        Fail(ctx, file, line, "<rotate> has a zero axis");
        return false;
      }
      t = legacy ? usd_scene_import::RotateMatrix(angle, v[0], v[1], v[2]) : RawAxisRotateMatrix(angle, v);
    } else if (tag == "lookat") {
      std::vector<double> o, g, u;
      if (!ParseNumbers(a.Get("origin"), &o) || o.size() != 3 ||
          !ParseNumbers(a.Get("target"), &g) || g.size() != 3 ||
          (a.Has("up") && (!ParseNumbers(a.Get("up"), &u) || u.size() != 3))) {
        Fail(ctx, file, line, "<lookat> needs origin and target (and an optional up) of 3 numbers");
        return false;
      }
      const Vec3 origin{o[0], o[1], o[2]}, target{g[0], g[1], g[2]};
      Vec3 up{0, 0, 0};
      if (u.size() == 3) up = {u[0], u[1], u[2]};
      if (up[0] == 0 && up[1] == 0 && up[2] == 0)
        up = PerpendicularTo({target[0] - origin[0], target[1] - origin[1], target[2] - origin[2]});
      if (!usd_scene_import::MitsubaLookAt(origin, target, &up, &t)) {
        Fail(ctx, file, line, "<lookat> has the same origin and target");
        return false;
      }
    } else if (tag == "matrix") {
      std::vector<double> e;
      if (!ParseNumbers(a.Get("value"), &e) || (e.size() != 16 && e.size() != 9)) {
        Fail(ctx, file, line, "<matrix> needs 9 or 16 numbers");
        return false;
      }
      const int n = e.size() == 16 ? 4 : 3;
      // Row-major in the file; Mat4 is column-major.
      for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c) {
          const int rr = uv_matrix && n == 3 && r == 2 ? 3 : r;
          const int cc = uv_matrix && n == 3 && c == 2 ? 3 : c;
          t[cc * 4 + rr] = e[r * n + c];
        }
    } else {
      Fail(ctx, file, line, "an unexpected element inside <transform>");
      return false;
    }
    // Each operation applies after the ones before it.
    m = usd_scene_import::Mat4Multiply(t, m);
  }
  *out = m;
  return true;
}

// The upgrade of version 0.x files to the 3.0 conventions, after the children
// of `el` are read. camelCase names were already renamed.
void UpgradeElement(Element* el) {
  // The diffuse bsdf's `diffuse_reflectance` became `reflectance`.
  if (el->type == "diffuse") {
    auto it = el->props.find("diffuse_reflectance");
    if (it != el->props.end() && el->props.find("reflectance") == el->props.end()) {
      Value v = it->second;
      el->props.erase(it);
      el->props["reflectance"] = std::move(v);
    }
  }
  // uoffset/voffset/uscale/vscale became one `to_uv` transform, scale after
  // translate.
  static const char* keys[4] = {"uoffset", "voffset", "uscale", "vscale"};
  bool any = false;
  double val[4] = {0, 0, 1, 1};
  int line = 0;
  for (int i = 0; i < 4; ++i) {
    auto it = el->props.find(keys[i]);
    if (it == el->props.end()) continue;
    any = true;
    line = it->second.line;
    val[i] = it->second.number;
    el->props.erase(it);
  }
  if (any) {
    Value v;
    v.kind = Value::Kind::kTransform;
    v.line = line;
    v.matrix = usd_scene_import::Mat4Multiply(usd_scene_import::ScaleMatrix(val[2], val[3], 1),
                                              usd_scene_import::TranslateMatrix(val[0], val[1], 0));
    el->props["to_uv"] = std::move(v);
  }
}

bool ParseNode(Context& ctx, const pugi::xml_node& node, Element* parent, const FileState& file,
               int depth);

bool ParseRoot(Context& ctx, std::string_view bytes, const std::string& path, Element* parent,
               int depth, const std::vector<std::string>& parent_dirs, bool is_root_file);

std::vector<std::string> DirsOf(const std::string& path, const std::vector<std::string>& more) {
  std::vector<std::string> dirs;
  dirs.push_back(fs::u8path(path).parent_path().u8string());
  for (const std::string& d : more)
    if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(d);
  return dirs;
}

std::string JoinPath(const std::string& dir, const std::string& name) {
  return (fs::u8path(dir) / fs::u8path(name)).lexically_normal().u8string();
}

bool ParseInclude(Context& ctx, const pugi::xml_node& node, Element* parent, const FileState& file,
                  int line, int depth) {
  const Attributes a(ctx, node, file.index, line);
  const std::string name = a.Get("filename");
  if (name.empty()) {
    Fail(ctx, file.index, line, "<include> has no filename");
    return false;
  }
  if (static_cast<int>(ctx.include_stack.size()) >= ctx.options->max_include_depth) {
    Fail(ctx, file.index, line, "<include> nesting is too deep");
    return false;
  }
  if (++ctx.include_count > ctx.options->max_includes) {
    Fail(ctx, file.index, line, "the scene has too many <include> elements");
    return false;
  }
  if (!ctx.options->reader || ctx.options->source_path.empty()) {
    Fail(ctx, file.index, line, "<include> needs a file location and none is known");
    return false;
  }
  const std::vector<std::string>& dirs = ctx.tree->file_dirs[file.index];
  std::string bytes, error, path, last_error;
  bool ok = false;
  for (const std::string& dir : dirs) {
    path = JoinPath(dir, name);
    if (ctx.options->reader(path, kMaxIncludeBytes, &bytes, &error)) {
      ok = true;
      break;
    }
    last_error = error;
  }
  if (!ok) {
    Fail(ctx, file.index, line, "<include> cannot be read: " + last_error);
    return false;
  }
  if (std::find(ctx.include_stack.begin(), ctx.include_stack.end(), path) !=
      ctx.include_stack.end()) {
    Fail(ctx, file.index, line, "<include> files include each other in a cycle");
    return false;
  }
  ctx.include_stack.push_back(path);
  const bool result = ParseRoot(ctx, bytes, path, parent, depth + 1, dirs, false);
  ctx.include_stack.pop_back();
  return result;
}

// Reads a property element into `parent->props`.
void ParseProperty(Context& ctx, const pugi::xml_node& node, const std::string& tag,
                   Element* parent, const FileState& file, int line) {
  const Attributes a(ctx, node, file.index, line);
  std::string name = a.Get("name");
  if (name.empty() && tag != "ref") {
    Fail(ctx, file.index, line, "a " + TagText(tag) + " property has no name");
    return;
  }
  if (file.major < 2) name = MitsubaSnakeCase(name);
  Value v;
  v.line = line;
  const std::string value = a.Get("value");
  // A value that cannot be read refuses the file, as it does in Mitsuba, unless
  // nothing reads it: a property of a sampler or a film filter, or of an
  // integrator other than its max_depth, is dropped with a warning instead.
  const bool read = !parent || (parent->tag != "sampler" && parent->tag != "rfilter" &&
                                (parent->tag != "integrator" || name == "max_depth"));
  auto bad = [&](const char* what) {
    const std::string message = std::string("a ") + TagText(tag) + " property has " + what;
    if (read) Fail(ctx, file.index, line, message);
    else
      AddWarning(ctx.problems, line, Where(ctx, file.index) + message + " and is dropped (its <" +
                                         parent->tag + "> is not imported)");
  };
  if (tag == "float") {
    v.kind = Value::Kind::kFloat;
    if (!ParseDouble(Trim(value), &v.number)) return bad("a malformed number");
  } else if (tag == "integer") {
    v.kind = Value::Kind::kInteger;
    if (!ParseInteger(value, &v.number)) return bad("a malformed integer");
  } else if (tag == "boolean") {
    v.kind = Value::Kind::kBoolean;
    const std::string t = Trim(value);
    if (IEquals(t, "true")) v.boolean = true;
    else if (IEquals(t, "false")) v.boolean = false;
    else return bad("a value that is neither true nor false");
  } else if (tag == "string") {
    v.kind = Value::Kind::kString;
    v.text = value;
  } else if (tag == "rgb" || tag == "srgb") {
    v.kind = Value::Kind::kRgb;
    v.srgb = tag == "srgb";
    std::vector<double> n;
    if (!ParseNumbers(value, &n) || (n.size() != 1 && n.size() != 3)) {
      // Kept as text (hex colours, malformed values): materials are not read here.
      v.kind = Value::Kind::kString;
      v.text = value;
    } else {
      v.vec = n.size() == 1 ? Vec3{n[0], n[0], n[0]} : Vec3{n[0], n[1], n[2]};
    }
  } else if (tag == "spectrum") {
    v.kind = Value::Kind::kSpectrum;
    v.text = a.Has("filename") ? a.Get("filename") : value;
  } else if (tag == "blackbody") {
    v.kind = Value::Kind::kBlackbody;
    ParseDouble(Trim(a.Get("temperature")), &v.number);
    // Mitsuba 0.5/0.6 blackbody spectra take a scale.
    v.vec = {1, 0, 0};
    if (a.Has("scale")) ParseDouble(Trim(a.Get("scale")), &v.vec[0]);
  } else if (tag == "point" || tag == "vector") {
    v.kind = tag == "point" ? Value::Kind::kPoint : Value::Kind::kVector;
    if (!XyzOf(a, 0, &v.vec)) return bad("a malformed value");
  } else if (tag == "transform") {
    v.kind = Value::Kind::kTransform;
    if (!ParseTransform(ctx, node, file.index, file.major < 2, name == "to_uv", &v.matrix)) return;
  } else if (tag == "ref") {
    const std::string id = a.Get("id");
    if (id.empty()) {
      Fail(ctx, file.index, line, "a <ref> has no id");
      return;
    }
    if (name.empty()) {
      parent->refs.push_back(id);
      parent->ref_position.push_back(parent->children.size());
      return;
    }
    v.kind = Value::Kind::kRef;
    v.text = id;
  }
  parent->props[name] = std::move(v);
}

bool ParseNode(Context& ctx, const pugi::xml_node& node, Element* parent, const FileState& file,
               int depth) {
  if (ctx.failed) return false;
  if (node.type() != pugi::node_element) return true;
  const int line = LineOf(ctx, file.index, node.offset_debug());
  if (depth > kMaxXmlDepth) {
    Fail(ctx, file.index, line, "the elements are nested too deeply");
    return false;
  }
  std::string tag = node.name();
  if (file.major < 2 && tag == "lookAt") tag = "lookat";

  if (tag == "default") {
    const Attributes a(ctx, node, file.index, line);
    if (a.Get("name").empty()) {
      Fail(ctx, file.index, line, "<default> has no name");
      return false;
    }
    AddParam(ctx, a.Get("name"), a.Get("value"));
    return true;
  }
  if (tag == "include") return ParseInclude(ctx, node, parent, file, line, depth);
  if (tag == "path") {
    // Adds a folder to the search path of every file, after the folders of the
    // file itself and of its includers (Mitsuba's file resolver, relative to the file).
    const Attributes a(ctx, node, file.index, line);
    const std::string value = a.Get("value");
    if (value.empty()) {
      Fail(ctx, file.index, line, "<path> has no value");
      return false;
    }
    const std::vector<std::string>& own = ctx.tree->file_dirs[static_cast<size_t>(file.index)];
    const fs::path given = fs::u8path(value);
    const std::string dir = given.is_absolute() || own.empty()
                                ? given.lexically_normal().u8string()
                                : JoinPath(own[0], value);
    for (std::vector<std::string>& dirs : ctx.tree->file_dirs)
      if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) dirs.push_back(dir);
    ctx.search_dirs.push_back(dir);
    return true;
  }
  if (PropertyTags().count(tag)) {
    ParseProperty(ctx, node, tag, parent, file, line);
    return !ctx.failed;
  }
  if (ObjectTags().count(tag) || (tag == "spectrum")) {
    const Attributes a(ctx, node, file.index, line);
    Element el;
    el.tag = tag;
    // Mitsuba looks plugin names up regardless of case ("Rectangle", "HDRFilm").
    el.type = a.Get("type");
    for (char& c : el.type) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    el.id = a.Get("id");
    el.name = a.Get("name");
    if (file.major < 2) el.name = MitsubaSnakeCase(el.name);
    el.line = line;
    el.file = file.index;
    if (el.type.empty()) {
      Fail(ctx, file.index, line, "a " + TagText(tag) + " element has no type");
      return false;
    }
    for (const pugi::xml_node& child : node.children())
      if (!ParseNode(ctx, child, &el, file, depth + 1)) return false;
    if (file.major < 2) UpgradeElement(&el);
    parent->children.push_back(std::move(el));
    return true;
  }
  if (tag == "scene") {
    // A nested <scene> is not part of the format.
    Warn(ctx, file.index, line, "a nested <scene> element is not supported and is dropped");
    return true;
  }
  Warn(ctx, file.index, line, TagText(tag) + " is not supported and is dropped");
  return true;
}

bool ValidVersion(const std::string& v, int* major) {
  int groups = 0;
  size_t digits = 0;
  for (char c : v) {
    if (c >= '0' && c <= '9') {
      ++digits;
    } else if (c == '.' && digits > 0) {
      ++groups;
      digits = 0;
    } else {
      return false;
    }
  }
  if (digits == 0 || groups > 2) return false;
  *major = std::atoi(v.c_str());
  return true;
}

bool ParseRoot(Context& ctx, std::string_view bytes, const std::string& path, Element* parent,
               int depth, const std::vector<std::string>& parent_dirs, bool is_root_file) {
  pugi::xml_document doc;
  // Default options: no DOCTYPE or entity handling beyond the predefined
  // entities, so nothing is expanded or fetched.
  const pugi::xml_parse_result result =
      doc.load_buffer(bytes.data(), bytes.size(), pugi::parse_default, pugi::encoding_utf8);
  const int file_index = static_cast<int>(ctx.newlines.size());
  {
    std::vector<size_t> nl;
    for (size_t i = 0; i < bytes.size(); ++i)
      if (bytes[i] == '\n') nl.push_back(i);
    ctx.newlines.push_back(std::move(nl));
  }
  if (!result) {
    // pugixml descriptions are fixed texts ("Start-end tags mismatch").
    Fail(ctx, file_index, LineOf(ctx, file_index, result.offset),
         std::string("not a well-formed XML file: ") + result.description());
    return false;
  }
  const pugi::xml_node root = doc.document_element();
  if (!root) {
    Fail(ctx, file_index, 0, "the XML file has no root element");
    return false;
  }
  const std::string root_name = root.name();
  if (is_root_file && root_name != "scene") {
    Fail(ctx, file_index, 0,
         "not a Mitsuba scene: the root element is not <scene> (a Mitsuba 3 scene file has "
         "<scene version=\"...\"> at the root; this .xml file is something else)");
    return false;
  }
  const pugi::xml_attribute version = root.attribute("version");
  if (!version) {
    Fail(ctx, file_index, 0,
         is_root_file ? "not a Mitsuba scene: the <scene> element has no version attribute"
                      : "an included file has no version attribute on its root element");
    return false;
  }
  FileState file;
  file.index = file_index;
  if (!ValidVersion(version.value(), &file.major)) {
    Fail(ctx, file_index, 0,
         is_root_file ? "not a Mitsuba scene: the version attribute of <scene> is not of the form "
                        "N.N.N"
                      : "an included file has a malformed version attribute");
    return false;
  }
  ctx.tree->file_dirs.push_back(DirsOf(path, parent_dirs));
  for (const std::string& d : ctx.search_dirs) {
    std::vector<std::string>& dirs = ctx.tree->file_dirs.back();
    if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(d);
  }
  if (is_root_file) ctx.tree->version = version.value();
  if (root_name == "scene") {
    for (const pugi::xml_node& child : root.children())
      if (!ParseNode(ctx, child, parent, file, depth + 1)) return false;
    return true;
  }
  return ParseNode(ctx, root, parent, file, depth + 1);
}

}  // namespace

std::string MitsubaSnakeCase(std::string_view name) {
  std::string out;
  out.reserve(name.size() + 4);
  for (size_t i = 0; i < name.size(); ++i) {
    const char c = name[i];
    if (i > 0 && IsLowerAscii(name[i - 1]) && IsUpperAscii(c)) {
      out += '_';
      out += static_cast<char>(c - 'A' + 'a');
      while (i + 1 < name.size() && IsUpperAscii(name[i + 1])) {
        ++i;
        out += static_cast<char>(name[i] - 'A' + 'a');
      }
    } else {
      out += c;
    }
  }
  return out;
}

const Value* FindProp(const Element& element, const std::string& name) {
  auto it = element.props.find(name);
  return it == element.props.end() ? nullptr : &it->second;
}

bool ParseMitsubaTree(std::string_view bytes, const ParseOptions& options, SceneTree* tree,
                      usd_scene_import::Problems* problems) {
  Context ctx;
  ctx.options = &options;
  ctx.problems = problems;
  ctx.tree = tree;
  *tree = SceneTree();
  tree->root.tag = "scene";
  tree->root.type = "scene";
  if (!options.source_path.empty()) ctx.include_stack.push_back(JoinPath("", options.source_path));
  ParseRoot(ctx, bytes, options.source_path, &tree->root, 0, {}, true);
  return !ctx.failed;
}

}  // namespace usd_mitsuba
