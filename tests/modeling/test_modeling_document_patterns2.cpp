// Массивы уровня 2 в документе детали (этап A5): по кривой, по точкам эскиза, по таблице,
// заполнение области, вариационный; пропуск и зеркальные экземпляры у линейного, кругового и
// телесных массивов. Каждая модель перестраивается при изменении размера; объём — по формуле
// n × объём экземпляра, координаты — по формулам; файл v13 читается и перестраивается.

#include "modeling_document_test_util.hpp"
#include "reference_parts.hpp"

#include <BRep_Tool.hxx>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <map>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;
using namespace bendcore::modeling::refparts;

namespace {

double cyl(double d, double h) { return kPi * d * d / 4.0 * h; }

FeatureTable table(std::vector<std::string> columns, std::vector<std::vector<std::string>> rows) {
    return FeatureTable{std::move(columns), std::move(rows)};
}

FeatureTable indexTable(std::vector<std::string> indices) {
    std::vector<std::vector<std::string>> rows;
    for (auto& i : indices) rows.push_back({std::move(i)});
    return table({"index"}, std::move(rows));
}

std::vector<std::pair<double, double>> holeCentres(const TopoDS_Shape& s) {
    std::vector<std::pair<double, double>> out;
    for (const auto& c : cylinderFaces(s)) out.emplace_back(c.location.X(), c.location.Y());
    std::sort(out.begin(), out.end());
    return out;
}

bool has(const std::vector<std::pair<double, double>>& v, double x, double y, double tol = 1e-5) {
    return std::any_of(v.begin(), v.end(), [&](const auto& c) { return std::abs(c.first - x) < tol && std::abs(c.second - y) < tol; });
}

// Plate L x W x H with a through hole d = 6 at (10, 10) as the seed feature "Seed" (a Cut tool).
struct Plate {
    PartDocument doc{partRegistry()};
    TopoReference top;
    double l, w, h;

