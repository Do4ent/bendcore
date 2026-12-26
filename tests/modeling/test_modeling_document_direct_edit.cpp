// Прямое редактирование в дереве (PART_LEVEL2_PLAN, B5): операции — обычные узлы, ссылки на грани переживают
// перестроение, импортированное тело (ImportBody, STEP) редактируется так же; файл v21. Эталоны — формулы:
// объём a^2 (a+d), a^3 (1 + tan(phi)/2), a^3 - (1 - pi/4) r^2 L, цилиндр pi r^2 h.
// Сценарий «изменили размер → перестроение сохранило зависимые операции»: переменные L, D, угол.

#include "modeling_document_test_util.hpp"

#include <bendcore/kernel/step_io.hpp>

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>

#include <nlohmann/json.hpp>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

bool built(const PartDocument& doc, const std::string& id) {
    const FeatureState st = info(doc, id).state;
    return st == FeatureState::Ok || st == FeatureState::Warning;
}

std::string base64(const std::string& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    unsigned val = 0;
    int bits = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        bits += 8;
        while (bits >= 0) {
            out.push_back(t[(val >> bits) & 0x3F]);
            bits -= 6;
        }
    }
    if (bits > -6) out.push_back(t[((val << 8) >> (bits + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

std::string stepOf(const TopoDS_Shape& s) {
    auto text = bendcore::kernel::writeStep(bendcore::kernel::Shape(s));
    EXPECT_TRUE(text.ok());
    return text.ok() ? text.value() : std::string();
}

std::string importBody(PartDocument& doc, const TopoDS_Shape& s) {
    FeatureSpec spec;
    spec.type = "ImportBody";
    spec.id = "Import";
    spec.options = {{"format", "step"}, {"data", base64(stepOf(s))}};
    return add(doc, spec);
}

NamedShape finalOf(const PartDocument& doc) { return doc.finalShape(); }

TopoReference faceRef(const PartDocument& doc, gp_Dir n, double d) {
    NamedShape s = finalOf(doc);
    return refTo(s, planarFace(s.shape(), n, d));
}

}  // namespace

TEST(DirectEditDocument, DeleteFilletFollowsTheBoxSizes) {
    PartDocument doc(partRegistry());
    setVar(doc, "L", 20);
    setVar(doc, "W", 10);
    setVar(doc, "H", 10);
    add(doc, {"Box", "Base", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
    doc.rebuild();
    NamedShape box = finalOf(doc);
    const TopoReference edge = refTo(box, singleLine(box.shape(), 1, 20, 10));  // the edge x = L, z = H along Y
    add(doc, {"Fillet", "Round", "", {{"radius", "1.5"}}, {{"edges", {edge}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Round")) << messages(info(doc, "Round"));
    NamedShape rounded = finalOf(doc);
    TopoDS_Shape cyl;
    for (TopExp_Explorer ex(rounded.shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(ex.Current()), false);
        if (s.GetType() == GeomAbs_Cylinder) cyl = ex.Current();
    }
    ASSERT_FALSE(cyl.IsNull());
    add(doc, {"DeleteFaceHeal", "Heal", "", {}, {{"faces", {refTo(rounded, cyl)}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Heal")) << messages(info(doc, "Heal"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 20.0 * 10 * 10, 1e-6);
    setVar(doc, "L", 35);
    setVar(doc, "H", 12);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Round")) << messages(info(doc, "Round"));
    ASSERT_TRUE(built(doc, "Heal")) << messages(info(doc, "Heal"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 35.0 * 10 * 12, 1e-6);
}

TEST(DirectEditDocument, OffsetFacesAndMoveFaceKeepTheirReferences) {
    PartDocument doc(partRegistry());
    setVar(doc, "D", 3);
    setVar(doc, "A", 10);
    add(doc, {"Box", "Base", "", {{"length", "A"}, {"width", "A"}, {"height", "A"}}, {}, {}, false});
    doc.rebuild();
    add(doc, {"OffsetFaces", "Grow", "", {{"distance", "D"}}, {{"faces", {faceRef(doc, gp_Dir(0, 0, 1), 10)}}}, {}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Grow")) << messages(info(doc, "Grow"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 10.0 * 10 * 13, 1e-6);
    // The moved face is the one that the next node refers to: move it up by 2 more.
    add(doc, {"MoveFace", "Lift", "", {{"distance", "2"}}, {{"faces", {faceRef(doc, gp_Dir(0, 0, 1), 13)}}}, {{"kind", "translate"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Lift")) << messages(info(doc, "Lift"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 10.0 * 10 * 15, 1e-6);
    setVar(doc, "D", 5);
    setVar(doc, "A", 12);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Lift")) << messages(info(doc, "Lift"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 12.0 * 12 * 19, 1e-6);
}

TEST(DirectEditDocument, RotateSideFaceAboutAnEdge) {
    PartDocument doc(partRegistry());
    setVar(doc, "phi", 20);
    add(doc, {"Box", "Base", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    doc.rebuild();
    NamedShape box = finalOf(doc);
    const TopoReference face = refTo(box, planarFace(box.shape(), gp_Dir(1, 0, 0), 10));
    const TopoReference axis = refTo(box, singleLine(box.shape(), 1, 10, 0));  // the bottom edge of that face
    add(doc, {"MoveFace", "Tilt", "", {{"angle", "phi"}}, {{"faces", {face}}, {"axisEdge", {axis}}}, {{"kind", "rotate"}, {"axis", "edge"}}, false});
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tilt")) << messages(info(doc, "Tilt"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 1000.0 * (1.0 + std::tan(20.0 * kPi / 180.0) / 2.0), 1e-5);
    setVar(doc, "phi", 30);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Tilt")) << messages(info(doc, "Tilt"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 1000.0 * (1.0 + std::tan(30.0 * kPi / 180.0) / 2.0), 1e-5);
}

TEST(DirectEditDocument, ImportedBodyRecognisedHoleBecomesAnEditableNode) {
    const double a = 30.0;
    TopoDS_Shape cube = BRepPrimAPI_MakeBox(a, a, a).Shape();
    TopoDS_Shape drill = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(15, 15, 18), gp::DZ()), 4.0, 12.0).Shape();
    TopoDS_Shape part = BRepAlgoAPI_Cut(cube, drill).Shape();
    PartDocument doc(partRegistry());
    importBody(doc, part);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Import")) << messages(info(doc, "Import"));
    auto list = doc.recognizedElements();
    ASSERT_TRUE(list.ok()) << list.error().message;
    ASSERT_EQ(list.value().size(), 1u);
    const RecognizedInfo& hole = list.value()[0];
    EXPECT_EQ(hole.kind, "hole");
    EXPECT_NEAR(hole.diameter, 8.0, 1e-6);
    EXPECT_NEAR(hole.depth, 12.0, 1e-6);
    EXPECT_EQ(hole.bottom, "flat");
    auto id = doc.convertRecognized(hole.id);
    ASSERT_TRUE(id.ok()) << id.error().message;
    doc.rebuild();
    ASSERT_TRUE(built(doc, id.value())) << messages(info(doc, id.value()));
    EXPECT_NEAR(volume(finalOf(doc).shape()), volume(part), 1e-6);
    // Edit the number: the hole becomes 10 mm wide and 5 deep.
    ASSERT_TRUE(doc.setParameter(id.value(), "diameter", "10").ok());
    ASSERT_TRUE(doc.setParameter(id.value(), "depth", "5").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, id.value())) << messages(info(doc, id.value()));
    EXPECT_NEAR(volume(finalOf(doc).shape()), a * a * a - kPi * 25.0 * 5.0, 1e-5);
    // The file: version 21, round trip.
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_EQ(json::parse(text.value()).at("version").get<int>(), 21);
    auto back = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_NEAR(volume(back.value().finalShape().shape()), a * a * a - kPi * 25.0 * 5.0, 1e-5);
    json newer = json::parse(text.value());
    newer["version"] = PartDocument::kFormatVersion + 1;
    EXPECT_FALSE(PartDocument::fromJson(newer.dump(), partRegistry()).ok());
}

TEST(DirectEditDocument, ImportedFilletRadiusAndTopologyRefusal) {
    TopoDS_Shape cube = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    PartDocument plain(partRegistry());
    importBody(plain, cube);
    plain.rebuild();
    add(plain, {"Fillet", "Round", "", {{"radius", "1"}}, {{"edges", {refTo(finalOf(plain), singleLine(finalOf(plain).shape(), 1, 10, 10))}}}, {}, false});
    plain.rebuild();
    ASSERT_TRUE(built(plain, "Round")) << messages(info(plain, "Round"));
    // Imported body with a fillet: the recognition gives the radius.
    PartDocument doc(partRegistry());
    importBody(doc, finalOf(plain).shape());
    doc.rebuild();
    auto list = doc.recognizedElements();
    ASSERT_TRUE(list.ok());
    ASSERT_EQ(list.value().size(), 1u);
    EXPECT_EQ(list.value()[0].kind, "fillet");
    EXPECT_NEAR(list.value()[0].radius, 1.0, 1e-6);
    auto id = doc.convertRecognized(list.value()[0].id);
    ASSERT_TRUE(id.ok()) << id.error().message;
    ASSERT_TRUE(doc.setParameter(id.value(), "radius", "2.5").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, id.value())) << messages(info(doc, id.value()));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 1000.0 - filletLoss(2.5, 10), 1e-6);

    // A move that changes the topology names the faces.
    TopoDS_Shape plate = BRepPrimAPI_MakeBox(20, 20, 5).Shape();
    TopoDS_Shape boss = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(10, 10, 5), gp::DZ()), 3.0, 4.0).Shape();
    PartDocument moved(partRegistry());
    importBody(moved, BRepAlgoAPI_Fuse(plate, boss).Shape());
    moved.rebuild();
    const TopoReference around = faceRef(moved, gp_Dir(0, 0, 1), 5);
    add(moved, {"MoveFace", "Up", "", {{"distance", "8"}}, {{"faces", {around}}}, {{"kind", "translate"}, {"direction", "Z"}}, false});
    moved.rebuild();
    const FeatureInfo up = info(moved, "Up");
    EXPECT_EQ(up.state, FeatureState::Error);
    const std::string msg = messages(up);
    EXPECT_NE(msg.find("topology change is not supported for this face; faces: "), std::string::npos) << msg;
}

TEST(DirectEditDocument, FaceDimensionNodeSetsTheMeasure) {
    PartDocument doc(partRegistry());
    importBody(doc, BRepPrimAPI_MakeBox(10, 10, 10).Shape());
    doc.rebuild();
    NamedShape box = finalOf(doc);
    FeatureSpec dim;
    dim.type = "FaceDimension";
    dim.id = "Dim";
    dim.parameters = {{"value", "16"}};
    dim.references = {{"fixed", {refTo(box, planarFace(box.shape(), gp_Dir(0, 0, -1), 0))}},
                      {"moved", {refTo(box, planarFace(box.shape(), gp_Dir(0, 0, 1), 10))}}};
    dim.options = {{"kind", "distance"}};
    add(doc, dim);
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Dim")) << messages(info(doc, "Dim"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 1600.0, 1e-6);
    ASSERT_TRUE(doc.setParameter("Dim", "value", "7").ok());
    doc.rebuild();
    ASSERT_TRUE(built(doc, "Dim")) << messages(info(doc, "Dim"));
    EXPECT_NEAR(volume(finalOf(doc).shape()), 700.0, 1e-6);
}

TEST(DirectEditDocument, OlderDocumentsKeepTheirVersion) {
    PartDocument doc(partRegistry());
    add(doc, {"Box", "Base", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    doc.rebuild();
    auto text = doc.toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_LT(json::parse(text.value()).at("version").get<int>(), 21);
    EXPECT_GE(PartDocument::kFormatVersion, 21);
}
