// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The XML layer: root checks, <default>, <include>, ids and refs, value tags,
// transforms and the upgrade of old files.

#include <string>

#include "mitsuba/parser.h"
#include "mitsuba/tree.h"
#include "test_helpers.h"

using namespace usd_mitsuba;
using namespace helpers;
using usd_scene_import::HasError;

namespace {

bool Tree(const std::string& text, SceneTree* tree, Problems* problems,
          ParseOptions options = ParseOptions()) {
  return ParseMitsubaTree(text, options, tree, problems);
}

// The first child element with the given tag.
const Element* Child(const Element& e, const char* tag, size_t nth = 0) {
  for (const Element& c : e.children)
    if (c.tag == tag && nth-- == 0) return &c;
  return nullptr;
}

Mat4 Xform(const std::string& inner) {
  SceneTree tree;
  Problems problems;
  const std::string text =
      "<scene version=\"3.0.0\"><shape type=\"cube\"><transform name=\"to_world\">" + inner +
      "</transform></shape></scene>";
  CHECK(Tree(text, &tree, &problems));
  const Value* v = FindProp(tree.root.children.at(0), "to_world");
  CHECK(v != nullptr);
  return v ? v->matrix : usd_scene_import::Mat4Identity();
}

}  // namespace

TEST(ReadsTheVersionOfASceneRoot) {
  SceneDescription scene;
  Problems problems;
  CHECK(ParseMitsubaScene("<scene version=\"3.0.0\"><integrator type=\"path\"/></scene>",
                          ParseOptions(), &scene, &problems));
  CHECK_EQ(scene.version, std::string("3.0.0"));
  CHECK_EQ(CountWarnings(problems), 2);  // the integrator is not imported, and there is no sensor
  CHECK(ParseMitsubaScene("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n\n<scene version=\"0.5.0\" >\n"
                          "</scene>",
                          ParseOptions(), &scene, &problems));
  CHECK_EQ(scene.version, std::string("0.5.0"));
}

TEST(AnotherRootElementIsNotAMitsubaScene) {
  SceneDescription scene;
  Problems problems;
  CHECK(!ParseMitsubaScene("<robot name=\"SECRETNAME\"><link/></robot>", ParseOptions(), &scene, &problems));
  CHECK(HasError(problems));
  CHECK(MessageContains(problems, "not a Mitsuba scene"));
  // The message never quotes the file.
  CHECK(!MessageContains(problems, "SECRETNAME"));
  CHECK(!MessageContains(problems, "robot"));
}

TEST(AVersionIsRequiredAndMustBeNumeric) {
  SceneDescription scene;
  Problems problems;
  CHECK(!ParseMitsubaScene("<scene><shape type=\"obj\"/></scene>", ParseOptions(), &scene, &problems));
  CHECK(MessageContains(problems, "no version attribute"));
  problems.clear();
  CHECK(!ParseMitsubaScene("<scene version=\"x.y\"/>", ParseOptions(), &scene, &problems));
  CHECK(MessageContains(problems, "not of the form"));
  problems.clear();
  CHECK(!ParseMitsubaScene("<scene version=\"1.2.3.4\"/>", ParseOptions(), &scene, &problems));
  problems.clear();
  CHECK(!ParseMitsubaScene("<scene version=\"\"/>", ParseOptions(), &scene, &problems));
}

TEST(MalformedXmlReportsTheLine) {
  SceneDescription scene;
  Problems problems;
  const std::string text = "<scene version=\"3.0.0\">\n  <shape type=\"obj\">\n</scene>\n";
  CHECK(!ParseMitsubaScene(text, ParseOptions(), &scene, &problems));
  CHECK(HasError(problems));
  CHECK(problems[0].line >= 2);
  CHECK(MessageContains(problems, "well-formed"));
  problems.clear();
  CHECK(!ParseMitsubaScene("", ParseOptions(), &scene, &problems));
  problems.clear();
  CHECK(!ParseMitsubaScene("   ", ParseOptions(), &scene, &problems));
}

TEST(SniffFindsTheSceneElementPastTheDeclaration) {
  CHECK(SniffMitsubaScene("<?xml version=\"1.0\"?>\n<!-- c -->\n<scene version=\"3.0.0\">"));
  CHECK(!SniffMitsubaScene("<?xml version=\"1.0\"?>\n<robot name=\"a\">"));
  CHECK(!SniffMitsubaScene("<scene>"));
  CHECK(!SniffMitsubaScene("not xml"));
  CHECK(!SniffMitsubaScene("<!-- unterminated"));
}