    Plate(double l_ = 100, double w_ = 60, double h_ = 10) : l(l_), w(w_), h(h_) {
        setVar(doc, "L", l);
        setVar(doc, "W", w);
        setVar(doc, "H", h);
        add(doc, {"Box", "Body", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
        NamedShape s = built(doc);
        top = refTo(s, planarFace(s.shape(), gp::DZ(), h));
        add(doc, {"HoleWizard", "Seed", "", {{"diameter", "6"}, {"x", "10"}, {"y", "10"}, {"z", "H"}}, {{"face", {top}}},
                  {{"kind", "plain"}, {"source", "free"}, {"end", "through"}}, false});
    }
    double vol() { return volume(built(doc).shape()); }
    FeatureSpec pattern(const std::string& type, const std::string& id, std::map<std::string, std::string> params,
                        std::map<std::string, std::string> options) const {
        FeatureSpec s;
        s.type = type;
        s.id = id;
        s.parameters = std::move(params);
        s.options = std::move(options);
        s.links = {{"feature", "Seed"}};
        return s;
    }
};

}  // namespace

TEST(DocumentPatterns2, SkipAndMirrorOfLinearAndCircularPatterns) {
    Plate p;
    FeatureSpec lin = p.pattern("LinearPattern", "Row", {{"count1", "5"}, {"spacing1", "20"}}, {{"direction1", "X"}});
    lin.tables["skip"] = indexTable({"2", "4"});
    add(p.doc, lin);
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Row").state, FeatureState::Ok) << messages(info(p.doc, "Row"));
    EXPECT_NEAR(p.vol(), 100 * 60 * 10 - 3 * cyl(6, 10), 1e-5);
    auto c = holeCentres(p.doc.finalShape().shape());
    EXPECT_TRUE(has(c, 10, 10) && has(c, 30, 10) && has(c, 70, 10));
    EXPECT_FALSE(has(c, 50, 10) || has(c, 90, 10));

    // Пропускаемый номер — выражение: следует за переменной.
    setVar(p.doc, "K", 2);
    ASSERT_TRUE(p.doc.setTable("Row", "skip", indexTable({"K", "K + 2"})).ok());
    EXPECT_NEAR(p.vol(), 100 * 60 * 10 - 3 * cyl(6, 10), 1e-5);  // пропуск 2 и 4
    setVar(p.doc, "K", 1);  // пропуск 1 и 3
    p.doc.rebuild();
    c = holeCentres(p.doc.finalShape().shape());
    EXPECT_FALSE(has(c, 30, 10) || has(c, 70, 10));
    EXPECT_TRUE(has(c, 50, 10) && has(c, 90, 10));

    // Пропуск самого исходного экземпляра — диагностированная ошибка.
    ASSERT_TRUE(p.doc.setTable("Row", "skip", indexTable({"0"})).ok());
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Row").state, FeatureState::Error);
    EXPECT_NE(messages(info(p.doc, "Row")).find("seed"), std::string::npos) << messages(info(p.doc, "Row"));

}

TEST(DocumentPatterns2, SkipOfACircularPattern) {
    PartDocument doc{partRegistry()};
    add(doc, {"Cylinder", "Disc", "", {{"radius", "50"}, {"height", "10"}}, {}, {}, false});
    NamedShape s = built(doc);
    const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 10));
    add(doc, {"HoleWizard", "Seed", "", {{"diameter", "6"}, {"x", "20"}, {"y", "0"}, {"z", "10"}}, {{"face", {top}}},
              {{"kind", "plain"}, {"source", "free"}, {"end", "through"}}, false});
    FeatureSpec ring{"CircularPattern", "Ring", "", {{"count", "6"}}, {}, {{"axis", "Z"}}, false, {{"feature", "Seed"}}};
    add(doc, ring);
    s = built(doc);
    ASSERT_EQ(info(doc, "Ring").state, FeatureState::Ok) << messages(info(doc, "Ring"));
    const double full = kPi * 2500.0 * 10;
    EXPECT_NEAR(volume(s.shape()), full - 6 * cyl(6, 10), 1e-4);
    ASSERT_TRUE(doc.setTable("Ring", "skip", indexTable({"3"})).ok());
    s = built(doc);
    EXPECT_NEAR(volume(s.shape()), full - 5 * cyl(6, 10), 1e-4);
    EXPECT_TRUE(has(holeCentres(s.shape()), -20, 0, 1e-5) == false) << "instance 3 (180 deg) is skipped";
    EXPECT_TRUE(has(holeCentres(s.shape()), 10, 10 * std::sqrt(3.0), 1e-5)) << "instance 1 (60 deg) stays";
}

