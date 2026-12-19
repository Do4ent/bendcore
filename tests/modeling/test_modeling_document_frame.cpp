// Frames in the part document (stage C2a, docs/modeling/FRAMES.md): a frame along the lines of a 3D sketch (a
// rectangle L x H with mitres, the 12 edges of a box), along model edges, groups, trimming; the cut list and
// its CSV; resizing the sketch rebuilds the members and the nodes that depend on them; file v23.
// References are formulas: outer length L + w, 45 degrees, volume = area x length.

#include "modeling_document_test_util.hpp"
#include "reference_parts.hpp"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <nlohmann/json.hpp>

#include <cmath>
#include <set>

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

// Box a x b x c: the 12 edges, in the order bottom, top, verticals.
Sketch3DData boxData() {
    Sketch3DData d;
    const char* X[8][3] = {{"0", "0", "0"}, {"1", "0", "0"}, {"1", "1", "0"}, {"0", "1", "0"},
                           {"0", "0", "1"}, {"1", "0", "1"}, {"1", "1", "1"}, {"0", "1", "1"}};
    for (auto& v : X) d.points.push_back(pt(v[0][0] == '1' ? "a*0.9" : "0.2", v[1][0] == '1' ? "b*1.1" : "-0.3", v[2][0] == '1' ? "c*0.8" : "0.4"));
    const int E[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6}, {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const int axis[12] = {0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2};
    for (auto& e : E) d.geometry.push_back(line(e[0], e[1]));
    d.points[0] = pt("0", "0", "0");
    d.constraints.push_back(con("fix", 0, -1, "0", "origin"));
    for (int i = 0; i < 12; ++i) d.constraints.push_back(con("parallelAxis", i, axis[i], "0", "axis " + std::to_string(i)));
    d.constraints.push_back(con("length", 0, -1, "a", "length a"));
    d.constraints.push_back(con("length", 1, -1, "b", "length b"));
    d.constraints.push_back(con("length", 8, -1, "c", "length c"));
    return d;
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

TEST(DocumentFrame, RectangleFromSketch3DHasOuterLengthsAndMiters) {
    PartDocument doc{partRegistry()};
    setVar(doc, "a", 1000);
    setVar(doc, "b", 600);
    add(doc, sketch3dSpec("S3", rectangleData()));
    add(doc, frameSpec("F", "S3"));
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "S3")) << messages(info(doc, "S3"));
    ASSERT_TRUE(ok(doc, "F")) << messages(info(doc, "F"));
    auto rows = doc.cutList("F");
    ASSERT_TRUE(rows.ok()) << rows.error().message;
    ASSERT_EQ(rows.value().size(), 2u);
    const double w = 40;
    std::set<long> lengths;
    for (const auto& r : rows.value()) {
        EXPECT_EQ(r.quantity, 2);
        EXPECT_NEAR(r.angle[0], 45.0, 1e-6);
        EXPECT_NEAR(r.angle[1], 45.0, 1e-6);
        lengths.insert(std::lround(r.length));
    }
    EXPECT_EQ(lengths, (std::set<long>{1000 + 40, 600 + 40}));
    // Four bodies named by position.
    const auto out = info(doc, "F").output;
    ASSERT_TRUE(out);
    EXPECT_EQ(out->bodyCount(), 4u);
    EXPECT_TRUE(out->findBody("Pos1.1"));
    EXPECT_TRUE(out->findBody("Pos1.2"));
    EXPECT_TRUE(out->findBody("Pos2.2"));
    // Volume of a member = area x axis length (the cut planes pass through the axis).
    const auto frame = info(doc, "F").frame;
    ASSERT_TRUE(frame);
    for (const auto& m : frame->members) EXPECT_NEAR(volumeOf(out->body(*out->findBody(m.bodyName))), m.area * m.axisLength, 1e-6 * m.area * m.axisLength);
    (void)w;
}

TEST(DocumentFrame, ResizingTheSketchRebuildsMembersAndTheirDependents) {
    PartDocument doc{partRegistry()};
    setVar(doc, "a", 1000);
    setVar(doc, "b", 600);
    add(doc, sketch3dSpec("S3", rectangleData()));
    add(doc, frameSpec("F", "S3"));
    FeatureSpec t;
    t.type = "TrimExtendMember";
    t.id = "T";
    t.links = {{"frame", "F"}};
    t.options = {{"tool", "YZ"}, {"end", "end"}, {"members", "Pos1.1"}};
    t.parameters = {{"offset", "a - 100"}};  // the plane x = a - 100 cuts the end of the member along x
    add(doc, t);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "T")) << messages(info(doc, "T"));
    auto len = [&](const std::string& body) {
        const auto out = info(doc, "T").output;
        for (const auto& r : info(doc, "T").frame->rows)
            for (const auto& b : r.bodies)
                if (b == body) return r.length;
        return -1.0;
    };
    // Segment 1 runs along +x, so its end is at x = a; trimmed to x = a - 100 with a square cut:
    // the member started with a mitre at x = 0 (outer point at -20), so the length is a - 100 + 20.
    EXPECT_NEAR(len("Pos1.1"), 1000 - 100 + 20, 1e-6);
    setVar(doc, "a", 1400);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "F")) << messages(info(doc, "F"));
    ASSERT_TRUE(ok(doc, "T")) << messages(info(doc, "T"));
    EXPECT_NEAR(len("Pos1.1"), 1400 - 100 + 20, 1e-6);
    // The untouched member of the same position changed with the sketch.
    bool found = false;
    for (const auto& m : info(doc, "T").frame->members)
        if (m.segment == 3) {
            found = true;
            EXPECT_NEAR(m.length, 1400 + 40, 1e-6);
        }
    EXPECT_TRUE(found);
}

