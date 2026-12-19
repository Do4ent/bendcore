// Bodies of level 2 in the part document (A6): SplitBody, MoveBody, ScaleBody, MirrorPart, DerivedPart,
// derived sources, "save bodies as a part", format v14. References: sums of volumes of the parts equal the
// volume of the body; the volume of a mirror part equals that of the original while its orientation sign
// is -1; a scale multiplies the volume by kx*ky*kz; every operation survives a change of a sketch or
// variable dimension of the part it depends on.

#include "modeling_document_test_util.hpp"

#include <nlohmann/json.hpp>

#include <BRepBndLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>

#include <algorithm>
#include <map>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using json = nlohmann::json;

namespace {

std::map<std::string, double> volumes(const PartDocument& doc) {
    std::map<std::string, double> out;
    for (const auto& b : doc.bodies()) out[b.name] = b.volume;
    return out;
}

double totalVolume(const PartDocument& doc) {
    double v = 0.0;
    for (const auto& b : doc.bodies()) v += b.volume;
    return v;
}

gp_Pnt centreOf(const TopoDS_Shape& s) {
    GProp_GProps g;
    BRepGProp::VolumeProperties(s, g);
    return g.CentreOfMass();
}

void boundsOf(const TopoDS_Shape& s, double* lo, double* hi) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(s, box, false, false);
    box.Get(lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
}

// Body of the final shape whose centre of volume is the closest to p.
TopoDS_Shape bodyNear(const NamedShape& s, const gp_Pnt& p) {
    TopoDS_Shape best;
    double bestD = 1e300;
    for (std::size_t i = 0; i < s.bodyCount(); ++i) {
        const double d = centreOf(s.body(i)).Distance(p);
        if (d < bestD) {
            bestD = d;
            best = s.body(i);
        }
    }
    return best;
}

TopoReference bodyRef(const PartDocument& doc, const gp_Pnt& near) {
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape b = bodyNear(s, near);
    EXPECT_FALSE(b.IsNull());
    const std::size_t i = *s.bodyOf(TopoDS::Face(TopExp_Explorer(b, TopAbs_FACE).Current()));
    return makeBodyReference(s, s.bodyName(i)).value();
}

std::string addBox(PartDocument& doc, const std::string& id, const std::string& l, const std::string& w, const std::string& h) {
    return add(doc, {"Box", id, "", {{"length", l}, {"width", w}, {"height", h}}, {}, {}, false});
}

FeatureSpec sketchXY(const std::string& id, SketchData data) {
    FeatureSpec s;
    s.type = "Sketch";
    s.id = id;
    s.options = {{"plane", "XY"}};
    s.parameters = {{"offset", "0"}};
    s.sketch = std::move(data);
    return s;
}

SketchData rectangle(const std::string& x, const std::string& y, const std::string& w, const std::string& h) {
    SketchBuilder b;
    b.rectangle(x, y, w, h);
    return b.build();
}

// Plate L x 20 x 10 (body "Plate") and the peg 10 x 10 x 20 (body "Peg") next to it: two bodies.
struct TwoBodies {
    PartDocument doc{partRegistry()};
    TwoBodies() {
        setVar(doc, "L", 40);
        addBox(doc, "Plate", "L", "20", "10");
        add(doc, sketchXY("PegSketch", rectangle("L + 10", "5", "10", "10")));
        add(doc, {"Extrude", "Peg", "", {{"distance", "20"}}, {}, {{"mode", "newBody"}}, false, {{"sketch", "PegSketch"}}});
        doc.rebuild();
    }
};

}  // namespace

// ---------------------------------------------------------------- SplitBody