TEST(DocumentPatterns2, MirroredInstancesOfABossPattern) {
    PartDocument doc{partRegistry()};
    add(doc, {"Box", "Plate", "", {{"length", "100"}, {"width", "100"}, {"height", "10"}}, {}, {}, false});
    // Клин: призма с треугольным основанием из эскиза на верхней грани.
    NamedShape s = built(doc);
    const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 10));
    SketchBuilder tri;
    tri.fixedPolygon({{"0", "0"}, {"10", "0"}, {"0", "10"}});
    add(doc, faceSketch("TriSketch", top, "0", "0", "10", tri.build()));
    FeatureSpec wedge = extrudeSpec("Wedge", "TriSketch", {{"extent", "blind"}}, {{"distance", "5"}});
    add(doc, wedge);
    doc.rebuild();
    ASSERT_EQ(info(doc, "Wedge").state, FeatureState::Ok) << messages(info(doc, "Wedge")) << messages(info(doc, "TriSketch"));
    FeatureSpec row{"LinearPattern", "Row", "", {{"count1", "3"}, {"spacing1", "40"}}, {}, {{"direction1", "X"}, {"mirror", "listed"}, {"mirrorAxis", "X"}}, false, {{"feature", "Wedge"}}};
    row.tables["mirrorList"] = indexTable({"1"});
    add(doc, row);
    s = built(doc);
    ASSERT_EQ(info(doc, "Row").state, FeatureState::Ok) << messages(info(doc, "Row"));
    EXPECT_NEAR(volume(s.shape()), 100 * 100 * 10 + 3 * 250.0, 1e-4);
    auto vertexAt = [&](double x, double y, double z) {
        for (TopExp_Explorer ex(s.shape(), TopAbs_VERTEX); ex.More(); ex.Next())
            if (BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())).Distance(gp_Pnt(x, y, z)) < 1e-6) return true;
        return false;
    };
    const double cx = 10.0 / 3.0;
    EXPECT_TRUE(vertexAt(2 * cx + 40, 0, 15));        // экземпляр 1 отражён: x' = 2 cx - x + 40, x = 0
    EXPECT_TRUE(vertexAt(2 * cx - 10 + 40, 0, 15));   // x = 10
    EXPECT_FALSE(vertexAt(50, 0, 15));                // неотражённый экземпляр 1 имел бы вершину (50, 0)
    EXPECT_TRUE(vertexAt(90, 0, 15));                 // экземпляр 2 не отражён
    // Флаг «все»: оба экземпляра зеркальны, исходный остаётся.
    ASSERT_TRUE(doc.setOption("Row", "mirror", "all").ok());
    s = built(doc);
    ASSERT_EQ(info(doc, "Row").state, FeatureState::Ok) << messages(info(doc, "Row"));
    EXPECT_NEAR(volume(s.shape()), 100 * 100 * 10 + 3 * 250.0, 1e-4);
    bool at90 = false;
    for (TopExp_Explorer ex(s.shape(), TopAbs_VERTEX); ex.More(); ex.Next())
        at90 = at90 || BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())).Distance(gp_Pnt(2 * cx - 10 + 80, 0, 15)) < 1e-6;
    EXPECT_TRUE(at90) << "instance 2 is mirrored too";
}

TEST(DocumentPatterns2, TablePatternFollowsVariablesAndRoundTrips) {
    Plate p;
    FeatureSpec t{"TablePattern", "Pts", "", {}, {}, {{"coordinates", "relative"}}, false, {{"feature", "Seed"}}};
    t.tables["points"] = table({"x", "y", "z"}, {{"30", "0", "0"}, {"L / 2", "W / 3", ""}, {"60", "20", "0"}});
    add(p.doc, t);
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Pts").state, FeatureState::Ok) << messages(info(p.doc, "Pts"));
    EXPECT_NEAR(p.vol(), 100 * 60 * 10 - 4 * cyl(6, 10), 1e-5);
    auto c = holeCentres(p.doc.finalShape().shape());
    EXPECT_TRUE(has(c, 10, 10) && has(c, 40, 10) && has(c, 60, 30) && has(c, 70, 30));
    // Resize: the expression cells follow.
    setVar(p.doc, "L", 140);
    setVar(p.doc, "W", 90);
    p.doc.rebuild();
    c = holeCentres(p.doc.finalShape().shape());
    EXPECT_TRUE(has(c, 80, 40)) << "10 + L/2, 10 + W/3";
    EXPECT_NEAR(volume(p.doc.finalShape().shape()), 140 * 90 * 10 - 4 * cyl(6, 10), 1e-5);

    // Save, load, rebuild: the same model, file version 13.
    auto text = p.doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 13);
    EXPECT_EQ(PartDocument::kFormatVersion, 13);
    RebuildReport rep;
    auto loaded = PartDocument::fromJson(text.value(), partRegistry(), &rep);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    loaded.value().rebuild();
    EXPECT_EQ(info(loaded.value(), "Pts").state, FeatureState::Ok) << messages(info(loaded.value(), "Pts"));
    EXPECT_NEAR(volume(loaded.value().finalShape().shape()), 140 * 90 * 10 - 4 * cyl(6, 10), 1e-5);
    EXPECT_EQ(info(loaded.value(), "Pts").tables.at("points").rows.at(1).at(0), "L / 2");

    // A file of a newer version is refused with a diagnosis.
    json newer = j;
    newer["version"] = PartDocument::kFormatVersion + 1;
    EXPECT_EQ(PartDocument::fromJson(newer.dump(), partRegistry()).error().code, ErrorCode::Unsupported);

    // Undo returns the previous table.
    ASSERT_TRUE(p.doc.setTable("Pts", "points", table({"x", "y", "z"}, {{"30", "0", "0"}})).ok());
    EXPECT_NEAR(p.vol(), 140 * 90 * 10 - 2 * cyl(6, 10), 1e-5);
    ASSERT_TRUE(p.doc.undo().ok());
    EXPECT_NEAR(p.vol(), 140 * 90 * 10 - 4 * cyl(6, 10), 1e-5);
}