TEST(SniffSkipsABomDeclarationCommentsAndDoctype) {
  CHECK(SniffMitsubaScene("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- <X3D> in a comment "
                          "-->\n<!DOCTYPE scene [ <!ENTITY a \"b\"> ]>\n  <!-- second -->\n<scene "
                          "version='2.1'>\n<sensor type=\"perspective\"/></scene>"));
  CHECK(!SniffMitsubaScene("<?xml version=\"1.0\"?><X3D profile=\"Interchange\" "
                           "version=\"3.3\"><Scene><Shape/></Scene></X3D>"));
  CHECK(!SniffMitsubaScene("<?xml version=\"1.0\"?><materialx version=\"1.39\"/>"));
  CHECK(!SniffMitsubaScene("<scene formatVersion=\"1.0\"><nodes/></scene>"));
}

// ---- <default> and $name

TEST(ParameterReferencesNextToEachOtherKeepTheirOrder) {
  // Longest names first, a name right after another, an escaped one, and values that form a reference.
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><default name=\"a\" value=\"1\"/>"
             "<default name=\"ab\" value=\"2\"/><default name=\"b\" value=\"3\"/>"
             "<string name=\"x\" value=\"$ab$a$b-$abc-\\$a\"/></scene>",
             &tree, &problems));
  CHECK_EQ(FindProp(tree.root, "x")->text, std::string("213-2c-$a"));
  SceneTree dollars;
  CHECK(Tree("<scene version=\"3.0.0\"><default name=\"x\" value=\"y\"/>"
             "<default name=\"y\" value=\"5\"/><string name=\"s\" value=\"$$x\"/></scene>",
             &dollars, &problems));
  CHECK_EQ(FindProp(dollars.root, "s")->text, std::string("5"));
}

TEST(DefaultsAndTheTypedProperties) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree(
      "<?xml version=\"1.0\"?>\n<!-- comment <shape> -->\n<scene version=\"3.0.0\">\n"
      "  <default name=\"res\" value=\"640\"/><default name=\"resx\" value=\"800\"/>\n"
      "  <bsdf type=\"diffuse\" id=\"a&amp;b\">\n"
      "    <rgb name=\"reflectance\" value=\"0.1, 0.2 0.3\"/>\n"
      "    <float name=\"f\" value=\"$res\"/><integer name=\"w\" value=\"$resx\"/>\n"
      "    <boolean name=\"b\" value=\"true\"/><string name=\"s\" value=\"x y\"/>\n"
      "    <spectrum name=\"sp\" value=\"0.25\"/><rgb name=\"grey\" value=\"0.5\"/>\n"
      "    <point name=\"p\" x=\"1\" y=\"2\"/><vector name=\"v\" value=\"3 4 5\"/>\n"
      "    <blackbody name=\"bb\" temperature=\"6500\"/>\n"
      "  </bsdf>\n</scene>",
      &tree, &problems));
  CHECK(problems.empty());
  const Element* bsdf = Child(tree.root, "bsdf");
  CHECK(bsdf != nullptr);
  if (!bsdf) return;
  CHECK_EQ(bsdf->id, std::string("a&b"));
  CHECK_VEC(FindProp(*bsdf, "reflectance")->vec, (Vec3{0.1, 0.2, 0.3}));
  CHECK_NEAR(FindProp(*bsdf, "f")->number, 640, 0);
  CHECK_NEAR(FindProp(*bsdf, "w")->number, 800, 0);  // $resx is not $res followed by x
  CHECK(FindProp(*bsdf, "b")->boolean);
  CHECK_EQ(FindProp(*bsdf, "s")->text, std::string("x y"));
  CHECK(FindProp(*bsdf, "sp")->kind == Value::Kind::kSpectrum);
  CHECK_EQ(FindProp(*bsdf, "sp")->text, std::string("0.25"));
  CHECK_VEC(FindProp(*bsdf, "grey")->vec, (Vec3{0.5, 0.5, 0.5}));
  CHECK_VEC(FindProp(*bsdf, "p")->vec, (Vec3{1, 2, 0}));
  CHECK_VEC(FindProp(*bsdf, "v")->vec, (Vec3{3, 4, 5}));
  CHECK_NEAR(FindProp(*bsdf, "bb")->number, 6500, 0);
}

