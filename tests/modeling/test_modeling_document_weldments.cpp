// Weldments in the part document (stage C2b, docs/modeling/FRAMES.md sections 8 and 9): end caps, gussets, plates
// and welds on the members of a frame; cut list rows of the parts, the weld list, resizing the sketch rebuilds the
// dependent nodes, file v24. References are formulas: cap mass = area x t x density, gusset a*b*t/2, plate L*W*t,
// fillet weld k^2*L/2.

#include "modeling_document_test_util.hpp"
#include "reference_parts.hpp"

#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using namespace bendcore::modeling::refparts;
using nlohmann::json;

namespace {

Sketch3DConstraintDef con(const std::string& type, int a, int b = -1, const std::string& value = "0", const std::string& name = {}) {
    Sketch3DConstraintDef c;
    c.type = type;
    c.a = a;
    c.b = b;
    c.value = value;
    c.name = name;
    return c;
}

Sketch3DPointDef pt(const std::string& x, const std::string& y, const std::string& z) {
    Sketch3DPointDef p;
    p.x = x;
    p.y = y;
    p.z = z;
    return p;
}

Sketch3DGeometryDef line(int a, int b) {
    Sketch3DGeometryDef g;
    g.type = "line";
    g.points = {a, b};
    return g;
}

FeatureSpec sketch3dSpec(const std::string& id, Sketch3DData data) {
    FeatureSpec s;
    s.type = "Sketch3D";
    s.id = id;
    s.sketch3d = std::move(data);
    return s;
}

bool ok(const PartDocument& doc, const std::string& id) {
    const auto s = info(doc, id).state;
    return s == FeatureState::Ok || s == FeatureState::Warning;
}

// Rectangle a x b in the XY plane.
Sketch3DData rectangleData() {
    Sketch3DData d;
    d.points = {pt("0", "0", "0"), pt("a*0.9", "0.1", "0"), pt("a*0.9", "b*0.9", "0"), pt("0.1", "b*0.9", "0")};
    for (int i = 0; i < 4; ++i) d.geometry.push_back(line(i, (i + 1) % 4));
    const int axis[4] = {0, 1, 0, 1};
    d.constraints.push_back(con("fix", 0, -1, "0", "origin"));
    for (int i = 0; i < 4; ++i) d.constraints.push_back(con("parallelAxis", i, axis[i], "0", "axis " + std::to_string(i)));
    d.constraints.push_back(con("length", 0, -1, "a", "length a"));
    d.constraints.push_back(con("length", 1, -1, "b", "length b"));
    return d;
}

FeatureSpec frameSpec(const std::string& id, const std::string& path, std::map<std::string, std::string> options = {},
                      std::map<std::string, std::string> params = {}) {
    FeatureSpec s;
    s.type = "Frame";
    s.id = id;
    s.links = {{"path", path}};
    s.options = std::move(options);
    s.parameters = std::move(params);
    return s;
}

double volumeOf(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

}  // namespace

namespace {

constexpr double kRho = 7850e-9;
const double kOuterArea = 1600.0 - (4.0 - std::numbers::pi) * 36.0;  // 40x40x3, R = 2t

FeatureSpec node(const std::string& type, const std::string& id, const std::string& frame, std::map<std::string, std::string> options,
                 std::map<std::string, std::string> params = {}) {
    FeatureSpec s;
    s.type = type;
    s.id = id;
    s.links = {{"frame", frame}};
    s.options = std::move(options);
    s.parameters = std::move(params);
    return s;
}

PartDocument rectangleFrame(double a = 1000, double b = 600) {
    PartDocument doc{partRegistry()};
    setVar(doc, "a", a);
    setVar(doc, "b", b);
    add(doc, sketch3dSpec("S3", rectangleData()));
    add(doc, frameSpec("F", "S3", {{"joint", "butt"}}));
    return doc;
}

double zMax(const TopoDS_Shape& s) {
    Bnd_Box bb;
    BRepBndLib::Add(s, bb);
    double x0, y0, z0, x1, y1, z1;
    bb.Get(x0, y0, z0, x1, y1, z1);
    return std::max(std::max(x1, y1), z1);
}

}  // namespace

TEST(DocumentWeldments, CapsGussetPlateAndWeldsFollowTheFormulas) {
    PartDocument doc = rectangleFrame();
    add(doc, node("EndCap", "C", "F", {{"members", "Pos1.1"}, {"end", "both"}}, {{"thickness", "5"}}));
    add(doc, node("Gusset", "G", "C", {{"memberA", "Pos1.1"}, {"memberB", "Pos2.1"}}, {{"legA", "100"}, {"legB", "80"}, {"thickness", "6"}}));
    add(doc, node("Plate", "P", "G", {{"member", "Pos1.1"}, {"face", "+y"}}, {{"length", "100"}, {"width", "24"}, {"thickness", "4"}, {"offsetStart", "300"}}));
    add(doc, node("Weld", "W", "P", {{"bodyA", "Pos1.1"}, {"bodyB", "Plt1"}, {"kind", "fillet"}, {"designation", "T1"}}, {{"leg", "3"}}));
    doc.rebuild();
    for (const char* id : {"C", "G", "P", "W"}) ASSERT_TRUE(ok(doc, id)) << id << ": " << messages(info(doc, id));
    const auto out = info(doc, "W").output;
    ASSERT_TRUE(out);
    EXPECT_TRUE(out->findBody("Cap1"));
    EXPECT_TRUE(out->findBody("Cap2"));
    EXPECT_TRUE(out->findBody("Gus1"));
    EXPECT_TRUE(out->findBody("Plt1"));
    EXPECT_TRUE(out->findBody("W1.1"));
    EXPECT_TRUE(out->findBody("Pos1.1"));
    EXPECT_NEAR(volumeOf(out->body(*out->findBody("Cap1"))), kOuterArea * 5, 1e-3);
    EXPECT_NEAR(volumeOf(out->body(*out->findBody("Gus1"))), 100 * 80 * 6 / 2.0, 1e-3);
    EXPECT_NEAR(volumeOf(out->body(*out->findBody("Plt1"))), 100 * 24 * 4, 1e-3);
    auto welds = doc.weldList("W");
    ASSERT_TRUE(welds.ok()) << welds.error().message;
    ASSERT_EQ(welds.value().size(), 1u);
    const auto& w = welds.value()[0];
    EXPECT_EQ(w.kind, "fillet");
    EXPECT_NEAR(w.length, 2 * (100 + 24), 1e-6);
    EXPECT_NEAR(w.volume, 3.0 * 3.0 * 248.0 / 2.0, 1e-3);
    EXPECT_EQ(w.bodies.size(), 4u);
    // The cut list: the member rows, then the parts; the two caps are one row.
    auto rows = doc.cutList("W");
    ASSERT_TRUE(rows.ok());
    int caps = 0, gussets = 0, plates = 0, members = 0;
    for (const auto& r : rows.value()) {
        if (r.kind == "EndCap") { caps += r.quantity; EXPECT_NEAR(r.massTotal, 2 * kOuterArea * 5 * kRho, 1e-6); }
        if (r.kind == "Gusset") gussets += r.quantity;
        if (r.kind == "Plate") plates += r.quantity;
        if (r.kind == "member") members += r.quantity;
    }
    EXPECT_EQ(caps, 2);
    EXPECT_EQ(gussets, 1);
    EXPECT_EQ(plates, 1);
    EXPECT_EQ(members, 4);
    auto csv = doc.exportCutListCsv("W");
    ASSERT_TRUE(csv.ok());
    EXPECT_NE(csv.value().find("EndCap"), std::string::npos);
    EXPECT_NE(csv.value().find("Gusset"), std::string::npos);
}

TEST(DocumentWeldments, ResizingTheSketchMovesTheDependentParts) {
    PartDocument doc = rectangleFrame();
    add(doc, node("EndCap", "C", "F", {{"members", "Pos1.1"}, {"end", "end"}}, {{"thickness", "5"}}));
    add(doc, node("Weld", "W", "C", {{"bodyA", "Pos1.1"}, {"bodyB", "Cap1"}, {"kind", "cosmetic"}, {"designation", "T1"}}, {{"leg", "4"}}));
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "W")) << messages(info(doc, "W"));
    auto top = [&] { return zMax(info(doc, "W").output->body(*info(doc, "W").output->findBody("Cap1"))); };
    const double x0 = top();
    auto seam = doc.weldList("W");
    ASSERT_TRUE(seam.ok());
    setVar(doc, "a", 1400);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "C")) << messages(info(doc, "C"));
    ASSERT_TRUE(ok(doc, "W")) << messages(info(doc, "W"));
    EXPECT_NEAR(top() - x0, 400.0, 1e-3);
    auto after = doc.weldList("W");
    ASSERT_TRUE(after.ok());
    EXPECT_NEAR(after.value()[0].length, seam.value()[0].length, 1e-6);
}