TEST(DocumentPatterns2, TableErrorsAreDiagnosed) {
    Plate p;
    FeatureSpec t{"TablePattern", "Pts", "", {}, {}, {}, false, {{"feature", "Seed"}}};
    EXPECT_FALSE(p.doc.addFeature([&] { auto s = t; s.tables["nothing"] = table({"x"}, {{"1"}}); return s; }()).ok());
    EXPECT_FALSE(p.doc.addFeature([&] { auto s = t; s.tables["points"] = table({"x", "q"}, {{"1", "2"}}); return s; }()).ok());
    EXPECT_FALSE(p.doc.addFeature([&] { auto s = t; s.tables["points"] = table({"x", "y"}, {{"1"}}); return s; }()).ok());
    add(p.doc, t);
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Pts").state, FeatureState::Error) << "no rows";
    EXPECT_FALSE(messages(info(p.doc, "Pts")).empty());
    EXPECT_FALSE(p.doc.setTable("Pts", "points", table({"x", "y"}, {{"1 +", "2"}})).ok()) << "a cell that does not parse";
    ASSERT_TRUE(p.doc.setTable("Pts", "points", table({"x", "y"}, {{"Unknown * 2", "2"}})).ok());
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Pts").state, FeatureState::Error);
    EXPECT_FALSE(p.doc.setTable("Nope", "points", table({"x"}, {})).ok());
    EXPECT_FALSE(p.doc.setTable("Pts", "nothing", table({"x"}, {})).ok());
}

TEST(DocumentPatterns2, SketchPointsAndPathsFollowTheSketch) {
    Plate p;
    setVar(p.doc, "P", 90);
    // Hole centres at the sketch points (the plane z = H / 2 is the seed's centroid height).
    SketchBuilder pts;
    pts.point("30", "P / 3", true);
    pts.point("60", "40", true);
    add(p.doc, sketchSpec("Pts", "XY", pts.build()));
    p.doc.setParameter("Pts", "offset", "H / 2");
    FeatureSpec sp{"SketchPointPattern", "AtPoints", "", {}, {}, {}, false, {{"feature", "Seed"}, {"sketch", "Pts"}}};
    add(p.doc, sp);
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "AtPoints").state, FeatureState::Ok) << messages(info(p.doc, "AtPoints"));
    auto c = holeCentres(p.doc.finalShape().shape());
    EXPECT_TRUE(has(c, 30, 30) && has(c, 60, 40) && has(c, 10, 10)) << c.size();
    EXPECT_NEAR(p.vol(), 100 * 60 * 10 - 3 * cyl(6, 10), 1e-5);
    ASSERT_TRUE(p.doc.setSuppressed("AtPoints", true).ok());

    // Path: a segment from (10, 10) to (P, 10); five holes by count, then by distance.
    SketchBuilder path;
    const int a = path.point("10", "10", true), b = path.point("P", "10", true);
    path.line(a, b);
    {
        FeatureSpec ps = sketchSpec("Path", "XY", path.build());
        ps.options["contour"] = "open";
        add(p.doc, ps);
    }
    FeatureSpec cp{"CurvePattern", "Along", "", {{"count", "5"}, {"distance", "25"}}, {}, {{"spacing", "count"}}, false,
                   {{"feature", "Seed"}, {"pathSketch", "Path"}}};
    add(p.doc, cp);
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Along").state, FeatureState::Ok) << messages(info(p.doc, "Along")) << messages(info(p.doc, "Path"));
    c = holeCentres(p.doc.finalShape().shape());
    for (int k = 0; k < 5; ++k) EXPECT_TRUE(has(c, 10 + 20.0 * k, 10)) << k;  // length 80, step 80 / 4
    EXPECT_NEAR(p.vol(), 100 * 60 * 10 - 5 * cyl(6, 10), 1e-5);
    setVar(p.doc, "P", 50);  // length 40: step 10
    p.doc.rebuild();
    c = holeCentres(p.doc.finalShape().shape());
    for (int k = 0; k < 5; ++k) EXPECT_TRUE(has(c, 10 + 10.0 * k, 10)) << k;
    ASSERT_TRUE(p.doc.setOption("Along", "spacing", "distance").ok());
    setVar(p.doc, "P", 90);
    p.doc.rebuild();
    c = holeCentres(p.doc.finalShape().shape());
    EXPECT_EQ(c.size(), 4u) << "holes at 10, 35, 60, 85";
    EXPECT_TRUE(has(c, 35, 10) && has(c, 60, 10) && has(c, 85, 10));
    ASSERT_TRUE(p.doc.setTable("Along", "skip", indexTable({"1"})).ok());
    p.doc.rebuild();
    EXPECT_FALSE(has(holeCentres(p.doc.finalShape().shape()), 35, 10));
}