TEST(TheFirstDefaultWinsAndAnEscapedDollarStays) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><default name=\"a\" value=\"1\"/>"
             "<default name=\"a\" value=\"2\"/><default name=\"b\" value=\"$a$a\"/>"
             "<shape type=\"obj\"><string name=\"filename\" value=\"\\$a-$b\"/></shape></scene>",
             &tree, &problems));
  const Element* shape = Child(tree.root, "shape");
  CHECK(shape != nullptr);
  if (shape) CHECK_EQ(FindProp(*shape, "filename")->text, std::string("$a-11"));
}

TEST(AnUndefinedParameterIsAWarning) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><shape type=\"obj\"><string name=\"filename\" "
             "value=\"$nope\"/></shape></scene>",
             &tree, &problems));
  CHECK_EQ(CountWarnings(problems), 1);
  CHECK(!MessageContains(problems, "nope"));
}

TEST(DefaultsApplyInDocumentOrder) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><string name=\"early\" value=\"$d\"/>"
             "<default name=\"d\" value=\"2\"/><string name=\"late\" value=\"$d\"/></scene>",
             &tree, &problems));
  CHECK_EQ(FindProp(tree.root, "late")->text, std::string("2"));
  CHECK_EQ(FindProp(tree.root, "early")->text, std::string("$d"));  // not defined yet
}

TEST(MalformedValuesAreErrors) {
  SceneTree tree;
  for (const char* body : {"<float name=\"f\" value=\"abc\"/>", "<integer name=\"i\" value=\"1.5\"/>",
                           "<boolean name=\"b\" value=\"maybe\"/>", "<float value=\"1\"/>",
                           "<point name=\"p\" value=\"1 2\"/>"}) {
    Problems problems;
    CHECK(!Tree(std::string("<scene version=\"3.0.0\">") + body + "</scene>", &tree, &problems));
    CHECK(HasError(problems));
    CHECK(problems[0].line == 1);
  }
}

TEST(UnsupportedElementsAreDroppedWithAWarning) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\">\n<widget/>\n<animation name=\"a\"/>\n"
             "<shape type=\"cube\"/></scene>",
             &tree, &problems));
  CHECK_EQ(CountWarnings(problems), 2);
  CHECK_EQ(problems[0].line, 2);
  CHECK(!MessageContains(problems, "widget"));
  CHECK(Child(tree.root, "shape") != nullptr);
}

// ---- <include>

TEST(IncludeIsRelativeToTheIncludingFile) {
  MemoryFiles fs;
  fs.files["d/parts/a.xml"] =
      "<scene version=\"3.0.0\"><default name=\"x\" value=\"7\"/>"
      "<include filename=\"b.xml\"/><shape type=\"cube\" id=\"from_a\"/></scene>";
  fs.files["d/parts/b.xml"] =
      "<scene version=\"3.0.0\"><shape type=\"sphere\" id=\"from_b\">"
      "<float name=\"radius\" value=\"$x\"/></shape></scene>";
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><include filename=\"parts/a.xml\"/>"
             "<shape type=\"disk\" id=\"own\"/></scene>",
             &tree, &problems, fs.Options()));
  CHECK(problems.empty());
  CHECK_EQ(tree.root.children.size(), 3u);
  if (tree.root.children.size() != 3) return;
  CHECK_EQ(tree.root.children[0].id, std::string("from_b"));  // spliced in order
  CHECK_NEAR(FindProp(tree.root.children[0], "radius")->number, 7, 0);  // defaults are shared
  CHECK_EQ(tree.root.children[1].id, std::string("from_a"));
  CHECK_EQ(tree.root.children[2].id, std::string("own"));
  CHECK_EQ(tree.root.children[0].file, 2);
}

TEST(IncludeCyclesAndDeepNestingAreErrors) {
  MemoryFiles fs;
  fs.files["d/a.xml"] = "<scene version=\"3.0.0\"><include filename=\"b.xml\"/></scene>";
  fs.files["d/b.xml"] = "<scene version=\"3.0.0\"><include filename=\"a.xml\"/></scene>";
  fs.files["d/scene.xml"] = "x";
  SceneTree tree;
  Problems problems;
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"a.xml\"/></scene>", &tree, &problems,
              fs.Options()));
  CHECK(MessageContains(problems, "cycle"));
  // The root file including itself.
  problems.clear();
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"scene.xml\"/></scene>", &tree,
              &problems, fs.Options()));
  CHECK(MessageContains(problems, "cycle"));
  // A chain deeper than the limit.
  MemoryFiles chain;
  for (int i = 0; i < 20; ++i)
    chain.files["d/c" + std::to_string(i) + ".xml"] =
        "<scene version=\"3.0.0\"><include filename=\"c" + std::to_string(i + 1) + ".xml\"/></scene>";
  chain.files["d/c20.xml"] = "<scene version=\"3.0.0\"/>";
  problems.clear();
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"c0.xml\"/></scene>", &tree, &problems,
              chain.Options()));
  CHECK(MessageContains(problems, "too deep"));
}