TEST(DocumentFrame, TwelveEdgesOfABoxGiveTwelveBodies) {
    PartDocument doc{partRegistry()};
    setVar(doc, "a", 800);
    setVar(doc, "b", 500);
    setVar(doc, "c", 300);
    add(doc, sketch3dSpec("S3", boxData()));
    add(doc, frameSpec("F", "S3", {{"joint", "butt"}}));
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "F")) << messages(info(doc, "F"));
    const auto out = info(doc, "F").output;
    ASSERT_TRUE(out);
    EXPECT_EQ(out->bodyCount(), 12u);
    std::set<std::string> names(out->bodyNames().begin(), out->bodyNames().end());
    EXPECT_EQ(names.size(), 12u);
    auto rows = doc.cutList();
    ASSERT_TRUE(rows.ok());
    int total = 0;
    for (const auto& r : rows.value()) total += r.quantity;
    EXPECT_EQ(total, 12);
    EXPECT_LT(rows.value().size(), 12u);
    auto csv = doc.exportCutListCsv("F");
    ASSERT_TRUE(csv.ok());
    EXPECT_EQ(std::count(csv.value().begin(), csv.value().end(), '\n'), static_cast<long>(rows.value().size()) + 1);
    EXPECT_NE(csv.value().find("GOST 30245"), std::string::npos);
    // Resizing keeps twelve members.
    setVar(doc, "c", 450);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "F")) << messages(info(doc, "F"));
    EXPECT_EQ(info(doc, "F").output->bodyCount(), 12u);
}

TEST(DocumentFrame, FrameAlongModelEdgesAndGroups) {
    PartDocument doc{partRegistry()};
    add(doc, sketchSpec("A", "XY", centredRectangle("200", "100")));
    add(doc, extrudeSpec("E", "A", {}, {{"distance", "50"}}));
    doc.rebuild();
    const NamedShape body = doc.finalShape();
    FeatureSpec f;
    f.type = "Frame";
    f.id = "F";
    f.options = {{"source", "edges"}, {"joint", "overlap"},
                 {"groups", R"([{"name":"one","segments":[2],"standard":"GOST 103","designation":"40x4","anchor":"center"}])"}};
    std::vector<TopoReference> refs;
    // Two top edges along x and y.
    refs.push_back(refTo(body, singleLine(body.shape(), 0, 50, 50)));
    refs.push_back(refTo(body, singleLine(body.shape(), 1, 100, 50)));
    f.references["edges"] = refs;
    add(doc, f);
    doc.rebuild();
    ASSERT_TRUE(ok(doc, "F")) << messages(info(doc, "F"));
    const auto frame = info(doc, "F").frame;
    ASSERT_TRUE(frame);
    ASSERT_EQ(frame->members.size(), 2u);
    EXPECT_EQ(frame->members[0].profile.designation, "40x40x3");
    EXPECT_EQ(frame->members[1].profile.designation, "40x4");
    // The part keeps the extruded body next to the two members.
    EXPECT_EQ(info(doc, "F").output->bodyCount(), 3u);
}

TEST(DocumentFrame, BadInputsAreErrorsWithAReason) {
    PartDocument doc{partRegistry()};
    setVar(doc, "a", 1000);
    setVar(doc, "b", 600);
    add(doc, sketch3dSpec("S3", rectangleData()));
    add(doc, frameSpec("F", "S3", {{"designation", "9x9x9"}}));
    doc.rebuild();
    EXPECT_FALSE(ok(doc, "F"));
    EXPECT_NE(messages(info(doc, "F")).find("40x40x3"), std::string::npos);  // the table is listed
    EXPECT_FALSE(doc.cutList("F").ok());
    ASSERT_TRUE(doc.setOption("F", "designation", "40x40x3").ok());
    ASSERT_TRUE(doc.setOption("F", "groups", "{not json").ok());
    doc.rebuild();
    EXPECT_FALSE(ok(doc, "F"));
    EXPECT_NE(messages(info(doc, "F")).find("groups"), std::string::npos);
}

TEST(DocumentFrame, FileFormatIsV23AndRoundTrips) {
    PartDocument doc{partRegistry()};
    EXPECT_GE(PartDocument::kFormatVersion, 23);
    setVar(doc, "a", 1000);
    setVar(doc, "b", 600);
    add(doc, sketch3dSpec("S3", rectangleData()));
    add(doc, frameSpec("F", "S3"));
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_EQ(json::parse(text.value()).at("version").get<int>(), 23);
    // The cache of a frame node is not written: the members are rebuilt on load.
    auto cached = doc.toJson(SaveOptions{true});
    ASSERT_TRUE(cached.ok());
    auto loaded = PartDocument::fromJson(cached.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    loaded.value().rebuild();
    auto rows = loaded.value().cutList("F");
    ASSERT_TRUE(rows.ok()) << rows.error().message;
    EXPECT_EQ(rows.value().size(), 2u);
    PartDocument plain{partRegistry()};
    add(plain, sketchSpec("A", "XY", centredRectangle("10", "10")));
    auto t2 = plain.toJson();
    ASSERT_TRUE(t2.ok());
    EXPECT_LT(json::parse(t2.value()).at("version").get<int>(), 23);
    json newer = json::parse(text.value());
    newer["version"] = PartDocument::kFormatVersion + 1;
    EXPECT_FALSE(PartDocument::fromJson(newer.dump(), partRegistry()).ok());
}