TEST(DocumentPatterns2, FillPatternFollowsTheFace) {
    Plate p;
    NamedShape s = built(p.doc);
    // The top face now has a hole: take it by its plane.
    FeatureSpec f{"FillPattern", "Fill", "", {{"pitch", "20"}, {"margin", "5"}}, {{"face", {p.top}}},
                  {{"layout", "square"}, {"origin", "anchor"}}, false, {{"feature", "Seed"}}};
    add(p.doc, f);
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Fill").state, FeatureState::Ok) << messages(info(p.doc, "Fill"));
    // x = 10 + 20 i within [5, 95], y = 10 + 20 j within [5, 55]: 5 x 3 nodes.
    EXPECT_NEAR(p.vol(), 100 * 60 * 10 - 15 * cyl(6, 10), 1e-4);
    setVar(p.doc, "L", 120);  // x up to 115: six columns
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Fill").state, FeatureState::Ok) << messages(info(p.doc, "Fill"));
    EXPECT_NEAR(p.vol(), 120 * 60 * 10 - 18 * cyl(6, 10), 1e-4);
    (void)s;
}

TEST(DocumentPatterns2, VariationalPatternRebuildsEachInstance) {
    Plate p;
    FeatureSpec v{"VariationalPattern", "Varied", "", {}, {}, {}, false, {{"feature", "Seed"}}};
    v.tables["instances"] = table({"dx", "diameter"}, {{"20", "4"}, {"40", "8"}, {"D3", "10"}});
    setVar(p.doc, "D3", 60);
    add(p.doc, v);
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Varied").state, FeatureState::Ok) << messages(info(p.doc, "Varied"));
    EXPECT_NEAR(p.vol(), 100 * 60 * 10 - (36 + 16 + 64 + 100) * kPi / 4.0 * 10, 1e-4);
    const auto c = holeCentres(p.doc.finalShape().shape());
    EXPECT_TRUE(has(c, 30, 10) && has(c, 50, 10) && has(c, 70, 10));
    // A diameter that fails in the source: diagnosed, not silent.
    ASSERT_TRUE(p.doc.setTable("Varied", "instances", table({"dx", "diameter"}, {{"20", "-4"}})).ok());
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Varied").state, FeatureState::Error);
    EXPECT_FALSE(messages(info(p.doc, "Varied")).empty());
}