TEST(IncludeBombsAreStopped) {
  MemoryFiles fs;
  // Every level includes the next one twice: 2^12 expansions without a limit.
  for (int i = 0; i < 12; ++i) {
    const std::string next = "<include filename=\"l" + std::to_string(i + 1) + ".xml\"/>";
    fs.files["d/l" + std::to_string(i) + ".xml"] =
        "<scene version=\"3.0.0\">" + next + next + "</scene>";
  }
  fs.files["d/l12.xml"] = "<scene version=\"3.0.0\"/>";
  SceneTree tree;
  Problems problems;
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"l0.xml\"/></scene>", &tree, &problems,
              fs.Options()));
  CHECK(MessageContains(problems, "too many"));
}

TEST(IncludeProblems) {
  MemoryFiles fs;
  fs.files["d/noversion.xml"] = "<scene><shape type=\"cube\"/></scene>";
  fs.files["d/broken.xml"] = "<scene version=\"3.0.0\">\n<shape></scene>";
  SceneTree tree;
  Problems problems;
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"missing.xml\"/></scene>", &tree,
              &problems, fs.Options()));
  CHECK(MessageContains(problems, "cannot be read"));
  problems.clear();
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"noversion.xml\"/></scene>", &tree,
              &problems, fs.Options()));
  CHECK(MessageContains(problems, "version"));
  problems.clear();
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"broken.xml\"/></scene>", &tree,
              &problems, fs.Options()));
  CHECK(MessageContains(problems, "well-formed"));
  // No reader, or no location for the root: an include cannot be read.
  problems.clear();
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"a.xml\"/></scene>", &tree, &problems));
  CHECK(MessageContains(problems, "file location"));
  problems.clear();
  CHECK(!Tree("<scene version=\"3.0.0\"><include filename=\"a.xml\"/></scene>", &tree, &problems,
              fs.Options("")));
}

TEST(EachFileKeepsItsOwnVersionForTheUpgrade) {
  MemoryFiles fs;
  fs.files["d/old.xml"] =
      "<scene version=\"0.5.0\"><shape type=\"cube\"><transform name=\"toWorld\"/></shape></scene>";
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><include filename=\"old.xml\"/>"
             "<shape type=\"cube\"><transform name=\"toWorld\"/></shape></scene>",
             &tree, &problems, fs.Options()));
  CHECK(FindProp(tree.root.children.at(0), "to_world") != nullptr);  // upgraded
  CHECK(FindProp(tree.root.children.at(1), "toWorld") != nullptr);   // a 3.x file is left alone
}

// ---- ids and refs

TEST(ReferencesAreKeptAsIdsAndDuplicateIdsAreAnError) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><bsdf type=\"diffuse\" id=\"w\"/>"
             "<shape type=\"cube\"><ref id=\"w\"/><ref name=\"bsdf\" id=\"w\"/></shape></scene>",
             &tree, &problems));
  const Element* shape = Child(tree.root, "shape");
  CHECK(shape != nullptr);
  if (!shape) return;
  CHECK_EQ(shape->refs.size(), 1u);
  CHECK(FindProp(*shape, "bsdf")->kind == Value::Kind::kRef);
  CHECK_EQ(FindProp(*shape, "bsdf")->text, std::string("w"));
  SceneDescription scene;
  problems.clear();
  CHECK(!ParseMitsubaScene("<scene version=\"3.0.0\"><shape type=\"cube\" id=\"a\"/>"
                           "<shape type=\"cube\" id=\"a\"/></scene>",
                           ParseOptions(), &scene, &problems));
  CHECK(MessageContains(problems, "same id"));
}

// ---- transforms (ported)