TEST(DocumentBodies2, SplitByPlaneSumsVolumesAndSurvivesDimensionChange) {
    PartDocument doc(partRegistry());
    setVar(doc, "L", 40);
    setVar(doc, "X", 15);
    addBox(doc, "Plate", "L", "20", "10");
    doc.rebuild();
    const TopoReference plate = makeBodyReference(doc.finalShape(), "Plate").value();
    add(doc, {"SplitBody", "Cut", "", {{"offset", "X"}}, {{"bodies", {plate}}}, {{"tool", "YZ"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Cut").state, FeatureState::Ok) << messages(info(doc, "Cut"));
    ASSERT_EQ(doc.bodies().size(), 2u);
    EXPECT_NEAR(totalVolume(doc), 40 * 20 * 10, 1e-6);  // the sum of the parts equals the body
    std::vector<double> v;
    for (const auto& b : doc.bodies()) v.push_back(b.volume);
    std::sort(v.begin(), v.end());
    EXPECT_NEAR(v[0], 15 * 200, 1e-6);
    EXPECT_NEAR(v[1], 25 * 200, 1e-6);
    // Pieces of one body are named after it.
    EXPECT_NE(doc.bodies()[0].name, doc.bodies()[1].name);
    for (const auto& b : doc.bodies()) EXPECT_EQ(b.name.rfind("Plate", 0), 0u) << b.name;

    // A move of the left piece refers to it by name and follows the split plane.
    const TopoReference left = bodyRef(doc, gp_Pnt(5, 10, 5));
    add(doc, {"MoveBody", "Shift", "", {{"dz", "30"}}, {{"bodies", {left}}}, {{"mode", "translate"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Shift").state, FeatureState::Ok) << messages(info(doc, "Shift"));
    EXPECT_NEAR(totalVolume(doc), 8000.0, 1e-6);
    ASSERT_TRUE(doc.setParameter("Cut", "offset", "10").ok());
    setVar(doc, "L", 60);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Cut").state, FeatureState::Ok) << messages(info(doc, "Cut"));
    ASSERT_EQ(info(doc, "Shift").state, FeatureState::Ok) << messages(info(doc, "Shift"));
    EXPECT_NEAR(totalVolume(doc), 60 * 20 * 10, 1e-6);
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape moved = bodyNear(s, gp_Pnt(5, 10, 35));
    EXPECT_NEAR(volume(moved), 10 * 200, 1e-6);  // the left piece 10 mm wide is the lifted one
    EXPECT_NEAR(centreOf(moved).Z(), 35.0, 1e-9);
}

TEST(DocumentBodies2, SplitKeepModesAndFacesAndSurface) {
    PartDocument doc(partRegistry());
    addBox(doc, "Plate", "40", "20", "10");
    doc.rebuild();
    const NamedShape s0 = doc.finalShape();
    const TopoReference plate = makeBodyReference(s0, "Plate").value();
    // Positive side of the YZ plane at x = 25: the right part, 15 mm wide.
    FeatureSpec spec{"SplitBody", "Right", "", {{"offset", "25"}}, {{"bodies", {plate}}}, {{"tool", "YZ"}, {"keep", "positive"}}, false};
    add(doc, spec);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Right").state, FeatureState::Ok) << messages(info(doc, "Right"));
    ASSERT_EQ(doc.bodies().size(), 1u);
    EXPECT_NEAR(doc.bodies()[0].volume, 15 * 200, 1e-6);
    ASSERT_TRUE(doc.setOption("Right", "keep", "negative").ok());
    doc.rebuild();
    EXPECT_NEAR(doc.bodies()[0].volume, 25 * 200, 1e-6);

    // Keep by faces: the part with the end face x = 40.
    ASSERT_TRUE(doc.setOption("Right", "keep", "faces").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Right").state, FeatureState::Error);  // no keepFaces
    ASSERT_TRUE(doc.setReferences("Right", "keepFaces", {refTo(s0, planarFace(s0.shape(), gp_Dir(1, 0, 0), 40))}).ok());
    doc.rebuild();
    ASSERT_EQ(info(doc, "Right").state, FeatureState::Ok) << messages(info(doc, "Right"));
    EXPECT_NEAR(doc.bodies()[0].volume, 15 * 200, 1e-6);

    // A cylindrical surface as the tool: the part inside is pi r^2 h.
    PartDocument d2(partRegistry());
    addBox(d2, "Block", "40", "40", "20");
    add(d2, sketchXY("Ring", [] {
            SketchBuilder b;
            b.fixedCircle("20", "20", "6");
            return b.build();
        }()));
    add(d2, {"Extrude", "Drum", "", {{"distance", "20"}}, {}, {{"mode", "newBody"}}, false, {{"sketch", "Ring"}}});
    d2.rebuild();
    ASSERT_EQ(info(d2, "Drum").state, FeatureState::Ok) << messages(info(d2, "Drum"));
    // The drum coincides with the block interior: split the block by the drum's cylindrical face.
    const NamedShape s2 = d2.finalShape();
    TopoReference blockRef, cylRef;
    for (std::size_t i = 0; i < s2.bodyCount(); ++i) {
        if (s2.bodyName(i) == "Block") blockRef = makeBodyReference(s2, "Block").value();
        else {
            for (TopExp_Explorer ex(s2.body(i), TopAbs_FACE); ex.More(); ex.Next())
                if (BRepAdaptor_Surface(TopoDS::Face(ex.Current())).GetType() == GeomAbs_Cylinder) cylRef = refTo(s2, ex.Current());
        }
    }
    add(d2, {"SplitBody", "Core", "", {}, {{"bodies", {blockRef}}, {"toolFaces", {cylRef}}}, {{"tool", "faces"}}, false});
    d2.rebuild();
    ASSERT_EQ(info(d2, "Core").state, FeatureState::Ok) << messages(info(d2, "Core"));
    std::vector<double> v;
    for (const auto& b : d2.bodies())
        if (b.name != "Drum") v.push_back(b.volume);
    std::sort(v.begin(), v.end());
    ASSERT_EQ(v.size(), 2u);
    EXPECT_NEAR(v[0], kPi * 36 * 20, 1e-5);
    EXPECT_NEAR(v[1], 40 * 40 * 20 - kPi * 36 * 20, 1e-5);
    // Surface tool: the face continued as a surface behaves the same.
    ASSERT_TRUE(d2.setOption("Core", "tool", "surface").ok());
    d2.rebuild();
    ASSERT_EQ(info(d2, "Core").state, FeatureState::Ok) << messages(info(d2, "Core"));
}

TEST(DocumentBodies2, SplitErrorsAreDiagnosed) {
    TwoBodies p;
    const TopoReference plate = bodyRef(p.doc, gp_Pnt(20, 10, 5));
    add(p.doc, {"SplitBody", "Miss", "", {{"offset", "500"}}, {{"bodies", {plate}}}, {{"tool", "YZ"}}, false});
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Miss").state, FeatureState::Error);
    EXPECT_NE(messages(info(p.doc, "Miss")).find("does not divide"), std::string::npos) << messages(info(p.doc, "Miss"));
    ASSERT_TRUE(p.doc.setOption("Miss", "tool", "faces").ok());
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Miss").state, FeatureState::Error);  // faces tool without faces
    ASSERT_TRUE(p.doc.setOption("Miss", "tool", "YZ").ok());
    ASSERT_TRUE(p.doc.setOption("Miss", "keep", "faces").ok());
    ASSERT_TRUE(p.doc.setParameter("Miss", "offset", "10").ok());
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Miss").state, FeatureState::Error);
    EXPECT_NE(messages(info(p.doc, "Miss")).find("keepFaces"), std::string::npos);
}

// ---------------------------------------------------------------- MoveBody

TEST(DocumentBodies2, MoveTranslateRotatePointsMateAndCopy) {
    TwoBodies p;
    PartDocument& doc = p.doc;
    const double v0 = totalVolume(doc);
    const TopoReference peg = bodyRef(doc, gp_Pnt(55, 10, 10));
    add(doc, {"MoveBody", "Lift", "", {{"dx", "0"}, {"dy", "0"}, {"dz", "5"}}, {{"bodies", {peg}}}, {{"mode", "translate"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Lift").state, FeatureState::Ok) << messages(info(doc, "Lift"));
    EXPECT_NEAR(totalVolume(doc), v0, 1e-6);
    EXPECT_NEAR(centreOf(bodyNear(doc.finalShape(), gp_Pnt(55, 10, 15))).Z(), 15.0, 1e-9);

    // Rotation of the peg by 90 degrees about the Z axis through the origin: (55,10) -> (-10,55).
    add(doc, {"MoveBody", "Turn", "", {{"angle", "90"}}, {{"bodies", {bodyRef(doc, gp_Pnt(55, 10, 15))}}},
              {{"mode", "rotate"}, {"axis", "Z"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Turn").state, FeatureState::Ok) << messages(info(doc, "Turn"));
    const gp_Pnt c = centreOf(bodyNear(doc.finalShape(), gp_Pnt(-10, 55, 15)));
    EXPECT_NEAR(c.X(), -10.0, 1e-9);
    EXPECT_NEAR(c.Y(), 55.0, 1e-9);

    // By a pair of points: the plate corner (0,0,0) goes to the vertex (0,0,30) -> peg stays; move the plate by +30 in z.
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape plate = bodyNear(s, gp_Pnt(20, 10, 5));
    TopoDS_Shape v1, v2;
    for (TopExp_Explorer ex(plate, TopAbs_VERTEX); ex.More(); ex.Next()) {
        const gp_Pnt q = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
        if (q.Distance(gp_Pnt(0, 0, 0)) < 1e-9) v1 = ex.Current();
        if (q.Distance(gp_Pnt(40, 20, 10)) < 1e-9) v2 = ex.Current();
    }
    ASSERT_FALSE(v1.IsNull());
    ASSERT_FALSE(v2.IsNull());
    add(doc, {"MoveBody", "ByPoints", "", {}, {{"bodies", {bodyRef(doc, gp_Pnt(20, 10, 5))}}, {"from", {refTo(s, v1)}}, {"to", {refTo(s, v2)}}},
              {{"mode", "points"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "ByPoints").state, FeatureState::Ok) << messages(info(doc, "ByPoints"));
    const gp_Pnt moved = centreOf(bodyNear(doc.finalShape(), gp_Pnt(60, 30, 15)));
    EXPECT_NEAR(moved.X(), 60.0, 1e-9);
    EXPECT_NEAR(moved.Y(), 30.0, 1e-9);
    EXPECT_NEAR(moved.Z(), 15.0, 1e-9);

    // A copy keeps the original: the plate is copied by 100 along Y.
    add(doc, {"MoveBody", "Copy", "", {{"dy", "100"}}, {{"bodies", {bodyRef(doc, gp_Pnt(60, 30, 15))}}}, {{"mode", "translate"}, {"copy", "true"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Copy").state, FeatureState::Ok) << messages(info(doc, "Copy"));
    EXPECT_EQ(doc.bodies().size(), 3u);
    EXPECT_NEAR(totalVolume(doc), v0 + 8000.0, 1e-6);
    // Zero move is refused with a reason.
    add(doc, {"MoveBody", "Nothing", "", {}, {{"bodies", {bodyRef(doc, gp_Pnt(60, 30, 15))}}}, {{"mode", "translate"}}, false});
    doc.rebuild();
    EXPECT_EQ(info(doc, "Nothing").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Nothing")).find("zero"), std::string::npos);
}

TEST(DocumentBodies2, MateMovesBodyOntoFaceAndFollowsDimension) {
    PartDocument doc(partRegistry());
    setVar(doc, "H", 10);
    addBox(doc, "Base", "40", "40", "H");
    add(doc, sketchXY("TopSketch", rectangle("60", "0", "10", "10")));
    add(doc, {"Extrude", "Cube", "", {{"distance", "10"}}, {}, {{"mode", "newBody"}}, false, {{"sketch", "TopSketch"}}});
    doc.rebuild();
    const NamedShape s = doc.finalShape();
    const TopoDS_Shape base = bodyNear(s, gp_Pnt(20, 20, 5));
    const TopoDS_Shape cube = bodyNear(s, gp_Pnt(65, 5, 5));
    const TopoReference top = refTo(s, planarFace(base, gp_Dir(0, 0, 1), 10));
    const TopoReference side = refTo(s, planarFace(cube, gp_Dir(1, 0, 0), 70));  // the face x = 70 turns to the base top
    add(doc, {"MoveBody", "Seat", "", {{"distance", "0"}},
              {{"bodies", {bodyRef(doc, gp_Pnt(65, 5, 5))}}, {"moveFace", {side}}, {"targetFace", {top}}},
              {{"mode", "mate"}, {"mate", "coincident"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Seat").state, FeatureState::Ok) << messages(info(doc, "Seat"));
    double lo[3], hi[3];
    boundsOf(bodyNear(doc.finalShape(), gp_Pnt(70, 5, 15)), lo, hi);
    EXPECT_NEAR(lo[2], 10.0, 1e-7);  // the cube stands on the top of the base
    EXPECT_NEAR(hi[2], 20.0, 1e-7);
    EXPECT_NEAR(totalVolume(doc), 40 * 40 * 10 + 1000.0, 1e-6);
    // Height of the base changes: the cube follows the face (the reference survives).
    setVar(doc, "H", 25);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Seat").state, FeatureState::Ok) << messages(info(doc, "Seat"));
    boundsOf(bodyNear(doc.finalShape(), gp_Pnt(70, 5, 30)), lo, hi);
    EXPECT_NEAR(lo[2], 25.0, 1e-7);
    // A mate with the face of the same body is refused.
    ASSERT_TRUE(doc.setReferences("Seat", "targetFace", {side}).ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Seat").state, FeatureState::Error);
}

// ---------------------------------------------------------------- ScaleBody

TEST(DocumentBodies2, ScaleUniformAndNonUniformMultiplyVolume) {
    TwoBodies p;
    PartDocument& doc = p.doc;
    const double v0 = totalVolume(doc);
    const TopoReference peg = bodyRef(doc, gp_Pnt(55, 10, 10));
    add(doc, {"ScaleBody", "Grow", "", {{"factor", "2"}}, {{"bodies", {peg}}}, {{"mode", "uniform"}, {"center", "bodyCentre"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Grow").state, FeatureState::Ok) << messages(info(doc, "Grow"));
    EXPECT_NEAR(totalVolume(doc), v0 - 2000.0 + 8 * 2000.0, 1e-5);  // the peg volume times 2^3
    const TopoDS_Shape grown = bodyNear(doc.finalShape(), gp_Pnt(55, 10, 10));
    EXPECT_NEAR(centreOf(grown).X(), 55.0, 1e-9);  // about its own centre

    // Non-uniform on the plate: kx = 2, ky = 0.5, kz = 3 about the origin: volume x 3. The viewport has meshed the
    // part before (polygons on triangulations on the edges): the stretched body must pass the validity check anyway.
    BRepMesh_IncrementalMesh(doc.finalShape().shape(), 0.1);
    add(doc, {"ScaleBody", "Stretch", "", {{"kx", "2"}, {"ky", "0.5"}, {"kz", "3"}},
              {{"bodies", {bodyRef(doc, gp_Pnt(20, 10, 5))}}}, {{"mode", "nonUniform"}, {"center", "origin"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Stretch").state, FeatureState::Ok) << messages(info(doc, "Stretch"));
    double lo[3], hi[3];
    boundsOf(bodyNear(doc.finalShape(), gp_Pnt(40, 5, 15)), lo, hi);
    EXPECT_NEAR(hi[0], 80.0, 1e-6);
    EXPECT_NEAR(hi[1], 10.0, 1e-6);
    EXPECT_NEAR(hi[2], 30.0, 1e-6);
    EXPECT_NEAR(totalVolume(doc), 8 * 2000.0 + 3 * 8000.0, 1e-4);
    // Copy keeps the original.
    add(doc, {"ScaleBody", "Small", "", {{"factor", "0.5"}}, {{"bodies", {bodyRef(doc, gp_Pnt(40, 5, 15))}}},
              {{"mode", "uniform"}, {"center", "origin"}, {"copy", "true"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Small").state, FeatureState::Ok) << messages(info(doc, "Small"));
    EXPECT_EQ(doc.bodies().size(), 3u);
    EXPECT_NEAR(totalVolume(doc), 8 * 2000.0 + 3 * 8000.0 + 24000.0 / 8.0, 1e-4);
    // Errors: a factor of zero or a negative one.
    ASSERT_TRUE(doc.setParameter("Small", "factor", "-1").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Small").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Small")).find("scale factors"), std::string::npos) << messages(info(doc, "Small"));
}

TEST(DocumentBodies2, ScaleOfBodyWithCosmeticThreadIsRefusedInPlace) {
    PartDocument doc(partRegistry());
    addBox(doc, "Block", "40", "40", "20");
    doc.rebuild();
    const NamedShape s0 = doc.finalShape();
    FeatureSpec hole{"HoleWizard", "Tap", "", {{"x", "20"}, {"y", "20"}, {"z", "20"}}, {{"face", {refTo(s0, planarFace(s0.shape(), gp_Dir(0, 0, 1), 20))}}},
                     {{"kind", "tapped"}}, false};
    add(doc, hole);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Tap").state, FeatureState::Ok) << messages(info(doc, "Tap"));
    ASSERT_FALSE(threadsOf(doc.finalShape()).empty());
    add(doc, {"ScaleBody", "Big", "", {{"factor", "2"}}, {{"bodies", {bodyRef(doc, gp_Pnt(20, 20, 10))}}}, {{"center", "origin"}}, false});
    doc.rebuild();
    EXPECT_EQ(info(doc, "Big").state, FeatureState::Error);
    EXPECT_NE(messages(info(doc, "Big")).find("cosmetic thread"), std::string::npos) << messages(info(doc, "Big"));
    // A scaled copy is allowed.
    ASSERT_TRUE(doc.setOption("Big", "copy", "true").ok());
    doc.rebuild();
    EXPECT_EQ(info(doc, "Big").state, FeatureState::Ok) << messages(info(doc, "Big"));
    // Move keeps the thread and puts its entry and axis on the new place.
    ASSERT_TRUE(doc.removeFeature("Big").ok());
    add(doc, {"MoveBody", "Away", "", {{"dx", "100"}, {"dy", "0"}, {"dz", "0"}}, {{"bodies", {bodyRef(doc, gp_Pnt(20, 20, 10))}}}, {{"mode", "translate"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Away").state, FeatureState::Ok) << messages(info(doc, "Away"));
    const auto threads = threadsOf(doc.finalShape());
    ASSERT_EQ(threads.size(), 1u);
    EXPECT_NEAR(threads[0].thread.entry.X(), 120.0, 1e-9);
}

// ---------------------------------------------------------------- MirrorPart

TEST(DocumentBodies2, MirrorPartKeepsVolumeAndFlipsOrientation) {
    TwoBodies p;
    PartDocument& doc = p.doc;
    const NamedShape before = doc.finalShape();
    const double v0 = totalVolume(doc);
    EXPECT_EQ(doc.orientationSign(), 1);
    add(doc, {"MirrorPart", "Opposite", "", {}, {}, {{"plane", "YZ"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Opposite").state, FeatureState::Ok) << messages(info(doc, "Opposite"));
    EXPECT_NEAR(totalVolume(doc), v0, 1e-6);  // the volume of the mirror part equals the original
    EXPECT_EQ(doc.orientationSign(), -1);     // the sign of the orientation changes
    EXPECT_EQ(info(doc, "Opposite").orientation, -1);
    EXPECT_EQ(doc.bodies().size(), 2u);
    // Independent chirality check: the triple of edge vectors from the corner (0,0,0) of the plate,
    // found in the result by the element names, has the opposite determinant.
    const NamedShape after = doc.finalShape();
    auto corner = [&](const NamedShape& s, const gp_Pnt& q) {
        for (std::size_t i = 0; i < before.count(ElementKind::Vertex); ++i) {
            const gp_Pnt o = BRep_Tool::Pnt(TopoDS::Vertex(before.element(ElementKind::Vertex, i)));
            if (o.Distance(q) < 1e-9) {
                auto j = s.find(ElementKind::Vertex, before.record(ElementKind::Vertex, i).name);
                EXPECT_TRUE(j.has_value());
                return j ? BRep_Tool::Pnt(TopoDS::Vertex(s.element(ElementKind::Vertex, *j))) : gp_Pnt();
            }
        }
        ADD_FAILURE() << "no corner";
        return gp_Pnt();
    };
    auto det = [](const gp_Pnt& o, const gp_Pnt& a, const gp_Pnt& b, const gp_Pnt& c) {
        return gp_Vec(o, a).Dot(gp_Vec(o, b).Crossed(gp_Vec(o, c)));
    };
    const gp_Pnt o(0, 0, 0), a(40, 0, 0), b(0, 20, 0), c(0, 0, 10);
    const double d0 = det(corner(before, o), corner(before, a), corner(before, b), corner(before, c));
    const double d1 = det(corner(after, o), corner(after, a), corner(after, b), corner(after, c));
    EXPECT_NEAR(d0, 8000.0, 1e-9);
    EXPECT_NEAR(d1, -8000.0, 1e-9);
    // Two mirrors: the original orientation.
    add(doc, {"MirrorPart", "Back", "", {}, {}, {{"plane", "XZ"}}, false});
    doc.rebuild();
    EXPECT_EQ(doc.orientationSign(), 1);
    EXPECT_NEAR(totalVolume(doc), v0, 1e-6);
    // Suppressing the mirror gives back the original.
    ASSERT_TRUE(doc.setSuppressed("Back", true).ok());
    doc.rebuild();
    EXPECT_EQ(doc.orientationSign(), -1);
}

TEST(DocumentBodies2, MirrorPartAsConfigurationOfTheTable) {
    PartDocument doc(partRegistry());
    setVar(doc, "W", 30);
    addBox(doc, "Bracket", "W", "20", "10");
    add(doc, {"MirrorPart", "Mirror", "", {}, {}, {{"plane", "YZ"}}, true});  // suppressed: the left-hand part is the base
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Suppression, "Mirror"}};
    t.rows = {{"РЦ.080.00.010", "Кронштейн", {"1"}}, {"-01", "Кронштейн левый", {"0"}}};
    ASSERT_TRUE(doc.setConfigurationTable(t).ok());
    doc.rebuild();
    EXPECT_EQ(doc.orientationSign(), 1);
    ASSERT_TRUE(doc.activateConfiguration("-01").ok());
    doc.rebuild();
    EXPECT_EQ(doc.orientationSign(), -1);  // the opposite-hand execution (GOST 2.113): the mirror is on
    EXPECT_EQ(doc.configurationDesignation(1), "РЦ.080.00.010-01");
    EXPECT_NEAR(centreOf(doc.finalShape().shape()).X(), -15.0, 1e-9);
    EXPECT_NEAR(totalVolume(doc), 30 * 20 * 10, 1e-9);
    ASSERT_TRUE(doc.activateConfiguration("").ok());
    doc.rebuild();
    EXPECT_NEAR(centreOf(doc.finalShape().shape()).X(), 15.0, 1e-9);
}

// ---------------------------------------------------------------- derived parts

namespace {

// Source part: plate L x 20 x 10 and a peg 10 x 10 x 20 beside it.
std::string sourceJson(double L, bool withChamfer = false) {
    TwoBodies p;
    setVar(p.doc, "L", L);
    p.doc.rebuild();
    (void)withChamfer;
    return p.doc.toJson().value();
}

}  // namespace

TEST(DocumentBodies2, SaveBodiesAsPartCreatesDerivedPartLinkedToTheSource) {
    TwoBodies p;
    auto derived = p.doc.saveBodiesAsPart({"Plate"}, "Пластина");
    ASSERT_TRUE(derived.ok()) << derived.error().message;
    PartDocument& d = derived.value();
    ASSERT_EQ(d.bodies().size(), 1u);
    EXPECT_NEAR(d.bodies()[0].volume, 40 * 20 * 10, 1e-6);
    EXPECT_EQ(d.properties().name, "Пластина");
    ASSERT_EQ(d.derivedSources().size(), 1u);
    const auto src = d.derivedSources()[0];
    EXPECT_TRUE(src.error.empty()) << src.error;
    EXPECT_EQ(src.bodies.size(), 2u);
    EXPECT_EQ(src.usedBy, std::vector<std::string>{"DerivedPart001"});
    // The link: a new version of the source part (L = 60) reaches the derived part.
    const std::string next = sourceJson(60);
    auto changed = d.updateDerivedSource("Source001", next);
    ASSERT_TRUE(changed.ok()) << changed.error().message;
    EXPECT_TRUE(changed.value());
    d.rebuild();
    EXPECT_NEAR(d.bodies()[0].volume, 60 * 20 * 10, 1e-6);
    EXPECT_EQ(d.derivedSources()[0].source.revision, 2u);
    // The same content again is no change.
    auto same = d.updateDerivedSource("Source001", next);
    ASSERT_TRUE(same.ok());
    EXPECT_FALSE(same.value());
    // Undo returns the old source.
    ASSERT_TRUE(d.undo().ok());
    EXPECT_NEAR(d.bodies()[0].volume, 40 * 20 * 10, 1e-6);
    ASSERT_TRUE(d.redo().ok());
    EXPECT_NEAR(d.bodies()[0].volume, 60 * 20 * 10, 1e-6);
    // Errors.
    EXPECT_FALSE(p.doc.saveBodiesAsPart({"Nothing"}, "x").ok());
    EXPECT_FALSE(d.updateDerivedSource("Source001", "not json").ok());
    EXPECT_FALSE(d.updateDerivedSource("SourceNo", next).ok());
    EXPECT_FALSE(d.removeDerivedSource("Source001").ok());  // used by DerivedPart001
}

TEST(DocumentBodies2, DerivedPartScaleMirrorAndNamesFollowTheSource) {
    TwoBodies p;
    auto derived = p.doc.saveBodiesAsPart({"Plate"}, "Пластина");
    ASSERT_TRUE(derived.ok()) << derived.error().message;
    PartDocument& d = derived.value();
    // A chamfer of the plate edge along Y at x = 40, z = 10 refers to the derived edge by name.
    d.rebuild();
    NamedShape s = d.finalShape();
    const TopoDS_Shape edge = singleLine(s.shape(), 1, 40, 10);
    ASSERT_FALSE(edge.IsNull());
    add(d, {"Chamfer", "Edge", "", {{"distance", "2"}}, {{"edges", {refTo(s, edge)}}}, {}, false});
    d.rebuild();
    ASSERT_EQ(info(d, "Edge").state, FeatureState::Ok) << messages(info(d, "Edge"));
    EXPECT_NEAR(d.bodies()[0].volume, 8000 - chamferLoss(2, 20), 1e-6);
    // The source grows: the chamfer follows its edge (length along Y is still 20, the edge moved to x = 60).
    ASSERT_TRUE(d.updateDerivedSource("Source001", sourceJson(60)).value());
    d.rebuild();
    ASSERT_EQ(info(d, "Edge").state, FeatureState::Ok) << messages(info(d, "Edge"));
    EXPECT_NEAR(d.bodies()[0].volume, 60 * 20 * 10 - chamferLoss(2, 20), 1e-6);
    ASSERT_TRUE(d.removeFeature("Edge").ok());

    // Scale 2: volume x 8; mirror about YZ: the same volume, orientation -1; both at once.
    ASSERT_TRUE(d.setParameter("DerivedPart001", "scale", "2").ok());
    d.rebuild();
    EXPECT_NEAR(d.bodies()[0].volume, 8.0 * 60 * 20 * 10, 1e-4);
    ASSERT_TRUE(d.setParameter("DerivedPart001", "scale", "1").ok());
    EXPECT_EQ(d.orientationSign(), 1);
    ASSERT_TRUE(d.setOption("DerivedPart001", "mirror", "YZ").ok());
    d.rebuild();
    ASSERT_EQ(info(d, "DerivedPart001").state, FeatureState::Ok) << messages(info(d, "DerivedPart001"));
    EXPECT_NEAR(d.bodies()[0].volume, 60 * 20 * 10, 1e-6);
    EXPECT_EQ(d.orientationSign(), -1);
    EXPECT_NEAR(centreOf(d.finalShape().shape()).X(), -30.0, 1e-9);
    // Placement.
    ASSERT_TRUE(d.setParameter("DerivedPart001", "dz", "7").ok());
    d.rebuild();
    EXPECT_NEAR(centreOf(d.finalShape().shape()).Z(), 12.0, 1e-9);
}

TEST(DocumentBodies2, DerivedPartIntoAHostPart) {
    TwoBodies src;
    PartDocument host(partRegistry());
    addBox(host, "Host", "100", "100", "10");
    auto id = host.addDerivedSource({"", "plate.json", src.doc.toJson().value(), "", 1, 0});
    ASSERT_TRUE(id.ok()) << id.error().message;
    // As a separate body, shifted onto the host (the plate is 40 x 20 x 10: overlaps 5 mm into the host).
    add(host, {"DerivedPart", "Ins", "", {{"dz", "5"}, {"dx", "10"}, {"dy", "10"}}, {},
               {{"sourcePart", id.value()}, {"bodies", "Plate"}, {"mode", "newBody"}}, false});
    host.rebuild();
    ASSERT_EQ(info(host, "Ins").state, FeatureState::Ok) << messages(info(host, "Ins"));
    EXPECT_EQ(host.bodies().size(), 2u);
    // Union with the host: the plate's lower half (z 5..10) overlaps the host: V = 100000 + 8000 - overlap(40*20*5).
    ASSERT_TRUE(host.setOption("Ins", "mode", "boss").ok());
    host.rebuild();
    ASSERT_EQ(info(host, "Ins").state, FeatureState::Ok) << messages(info(host, "Ins"));
    EXPECT_EQ(host.bodies().size(), 1u);
    EXPECT_NEAR(totalVolume(host), 100 * 100 * 10 + 8000 - 40 * 20 * 5, 1e-5);
    // Cut: the plate region leaves a pocket 5 mm deep (z 5..10).
    ASSERT_TRUE(host.setOption("Ins", "mode", "cut").ok());
    host.rebuild();
    ASSERT_EQ(info(host, "Ins").state, FeatureState::Ok) << messages(info(host, "Ins"));
    EXPECT_NEAR(totalVolume(host), 100 * 100 * 10 - 40 * 20 * 5, 1e-5);
    // Errors: unknown body, bad scale, no source.
    ASSERT_TRUE(host.setOption("Ins", "bodies", "Gear").ok());
    host.rebuild();
    EXPECT_EQ(info(host, "Ins").state, FeatureState::Error);
    EXPECT_NE(messages(info(host, "Ins")).find("no body 'Gear'"), std::string::npos) << messages(info(host, "Ins"));
    ASSERT_TRUE(host.setOption("Ins", "bodies", "Plate").ok());
    ASSERT_TRUE(host.setParameter("Ins", "scale", "0").ok());
    host.rebuild();
    EXPECT_EQ(info(host, "Ins").state, FeatureState::Error);
    ASSERT_TRUE(host.setParameter("Ins", "scale", "1").ok());
    ASSERT_TRUE(host.setOption("Ins", "sourcePart", "Nowhere").ok());
    host.rebuild();
    EXPECT_EQ(info(host, "Ins").state, FeatureState::Error);
    EXPECT_NE(messages(info(host, "Ins")).find("no source part"), std::string::npos);
    EXPECT_FALSE(host.setOption("Ins", "sourcePart", "a\nb").ok());  // a free-text option is one line
    EXPECT_FALSE(host.setOption("Ins", "mirror", "ZZ").ok());
}

// ---------------------------------------------------------------- format v14

TEST(DocumentBodies2, FormatV14SaveOpenRebuildKeepsVolumeAndOrientation) {
    TwoBodies p;
    // Without A6 content the document keeps its old version.
    EXPECT_EQ(json::parse(p.doc.toJson().value()).at("version"), 3);
    const NamedShape s = p.doc.finalShape();
    add(p.doc, {"SplitBody", "Cut", "", {{"offset", "10"}}, {{"bodies", {bodyRef(p.doc, gp_Pnt(20, 10, 5))}}}, {{"tool", "YZ"}}, false});
    add(p.doc, {"MirrorPart", "Opposite", "", {}, {}, {{"plane", "YZ"}}, false});
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Opposite").state, FeatureState::Ok) << messages(info(p.doc, "Opposite"));
    auto derived = p.doc.saveBodiesAsPart({}, "all");
    ASSERT_TRUE(derived.ok()) << derived.error().message;
    for (PartDocument* doc : {&p.doc, &derived.value()}) {
        const double v = totalVolume(*doc);
        const std::size_t bodies = doc->bodies().size();
        const int sign = doc->orientationSign();
        for (bool cache : {false, true}) {
            auto text = doc->toJson({.includeCache = cache});
            ASSERT_TRUE(text.ok()) << text.error().message;
            EXPECT_EQ(json::parse(text.value()).at("version"), 14);
            RebuildReport report;
            auto loaded = PartDocument::fromJson(text.value(), partRegistry(), &report);
            ASSERT_TRUE(loaded.ok()) << loaded.error().message;
            EXPECT_NEAR(totalVolume(loaded.value()), v, 1e-6) << cache;
            EXPECT_EQ(loaded.value().bodies().size(), bodies);
            EXPECT_EQ(loaded.value().orientationSign(), sign) << cache;
            if (cache) EXPECT_FALSE(report.fromCache.empty());
            // Same topology: faces, edges and vertices.
            const NamedShape a = doc->finalShape(), b = loaded.value().finalShape();
            for (ElementKind k : {ElementKind::Face, ElementKind::Edge, ElementKind::Vertex}) EXPECT_EQ(a.count(k), b.count(k));
        }
    }
    // A newer file is refused.
    auto j = json::parse(p.doc.toJson().value());
    j["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
    // Version 14 is the value of kFormatVersion.
    EXPECT_GE(PartDocument::kFormatVersion, 14);
}

TEST(DocumentBodies2, UndoRedoOfDerivedSourcesAndDeterministicRebuild) {
    TwoBodies src;
    PartDocument host(partRegistry());
    addBox(host, "Host", "50", "50", "10");
    host.rebuild();
    ASSERT_TRUE(host.derivedSources().empty());
    auto id = host.addDerivedSource({"", "plate.json", src.doc.toJson().value(), "", 1, 0});
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(id.value(), "Source001");
    EXPECT_EQ(host.derivedSources().size(), 1u);
    ASSERT_TRUE(host.undo().ok());
    EXPECT_TRUE(host.derivedSources().empty());
    ASSERT_TRUE(host.redo().ok());
    EXPECT_EQ(host.derivedSources().size(), 1u);
    // Two builds of the same part give the same volume (the result does not depend on the order of work).
    add(host, {"DerivedPart", "Ins", "", {{"dx", "60"}}, {}, {{"sourcePart", "Source001"}}, false});
    host.rebuild();
    const double v = totalVolume(host);
    auto again = PartDocument::fromJson(host.toJson().value(), partRegistry());
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_NEAR(totalVolume(again.value()), v, 1e-9);
    EXPECT_NEAR(v, 50 * 50 * 10 + 8000 + 2000, 1e-6);
    // A source with a configuration of its own.
    EXPECT_FALSE(host.setDerivedSourceConfiguration("Source001", "-77").ok());
    EXPECT_FALSE(host.addDerivedSource({"Source001", "dup", src.doc.toJson().value(), "", 1, 0}).ok());
    EXPECT_FALSE(host.addDerivedSource({"", "bad", "{}", "", 1, 0}).ok());
    EXPECT_FALSE(host.addDerivedSource({"1x", "bad", src.doc.toJson().value(), "", 1, 0}).ok());
}