TEST(DocumentWeldments, ErrorsNameTheCause) {
    PartDocument doc = rectangleFrame();
    add(doc, node("EndCap", "C", "F", {{"members", "Pos9"}}));
    add(doc, node("Gusset", "G", "F", {{"memberA", "Pos1.1"}, {"memberB", "Pos1.1"}}));
    add(doc, node("Weld", "W", "F", {{"bodyA", "Pos1.1"}, {"bodyB", "Nowhere"}}));
    doc.rebuild();
    EXPECT_FALSE(ok(doc, "C"));
    EXPECT_NE(messages(info(doc, "C")).find("Pos9"), std::string::npos);
    EXPECT_FALSE(ok(doc, "G"));
    EXPECT_FALSE(ok(doc, "W"));
    EXPECT_NE(messages(info(doc, "W")).find("Nowhere"), std::string::npos);
}

TEST(DocumentWeldments, FileFormatIsV24AndRoundTrips) {
    EXPECT_GE(PartDocument::kFormatVersion, 24);
    PartDocument doc = rectangleFrame();
    add(doc, node("EndCap", "C", "F", {{"members", "Pos1.1"}, {"end", "both"}}));
    add(doc, node("Weld", "W", "C", {{"bodyA", "Pos1.1"}, {"bodyB", "Cap1"}, {"kind", "cosmetic"}, {"designation", "Y4"}}));
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_EQ(json::parse(text.value()).at("version").get<int>(), 24);
    auto loaded = PartDocument::fromJson(doc.toJson(SaveOptions{true}).value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    loaded.value().rebuild();
    ASSERT_TRUE(ok(loaded.value(), "W")) << messages(info(loaded.value(), "W"));
    auto welds = loaded.value().weldList("W");
    ASSERT_TRUE(welds.ok());
    EXPECT_EQ(welds.value().size(), 1u);
    json newer = json::parse(text.value());
    newer["version"] = PartDocument::kFormatVersion + 1;
    EXPECT_FALSE(PartDocument::fromJson(newer.dump(), partRegistry()).ok());
    PartDocument plain = rectangleFrame();
    plain.rebuild();
    EXPECT_EQ(json::parse(plain.toJson().value()).at("version").get<int>(), 23);
}