TEST(TransformsAreRowMajorMatricesAndLaterOperationsApplyLast) {
  CHECK_VEC(Apply(Xform("<matrix value=\"1 0 0 5  0 1 0 6  0 0 1 7  0 0 0 1\"/>"), (Vec3{1, 2, 3})),
            (Vec3{6, 8, 10}));
  // translate then scale: S * T, so (1,1,1) -> (2,2,2) -> (4,6,8)
  CHECK_VEC(Apply(Xform("<translate x=\"1\" y=\"2\" z=\"3\"/><scale value=\"2\"/>"), (Vec3{1, 1, 1})),
            (Vec3{4, 6, 8}));
  CHECK_VEC(Apply(Xform("<scale x=\"2\"/>"), (Vec3{1, 1, 1})), (Vec3{2, 1, 1}));
  // right-hand rule about +y
  CHECK_VEC(Apply(Xform("<rotate y=\"1\" angle=\"90\"/>"), (Vec3{1, 0, 0})), (Vec3{0, 0, -1}));
  CHECK_VEC(Apply(Xform("<rotate value=\"0, 0, 1\" angle=\"90\"/><translate value=\"0 0 1\"/>"),
                  (Vec3{1, 0, 0})),
            (Vec3{0, 1, 1}));
  // nine numbers: a 3x3 matrix
  CHECK_VEC(Apply(Xform("<matrix value=\"0 -1 0  1 0 0  0 0 1\"/>"), (Vec3{1, 0, 0})),
            (Vec3{0, 1, 0}));
  // scientific notation as real scenes write it
  CHECK_VEC(Apply(Xform("<matrix value=\"1 0 0 -8.26273e-008  0 1 0 0  0 0 1 0  0 0 0 1\"/>"),
                  (Vec3{0, 0, 0})),
            (Vec3{-8.26273e-008, 0, 0}));
}

TEST(RotateKeepsTheAxisLengthAsMitsubaDoes) {
  // Mitsuba 3 does not normalise the axis: rotate 90 degrees about (0, 0, 2)
  // takes (1, 0, 0) to (cos, sin, 0) + (1 - cos) * axis * dot(axis, p) = (0, 2, 0).
  CHECK_VEC(Apply(Xform("<rotate z=\"2\" angle=\"90\"/>"), (Vec3{1, 0, 0})), (Vec3{0, 2, 0}));
  // The mitsuba-data hello teapot: rotate 15 degrees about (0, 1, 1) takes (0, 1, 0)
  // to a vector of length 1.033.
  CHECK_VEC(Apply(Xform("<rotate x=\"0\" y=\"1\" z=\"1\" angle=\"15\"/>"), (Vec3{0, 1, 0})),
            (Vec3{-0.258819, 1.0, 0.0340742}));
  // Mitsuba 0.6 normalised it.
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"0.6.0\"><shape type=\"cube\"><transform name=\"toWorld\">"
             "<rotate z=\"2\" angle=\"90\"/></transform></shape></scene>",
             &tree, &problems));
  const Value* v = FindProp(tree.root.children.at(0), "to_world");
  if (!v) v = FindProp(tree.root.children.at(0), "toWorld");
  CHECK(v != nullptr);
  if (v) CHECK_VEC(Apply(v->matrix, (Vec3{1, 0, 0})), (Vec3{0, 1, 0}));
}

TEST(TransformErrors) {
  SceneTree tree;
  for (const char* inner : {"<matrix value=\"1 2 3\"/>", "<rotate x=\"1\"/>",
                            "<rotate angle=\"10\"/>", "<scale x=\"a\"/>", "<skew/>",
                            "<lookat origin=\"1 1 1\" target=\"1 1 1\"/>",
                            "<lookat origin=\"1 1\" target=\"1 1 1\"/>"}) {
    Problems problems;
    CHECK(!Tree(std::string("<scene version=\"3.0.0\"><shape type=\"cube\"><transform "
                            "name=\"to_world\">") +
                    inner + "</transform></shape></scene>",
                &tree, &problems));
    CHECK(HasError(problems));
  }
}

TEST(LookAtColumnsAreLeftUpDirectionOrigin) {
  const Mat4 m = Xform("<lookat origin=\"1, 2, 3\" target=\"1, 2, 4\" up=\"0, 1, 0\"/>");
  const Mat4 expected = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1};
  for (int i = 0; i < 16; ++i) CHECK_NEAR(m[i], expected[i], 1e-9);
  const Mat4 t = Xform("<lookat origin=\"0, 0, 5\" target=\"0, 0, 0\" up=\"0, 1, 0\"/>");
  CHECK_VEC(Apply(t, (Vec3{0, 0, 1})), (Vec3{0, 0, 4}));
  CHECK_VEC(Apply(t, (Vec3{1, 0, 0})), (Vec3{-1, 0, 5}));  // camera +x is world -x
}

TEST(LookAtWithoutAnUpVectorPicksAPerpendicularOne) {
  const Mat4 m = Xform("<lookat origin=\"0, 0, 0\" target=\"0, 0, 1\"/>");
  // Mitsuba's coordinate_system gives (1, 0, 0) for +z, so left = up x dir = (0, -1, 0).
  CHECK_VEC((Vec3{m[0], m[1], m[2]}), (Vec3{0, -1, 0}));
  CHECK_VEC((Vec3{m[8], m[9], m[10]}), (Vec3{0, 0, 1}));
}

// ---- the upgrade of old files

TEST(SnakeCaseFollowsMitsubaRule) {
  CHECK_EQ(MitsubaSnakeCase("intIOR"), std::string("int_ior"));
  CHECK_EQ(MitsubaSnakeCase("toWorld"), std::string("to_world"));
  CHECK_EQ(MitsubaSnakeCase("diffuseReflectance"), std::string("diffuse_reflectance"));
  CHECK_EQ(MitsubaSnakeCase("max_depth"), std::string("max_depth"));
  CHECK_EQ(MitsubaSnakeCase("fovAxis"), std::string("fov_axis"));
  CHECK_EQ(MitsubaSnakeCase("ID"), std::string("ID"));
}

TEST(Version05UpgradeRules) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"0.6.0\"><default name=\"camelName\" value=\"1\"/>"
             "<bsdf type=\"diffuse\"><rgb name=\"diffuseReflectance\" value=\"1 0 0\"/></bsdf>"
             "<bsdf type=\"plastic\"><float name=\"intIOR\" value=\"1.3\"/>"
             "<rgb name=\"diffuseReflectance\" value=\"0 1 0\"/></bsdf>"
             "<texture type=\"checkerboard\"><float name=\"uoffset\" value=\"0.5\"/>"
             "<float name=\"vscale\" value=\"4\"/></texture>"
             "<shape type=\"cube\"><transform name=\"toWorld\"><lookAt origin=\"0 0 0\" "
             "target=\"0 0 1\" up=\"0 1 0\"/></transform><boolean name=\"flipNormals\" "
             "value=\"true\"/></shape></scene>",
             &tree, &problems));
  CHECK(problems.empty());
  const Element& diffuse = tree.root.children.at(0);
  CHECK(FindProp(diffuse, "reflectance") != nullptr);  // diffuse_reflectance -> reflectance
  CHECK(FindProp(diffuse, "diffuse_reflectance") == nullptr);
  const Element& plastic = tree.root.children.at(1);
  CHECK(FindProp(plastic, "int_ior") != nullptr);  // camelCase -> snake_case
  CHECK(FindProp(plastic, "diffuse_reflectance") != nullptr);  // only the diffuse bsdf renames it
  const Element& texture = tree.root.children.at(2);
  CHECK(FindProp(texture, "uoffset") == nullptr);
  const Value* to_uv = FindProp(texture, "to_uv");  // scale * translate
  CHECK(to_uv != nullptr);
  if (to_uv) {
    CHECK_VEC(Apply(to_uv->matrix, (Vec3{1, 1, 0})), (Vec3{1.5, 4, 0}));
  }
  const Element& shape = tree.root.children.at(3);
  CHECK(FindProp(shape, "to_world") != nullptr);  // toWorld; lookAt -> lookat
  CHECK(FindProp(shape, "flip_normals") != nullptr);
}

TEST(AThreeDotZeroFileIsLeftAlone) {
  SceneTree tree;
  Problems problems;
  CHECK(Tree("<scene version=\"3.0.0\"><shape type=\"cube\"><float name=\"intIOR\" value=\"1\"/>"
             "<float name=\"uoffset\" value=\"1\"/></shape></scene>",
             &tree, &problems));
  const Element& shape = tree.root.children.at(0);
  CHECK(FindProp(shape, "intIOR") != nullptr);
  CHECK(FindProp(shape, "uoffset") != nullptr);
  CHECK(FindProp(shape, "to_uv") == nullptr);
  // lookAt is an alias only in 0.x files; in a 3.x file it is an unknown element.
  problems.clear();
  CHECK(!Tree("<scene version=\"3.0.0\"><shape type=\"cube\"><transform name=\"to_world\">"
              "<lookAt origin=\"0 0 0\" target=\"0 0 1\"/></transform></shape></scene>",
              &tree, &problems));
}

int main() { return RUN_ALL_TESTS(); }
