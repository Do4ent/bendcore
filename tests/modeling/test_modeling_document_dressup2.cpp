// Скругления, фаски и оболочка уровня 2 в дереве построения (PART_LEVEL2_PLAN, A2): параметры-
// выражения, перестроение после смены размеров эскиза и переменных, подавление, откат, таблица
// параметров, файл (v7, чтение файла без новых режимов), ошибки невозможного входа. Объёмы
// сверяются с формулами, не с самой реализацией: интеграл (1 − π/4)·r(t)²·dl берётся методом
// Симпсона, полное скругление — по площади полукруга, оболочка — по разности объёмов,
// усечённая пирамида фаски — по формуле объёма усечённой пирамиды.

#include "modeling_document_test_util.hpp"

#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <BRep_Tool.hxx>
#include <BRepCheck_Analyzer.hxx>

#include <nlohmann/json.hpp>

#include <array>
#include <functional>

#include <BRepClass3d_SolidClassifier.hxx>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;

namespace {

double simpson(const std::function<double(double)>& f, double lo, double hi, int n = 2000) {
    double s = f(lo) + f(hi);
    for (int i = 1; i < n; ++i) s += (i % 2 ? 4 : 2) * f(lo + (hi - lo) * i / n);
    return s * (hi - lo) / (3 * n);
}

double finalVolume(const PartDocument& doc) {
    const NamedShape s = doc.finalShape();
    return s.isNull() ? 0.0 : volume(s.shape());
}

bool valid(const PartDocument& doc) {
    const NamedShape s = doc.finalShape();
    return !s.isNull() && BRepCheck_Analyzer(s.shape()).IsValid();
}

// Вершина тела в точке p.
TopoDS_Shape vertexAt(const TopoDS_Shape& shape, double x, double y, double z) {
    TopTools_IndexedMapOfShape vs;
    TopExp::MapShapes(shape, TopAbs_VERTEX, vs);
    for (int i = 1; i <= vs.Extent(); ++i)
        if (BRep_Tool::Pnt(TopoDS::Vertex(vs(i))).Distance(gp_Pnt(x, y, z)) < 1e-6) return vs(i);
    ADD_FAILURE() << "no vertex at (" << x << ", " << y << ", " << z << ")";
    return {};
}

constexpr double kK = 1.0 - kPi / 4.0;

// Брусок L×W×H, переменные L, W, H.
struct Block {
    PartDocument doc{partRegistry()};
    NamedShape base;

    explicit Block(double L = 80, double W = 50, double H = 30) {
        setVar(doc, "L", L);
        setVar(doc, "W", W);
        setVar(doc, "H", H);
        add(doc, {"Box", "Body", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
        doc.rebuild();
        base = doc.finalShape();
    }
};

FeatureSpec filletSpec(const std::string& id, std::map<std::string, std::string> params,
                       std::map<std::string, std::string> options,
                       std::map<std::string, std::vector<TopoReference>> refs) {
    FeatureSpec s;
    s.type = "Fillet";
    s.id = id;
    s.parameters = std::move(params);
    s.options = std::move(options);
    s.references = std::move(refs);
    return s;
}

// Брусок + ребро жёсткости w × W, высотой hr над верхней гранью бруска высотой H (переменные w, hr).
struct RibBlock {
    Block block;
    NamedShape withRib;

    explicit RibBlock(double L = 80, double W = 50, double H = 10, double w = 8, double hr = 12) : block(L, W, H) {
        setVar(block.doc, "w", w);
        setVar(block.doc, "hr", hr);
        FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "RibSketch";
        sk.options = {{"plane", "face"}};
        sk.parameters = {{"originX", "L/2"}, {"originY", "W/2"}, {"originZ", "H"}};
        sk.references["face"] = {refTo(block.base, planarFace(block.base.shape(), gp::DZ(), H))};
        sk.sketch = centredRectangle("w", "W");
        add(block.doc, sk);
        FeatureSpec rib;
        rib.type = "Extrude";
        rib.id = "Rib";
        rib.options = {{"mode", "boss"}, {"extent", "blind"}};
        rib.parameters = {{"distance", "hr"}};
        rib.links = {{"sketch", "RibSketch"}};
        add(block.doc, rib);
        block.doc.rebuild();
        withRib = block.doc.finalShape();
    }
    double x0(double L, double w) const { return L / 2 - w / 2; }
};

}  // namespace

// ---------------------------------------------------------------- переменный радиус

TEST(DressUp2Document, VariableRadiusFollowsExpressionsAndRebuilds) {
    Block m(80, 50, 30);
    setVar(m.doc, "ra", 3);
    setVar(m.doc, "rb", 6);
    add(m.doc, filletSpec("VarRound", {{"radius", "ra"}, {"endRadius", "rb"}},
                          {{"radiusType", "variable"}, {"law", "linear"}},
                          {{"edges", {refTo(m.base, singleLine(m.base.shape(), 2, 80, 50))}}}));
    EXPECT_TRUE(m.doc.rebuild().failed.empty());
    ASSERT_EQ(info(m.doc, "VarRound").state, FeatureState::Ok) << messages(info(m.doc, "VarRound"));
    EXPECT_TRUE(valid(m.doc));
    // r(z) = ra + (rb − ra)·z/H: объём снятого — интеграл сечения (1 − π/4)·r² по длине ребра.
    auto expected = [](double L, double W, double H, double ra, double rb) {
        const double removed = kK * simpson([&](double z) { const double r = ra + (rb - ra) * z / H; return r * r; }, 0, H);
        return L * W * H - removed;
    };
    EXPECT_NEAR(finalVolume(m.doc), expected(80, 50, 30, 3, 6), 4e-3 * kK * 30 * 36);

    // Изменили выражения: ребро находится по имени, закон пересчитывается.
    setVar(m.doc, "rb", 4);
    setVar(m.doc, "H", 40);
    setVar(m.doc, "L", 100);
    EXPECT_TRUE(m.doc.rebuild().failed.empty());
    ASSERT_EQ(info(m.doc, "VarRound").state, FeatureState::Ok) << messages(info(m.doc, "VarRound"));
    EXPECT_NEAR(finalVolume(m.doc), expected(100, 50, 40, 3, 4), 4e-3 * kK * 40 * 16);
    for (const auto& rep : info(m.doc, "VarRound").referenceReports) EXPECT_NE(rep.resolution.method, ResolveMethod::Broken);

    // Гладкий закон с внутренней точкой, выражения в t1 и r1.
    ASSERT_TRUE(m.doc.setOption("VarRound", "law", "smooth").ok());
    ASSERT_TRUE(m.doc.setOption("VarRound", "interior", "1").ok());
    ASSERT_TRUE(m.doc.setParameter("VarRound", "t1", "0.5").ok());
    ASSERT_TRUE(m.doc.setParameter("VarRound", "r1", "ra * 2").ok());
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "VarRound").state, FeatureState::Ok) << messages(info(m.doc, "VarRound"));
    EXPECT_TRUE(valid(m.doc));
    EXPECT_LT(finalVolume(m.doc), 100.0 * 50 * 40);
    EXPECT_GT(finalVolume(m.doc), 100.0 * 50 * 40 - kK * 40 * 36);
}

TEST(DressUp2Document, ImpossibleInputIsReportedAsFeatureError) {
    Block m(80, 50, 30);
    const auto edge = refTo(m.base, singleLine(m.base.shape(), 2, 80, 50));
    // Закон радиуса с убывающим t.
    add(m.doc, filletSpec("Bad", {{"radius", "3"}, {"endRadius", "5"}, {"t1", "1.5"}, {"r1", "4"}},
                          {{"radiusType", "variable"}, {"interior", "1"}}, {{"edges", {edge}}}));
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "Bad").state, FeatureState::Error);
    ASSERT_FALSE(info(m.doc, "Bad").messages.empty());
    // Полное скругление без граней.
    FeatureSpec full = filletSpec("BadFull", {}, {{"type", "fullRound"}}, {});
    ASSERT_TRUE(m.doc.removeFeature("Bad").ok());
    add(m.doc, full);
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "BadFull").state, FeatureState::Error);
    EXPECT_NE(messages(info(m.doc, "BadFull")).find("full round"), std::string::npos) << messages(info(m.doc, "BadFull"));
    // Коника с переменным радиусом не определена.
    ASSERT_TRUE(m.doc.removeFeature("BadFull").ok());
    add(m.doc, filletSpec("BadConic", {{"radius", "3"}, {"endRadius", "5"}},
                          {{"radiusType", "variable"}, {"profile", "conic"}}, {{"edges", {edge}}}));
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "BadConic").state, FeatureState::Error);
    EXPECT_FALSE(messages(info(m.doc, "BadConic")).empty());
}

// ---------------------------------------------------------------- сечение: коника

TEST(DressUp2Document, ConicSectionAreaFollowsFormula) {
    Block m(80, 50, 30);
    setVar(m.doc, "r", 5);
    add(m.doc, filletSpec("Conic", {{"radius", "r"}, {"rho", "0.5"}}, {{"profile", "conic"}},
                          {{"edges", {refTo(m.base, singleLine(m.base.shape(), 2, 80, 50))}}}));
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Conic").state, FeatureState::Ok) << messages(info(m.doc, "Conic"));
    // ρ = 0.5 — парабола с контрольным треугольником (r, 0), (0, 0), (0, r) в углу: сегмент между
    // хордой и параболой — 4/3 вписанного треугольника = r²/3, снимаемая область у угла
    // r²/2 − r²/3 = r²/6 (теорема Архимеда, формула не из кода).
    const double H = 30;
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * H - 25.0 / 6 * H, 1e-4 * 25.0 / 6 * H);
    // Размер из выражения: радиус 7 меняет площадь по r².
    setVar(m.doc, "r", 7);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Conic").state, FeatureState::Ok);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * H - 49.0 / 6 * H, 1e-4 * 49.0 / 6 * H);
    // ρ = √2 − 1 при 90° — дуга окружности: площадь (1 − π/4)·r².
    ASSERT_TRUE(m.doc.setParameter("Conic", "rho", "0.41421356237309503").ok());
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Conic").state, FeatureState::Ok);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * H - filletLoss(7, H), 1e-4 * filletLoss(7, H));
}

// ---------------------------------------------------------------- полное скругление

TEST(DressUp2Document, FullRoundKeepsRadiusHalfOfMiddleFaceWidth) {
    RibBlock m;  // коробка 80×50×10 и ребро 8×50×12 по оси y
    const double L = 80, W = 50;
    auto faces = [&](double w, double hr) {
        const double x0 = L / 2 - w / 2, x1 = L / 2 + w / 2;
        const auto& s = m.withRib;
        return std::array<TopoReference, 3>{refTo(s, planarFace(s.shape(), gp::DX().Reversed(), -x0)),
                                           refTo(s, planarFace(s.shape(), gp::DZ(), 10 + hr)),
                                           refTo(s, planarFace(s.shape(), gp::DX(), x1))};
    };
    const auto f = faces(8, 12);
    add(m.block.doc, filletSpec("Full", {}, {{"type", "fullRound"}},
                                {{"side1", {f[0]}}, {"middle", {f[1]}}, {"side2", {f[2]}}}));
    const double before = finalVolume(m.block.doc);
    m.block.doc.rebuild();
    ASSERT_EQ(info(m.block.doc, "Full").state, FeatureState::Ok) << messages(info(m.block.doc, "Full"));
    EXPECT_TRUE(valid(m.block.doc));
    auto cyl = cylinderFaces(m.block.doc.finalShape().shape());
    ASSERT_EQ(cyl.size(), 1u);
    EXPECT_NEAR(cyl[0].radius, 4.0, 1e-9) << "радиус — половина ширины средней грани";
    auto lost = [&](double w) { return (w * (w / 2) - kPi * (w / 2) * (w / 2) / 2) * W; };
    EXPECT_NEAR(before - finalVolume(m.block.doc), lost(8), 1e-5);
    (void)L;

    // Меняем ширину ребра: боковые и средняя грани находятся по именам, радиус = w/2.
    setVar(m.block.doc, "w", 12);
    m.block.doc.rebuild();
    ASSERT_EQ(info(m.block.doc, "Full").state, FeatureState::Ok) << messages(info(m.block.doc, "Full"));
    cyl = cylinderFaces(m.block.doc.finalShape().shape());
    ASSERT_EQ(cyl.size(), 1u);
    EXPECT_NEAR(cyl[0].radius, 6.0, 1e-9);
    const double ribBox = 80.0 * 50 * 10 + 12.0 * 50 * 12;
    EXPECT_NEAR(finalVolume(m.block.doc), ribBox - lost(12), 1e-5);
    // Высота ребра: средняя грань переехала, скругление последовало.
    setVar(m.block.doc, "hr", 20);
    m.block.doc.rebuild();
    ASSERT_EQ(info(m.block.doc, "Full").state, FeatureState::Ok) << messages(info(m.block.doc, "Full"));
    EXPECT_NEAR(finalVolume(m.block.doc), 80.0 * 50 * 10 + 12.0 * 50 * 20 - lost(12), 1e-5);
}

// ---------------------------------------------------------------- грань — грань

TEST(DressUp2Document, FaceFaceFilletOfAdjacentFaces) {
    Block m(80, 50, 30);
    setVar(m.doc, "r", 4);
    const auto top = refTo(m.base, planarFace(m.base.shape(), gp::DZ(), 30));
    const auto right = refTo(m.base, planarFace(m.base.shape(), gp::DX(), 80));
    add(m.doc, filletSpec("FF", {{"radius", "r"}}, {{"type", "faceFace"}, {"ballSide", "inside"}},
                          {{"facesA", {top}}, {"facesB", {right}}}));
    m.doc.rebuild();
    // Смежные наборы: скругляется общее ребро; об этом сообщается предупреждением.
    ASSERT_EQ(info(m.doc, "FF").state, FeatureState::Warning) << messages(info(m.doc, "FF"));
    EXPECT_NE(messages(info(m.doc, "FF")).find("share 1 edge"), std::string::npos);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30 - filletLoss(4, 50), 1e-6);
    setVar(m.doc, "W", 70);
    setVar(m.doc, "r", 6);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "FF").state, FeatureState::Warning);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 70 * 30 - filletLoss(6, 70), 1e-6);
}

TEST(DressUp2Document, FaceFaceFilletOfNonAdjacentFacesAcrossGroove) {
    // Плита 40×30×10, стенка x ∈ [0, 10] до z = 30, паз 2×2 в полу у стенки: пол и стенка не смежны.
    Block m(40, 30, 10);
    FeatureSpec sk;
    sk.type = "Sketch";
    sk.id = "WallSketch";
    sk.options = {{"plane", "face"}};
    sk.parameters = {{"originX", "5"}, {"originY", "15"}, {"originZ", "10"}};
    sk.references["face"] = {refTo(m.base, planarFace(m.base.shape(), gp::DZ(), 10))};
    sk.sketch = centredRectangle("10", "30");
    add(m.doc, sk);
    FeatureSpec wall;
    wall.type = "Extrude";
    wall.id = "Wall";
    wall.options = {{"mode", "boss"}, {"extent", "blind"}};
    wall.parameters = {{"distance", "20"}};
    wall.links = {{"sketch", "WallSketch"}};
    add(m.doc, wall);
    m.doc.rebuild();
    NamedShape s = m.doc.finalShape();
    // Паз x ∈ [10, 12] глубиной 2: вырез с эскизом на верхней грани плиты (x ≥ 10).
    addSketchCut(m.doc, "Groove", refTo(s, planarFace(s.shape(), gp::DZ(), 10)), "11", "15", "10",
                 centredRectangle("2", "32"), "2");
    m.doc.rebuild();
    s = m.doc.finalShape();
    ASSERT_EQ(info(m.doc, "Groove").state, FeatureState::Ok) << messages(info(m.doc, "Groove"));
    const double v0 = finalVolume(m.doc);
    TopoDS_Shape floor = planarFace(s.shape(), gp::DZ(), 10), wallFace;
    for (TopExp_Explorer ex(s.shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface as(TopoDS::Face(ex.Current()), false);
        if (as.GetType() != GeomAbs_Plane || std::abs(as.Plane().Location().X() - 10) > 1e-6) continue;
        GProp_GProps gp;
        BRepGProp::SurfaceProperties(ex.Current(), gp);
        if (gp.CentreOfMass().Z() > 15) wallFace = ex.Current();
    }
    ASSERT_FALSE(wallFace.IsNull());
    setVar(m.doc, "rr", 5);
    add(m.doc, filletSpec("Across", {{"radius", "rr"}}, {{"type", "faceFace"}, {"ballSide", "outside"}},
                          {{"facesA", {refTo(s, floor)}}, {"facesB", {refTo(s, wallFace)}}}));
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Across").state, FeatureState::Ok) << messages(info(m.doc, "Across"));
    EXPECT_TRUE(valid(m.doc));
    EXPECT_NEAR(finalVolume(m.doc) - v0, kK * 25 * 30, 1e-4);
    setVar(m.doc, "rr", 6);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Across").state, FeatureState::Ok) << messages(info(m.doc, "Across"));
    EXPECT_NEAR(finalVolume(m.doc) - v0, kK * 36 * 30, 1e-4);
    // Невозможный вход: радиус больше ширины пола — диагностированная ошибка операции.
    setVar(m.doc, "rr", 35);
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "Across").state, FeatureState::Error);
    EXPECT_FALSE(messages(info(m.doc, "Across")).empty());
}

// ---------------------------------------------------------------- фаска: вершина, грани, переворот

TEST(DressUp2Document, VertexChamferAndFaceSelection) {
    Block m(80, 50, 30);
    // Фаска в вершине (80, 50, 30): равные расстояния d — срез тетраэдра d³/6.
    setVar(m.doc, "d", 6);
    FeatureSpec vc;
    vc.type = "Chamfer";
    vc.id = "Corner";
    vc.parameters = {{"distance", "d"}};
    vc.options = {{"target", "vertices"}};
    vc.references["vertices"] = {refTo(m.base, vertexAt(m.base.shape(), 80, 50, 30))};
    add(m.doc, vc);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Corner").state, FeatureState::Ok) << messages(info(m.doc, "Corner"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30 - 6.0 * 6 * 6 / 6, 1e-6);
    setVar(m.doc, "d", 9);
    setVar(m.doc, "L", 100);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Corner").state, FeatureState::Ok) << messages(info(m.doc, "Corner"));
    EXPECT_NEAR(finalVolume(m.doc), 100.0 * 50 * 30 - 9.0 * 9 * 9 / 6, 1e-6);

    // Все рёбра верхней грани (слот faces): остаётся призматоид над сечением z = H − d.
    Block n(80, 50, 30);
    FeatureSpec fc;
    fc.type = "Chamfer";
    fc.id = "TopAll";
    fc.parameters = {{"distance", "3"}};
    fc.references["faces"] = {refTo(n.base, planarFace(n.base.shape(), gp::DZ(), 30))};
    add(n.doc, fc);
    n.doc.rebuild();
    ASSERT_EQ(info(n.doc, "TopAll").state, FeatureState::Ok) << messages(info(n.doc, "TopAll"));
    // Верх над сечением z = H − d: призматоид с нижним сечением L×W, средним (L−d)×(W−d) и верхним
    // (L−2d)×(W−2d); площадь сечения квадратична по z, формула призматоида h/6·(A1 + 4Am + A2) точна.
    auto topChamfered = [](double L, double W, double H, double d) {
        return L * W * (H - d) + d / 6 * (L * W + 4 * (L - d) * (W - d) + (L - 2 * d) * (W - 2 * d));
    };
    const double d = 3;
    EXPECT_NEAR(finalVolume(n.doc), topChamfered(80, 50, 30, d), 1e-6);
    // Размер из таблицы: после изменения L грани и рёбра остаются выбранными.
    setVar(n.doc, "L", 120);
    n.doc.rebuild();
    ASSERT_EQ(info(n.doc, "TopAll").state, FeatureState::Ok) << messages(info(n.doc, "TopAll"));
    EXPECT_NEAR(finalVolume(n.doc), topChamfered(120, 50, 30, d), 1e-6);
}

TEST(DressUp2Document, AsymmetricChamferFlipSwapsTheSides) {
    Block m(80, 50, 30);
    const auto edge = refTo(m.base, singleLine(m.base.shape(), 0, 0, 30));  // верхнее переднее ребро
    const auto top = refTo(m.base, planarFace(m.base.shape(), gp::DZ(), 30));
    FeatureSpec c;
    c.type = "Chamfer";
    c.id = "Asym";
    c.parameters = {{"distance", "8"}, {"distance2", "3"}};
    c.options = {{"type", "twoDistances"}};
    c.references["edges"] = {edge};
    c.references["face"] = {top};
    add(m.doc, c);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Asym").state, FeatureState::Ok) << messages(info(m.doc, "Asym"));
    // Расстояние 8 — по верхней грани, 3 — по передней: срез — треугольник 8·3/2 по длине 80.
    const double v0 = 80.0 * 50 * 30, loss = 0.5 * 8 * 3 * 80;
    EXPECT_NEAR(finalVolume(m.doc), v0 - loss, 1e-6);
    const NamedShape plain = m.doc.finalShape();
    EXPECT_EQ(planarFacesWithNormal(plain.shape(), gp::DZ(), 30), 1);
    // Переворот сторон: тот же объём, но срез идёт по верхней грани на 3 и по передней на 8.
    ASSERT_TRUE(m.doc.setOption("Asym", "flip", "true").ok());
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Asym").state, FeatureState::Ok) << messages(info(m.doc, "Asym"));
    EXPECT_NEAR(finalVolume(m.doc), v0 - loss, 1e-6);
    // Точка на верхней грани на расстоянии 5 от переднего ребра: без переворота снята (8 > 5), с переворотом цела.
    BRepClass3d_SolidClassifier cls(m.doc.finalShape().shape());
    cls.Perform(gp_Pnt(40, 5, 29.99), 1e-7);
    EXPECT_EQ(cls.State(), TopAbs_IN) << "после переворота верхняя грань срезана только на 3";
    BRepClass3d_SolidClassifier cls2(plain.shape());
    cls2.Perform(gp_Pnt(40, 5, 29.99), 1e-7);
    EXPECT_EQ(cls2.State(), TopAbs_OUT) << "без переворота верхняя грань срезана на 8";
}

// ---------------------------------------------------------------- оболочка

TEST(DressUp2Document, ShellWithFaceThicknessFollowsVariables) {
    Block m(80, 50, 30);
    setVar(m.doc, "t", 2);
    setVar(m.doc, "tb", 5);
    FeatureSpec sh;
    sh.type = "Shell";
    sh.id = "Hollow";
    sh.parameters = {{"thickness", "t"}, {"faceThickness", "tb"}};
    sh.references["faces"] = {refTo(m.base, planarFace(m.base.shape(), gp::DZ(), 30))};
    sh.references["thickFaces"] = {refTo(m.base, planarFace(m.base.shape(), gp::DZ().Reversed(), 0))};
    add(m.doc, sh);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Hollow").state, FeatureState::Ok) << messages(info(m.doc, "Hollow"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30 - (80 - 4.0) * (50 - 4.0) * (30 - 5), 1e-4);
    setVar(m.doc, "tb", 8);
    setVar(m.doc, "H", 40);
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Hollow").state, FeatureState::Ok) << messages(info(m.doc, "Hollow"));
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 40 - (80 - 4.0) * (50 - 4.0) * (40 - 8), 1e-4);
    // Наружу: толщина добавляется снаружи, дно толще.
    ASSERT_TRUE(m.doc.setOption("Hollow", "direction", "outward").ok());
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "Hollow").state, FeatureState::Ok) << messages(info(m.doc, "Hollow"));
    EXPECT_NEAR(finalVolume(m.doc), (80 + 4.0) * (50 + 4.0) * (40 + 8) - 80.0 * 50 * 40, 1e-4);
}

// ---------------------------------------------------------------- подавление, откат, исполнения

TEST(DressUp2Document, SuppressRollbackAndConfigurations) {
    Block m(80, 50, 30);
    setVar(m.doc, "ra", 3);
    setVar(m.doc, "rb", 6);
    add(m.doc, filletSpec("VarRound", {{"radius", "ra"}, {"endRadius", "rb"}},
                          {{"radiusType", "variable"}},
                          {{"edges", {refTo(m.base, singleLine(m.base.shape(), 2, 80, 50))}}}));
    m.doc.rebuild();
    const double filleted = finalVolume(m.doc);
    ASSERT_LT(filleted, 80.0 * 50 * 30);
    ASSERT_TRUE(m.doc.setSuppressed("VarRound", true).ok());
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "VarRound").state, FeatureState::Suppressed);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30, 1e-9);
    ASSERT_TRUE(m.doc.setSuppressed("VarRound", false).ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), filleted, 1e-9);
    ASSERT_TRUE(m.doc.setRollback(1).ok());
    m.doc.rebuild();
    EXPECT_EQ(info(m.doc, "VarRound").state, FeatureState::RolledBack);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30, 1e-9);
    ASSERT_TRUE(m.doc.setRollback(std::nullopt).ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), filleted, 1e-9);

    // Исполнения: конечный радиус и подавление.
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Variable, "rb"}, {ConfigurationColumnKind::Suppression, "VarRound"}};
    t.rows = {{"A-00", "Базовое", {"6", "0"}}, {"-01", "Малое", {"4", "0"}}, {"-02", "Без скругления", {"6", "1"}}};
    ASSERT_TRUE(m.doc.setConfigurationTable(t).ok());
    ASSERT_TRUE(m.doc.activateConfiguration("-01").ok());
    m.doc.rebuild();
    ASSERT_EQ(info(m.doc, "VarRound").state, FeatureState::Ok) << messages(info(m.doc, "VarRound"));
    const double removed = kK * simpson([&](double z) { const double r = 3 + (4 - 3) * z / 30; return r * r; }, 0, 30);
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30 - removed, 4e-3 * removed);
    ASSERT_TRUE(m.doc.activateConfiguration("-02").ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), 80.0 * 50 * 30, 1e-9);
    ASSERT_TRUE(m.doc.activateConfiguration("A-00").ok());
    m.doc.rebuild();
    EXPECT_NEAR(finalVolume(m.doc), filleted, 1e-6);
    for (const auto& c : m.doc.checkConfigurations()) EXPECT_TRUE(c.ok) << c.designation;
}

// ---------------------------------------------------------------- файл

TEST(DressUp2Document, SaveOpenRebuildKeepsVolumeAndTopology) {
    RibBlock m;
    setVar(m.block.doc, "ra", 2);
    setVar(m.block.doc, "rb", 4);
    const auto& s = m.withRib;
    add(m.block.doc, filletSpec("Full", {}, {{"type", "fullRound"}},
                                {{"side1", {refTo(s, planarFace(s.shape(), gp::DX().Reversed(), -36))}},
                                 {"middle", {refTo(s, planarFace(s.shape(), gp::DZ(), 22))}},
                                 {"side2", {refTo(s, planarFace(s.shape(), gp::DX(), 44))}}}));
    m.block.doc.rebuild();
    const NamedShape s2 = m.block.doc.finalShape();
    add(m.block.doc, filletSpec("Var", {{"radius", "ra"}, {"endRadius", "rb"}}, {{"radiusType", "variable"}, {"law", "smooth"}},
                                {{"edges", {refTo(s2, singleLine(s2.shape(), 2, 80, 50))}}}));
    FeatureSpec ch;
    ch.type = "Chamfer";
    ch.id = "Vtx";
    ch.parameters = {{"distance", "2"}};
    ch.options = {{"target", "vertices"}};
    ch.references["vertices"] = {refTo(s2, vertexAt(s2.shape(), 0, 0, 10))};
    add(m.block.doc, ch);
    m.block.doc.rebuild();
    for (const auto& id : m.block.doc.featureIds())
        EXPECT_NE(info(m.block.doc, id).state, FeatureState::Error) << id << ": " << messages(info(m.block.doc, id));
    const double v = finalVolume(m.block.doc);
    const std::size_t faces = m.block.doc.finalShape().count(ElementKind::Face);

    auto text = m.block.doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    const json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 7) << "режимы уровня 2: формат v7";
    EXPECT_GE(PartDocument::kFormatVersion, 7);
    auto loaded = PartDocument::fromJson(text.value(), partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_NEAR(finalVolume(loaded.value()), v, 1e-9);
    EXPECT_EQ(loaded.value().finalShape().count(ElementKind::Face), faces);
    // С кэшем BRep: тот же результат, из кэша.
    auto cached = m.block.doc.toJson({.includeCache = true});
    ASSERT_TRUE(cached.ok());
    RebuildReport rep;
    auto fromCache = PartDocument::fromJson(cached.value(), partRegistry(), &rep);
    ASSERT_TRUE(fromCache.ok()) << fromCache.error().message;
    EXPECT_NEAR(finalVolume(fromCache.value()), v, 1e-9);
    EXPECT_FALSE(rep.fromCache.empty());
    // Открытый документ остаётся параметрическим.
    setVar(loaded.value(), "w", 12);
    loaded.value().rebuild();
    EXPECT_NE(info(loaded.value(), "Full").state, FeatureState::Error) << messages(info(loaded.value(), "Full"));
    EXPECT_GT(finalVolume(loaded.value()), v);
}

TEST(DressUp2Document, FilesWithoutLevel2ModesStayReadableAndOldVersion) {
    Block m(80, 50, 30);
    add(m.doc, {"Fillet", "Plain", "", {{"radius", "3"}}, {{"edges", {refTo(m.base, singleLine(m.base.shape(), 2, 80, 50))}}}, {}, false});
    m.doc.rebuild();
    auto text = m.doc.toJson();
    ASSERT_TRUE(text.ok());
    json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), 3) << "без режимов уровня 2 файл остаётся читаемым прежними версиями";
    // Файл прежней версии: скругление без новых опций и слотов (тип, радиус, рёбра).
    j["version"] = 6;
    for (auto& f : j.at("features")) f["options"] = json::object();
    auto old = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_TRUE(old.ok()) << old.error().message;
    EXPECT_EQ(info(old.value(), "Plain").state, FeatureState::Ok);
    EXPECT_NEAR(finalVolume(old.value()), 80.0 * 50 * 30 - filletLoss(3, 30), 1e-6);
    // Файл новее поддерживаемого отклоняется с понятной ошибкой.
    j["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}

// ---------------------------------------------------------------- устойчивость имён A2

namespace {

// Ищет дугу окружности радиуса rad в плоскости y = y0 (ребро ребра жёсткости с полным скруглением).
TopoDS_Shape arcAt(const TopoDS_Shape& shape, double y0, double rad) {
    for (TopExp_Explorer ex(shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Y() - y0) < 1e-6 &&
            std::abs(c.Circle().Radius() - rad) < 1e-6)
            return ex.Current();
    }
    ADD_FAILURE() << "no arc of radius " << rad << " at y = " << y0;
    return {};
}

// Прямая между точками p и q (в любом порядке).
TopoDS_Shape segmentBetween(const TopoDS_Shape& shape, gp_Pnt p, gp_Pnt q) {
    for (TopExp_Explorer ex(shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
        const gp_Pnt a = BRep_Tool::Pnt(TopExp::FirstVertex(e)), b = BRep_Tool::Pnt(TopExp::LastVertex(e));
        if ((a.Distance(p) < 1e-6 && b.Distance(q) < 1e-6) || (a.Distance(q) < 1e-6 && b.Distance(p) < 1e-6)) return e;
    }
    ADD_FAILURE() << "no segment between the points";
    return {};
}

bool hasTorusMinor(const TopoDS_Shape& shape, double minor) {
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(ex.Current()), false);
        if (s.GetType() == GeomAbs_Torus && std::abs(s.Torus().MinorRadius() - minor) < 1e-6) return true;
    }
    return false;
}

bool hasCylinderRadius(const TopoDS_Shape& shape, double rad) {
    for (const auto& c : cylinderFaces(shape))
        if (std::abs(c.radius - rad) < 1e-6) return true;
    return false;
}

}  // namespace

// Ссылки на рёбра, которые создали полное скругление и фаска в вершине, переживают смену размеров.
TEST(DressUp2Document, NamesOfLevel2ElementsSurviveDimensionChanges) {
    RibBlock m(80, 50, 10, 8, 12);
    PartDocument& doc = m.block.doc;
    setVar(doc, "ra", 2);
    setVar(doc, "rb", 4);
    setVar(doc, "dc", 5);
    setVar(doc, "r1", 1);
    setVar(doc, "r2", 0.8);
    NamedShape s = m.withRib;
    add(doc, filletSpec("Full", {}, {{"type", "fullRound"}},
                        {{"side1", {refTo(s, planarFace(s.shape(), gp::DX().Reversed(), -36))}},
                         {"middle", {refTo(s, planarFace(s.shape(), gp::DZ(), 22))}},
                         {"side2", {refTo(s, planarFace(s.shape(), gp::DX(), 44))}}}));
    doc.rebuild();
    s = doc.finalShape();
    add(doc, filletSpec("VarRound", {{"radius", "ra"}, {"endRadius", "rb"}}, {{"radiusType", "variable"}},
                        {{"edges", {refTo(s, singleLine(s.shape(), 2, 80, 50))}}}));
    FeatureSpec corner;
    corner.type = "Chamfer";
    corner.id = "Corner";
    corner.parameters = {{"distance", "dc"}};
    corner.options = {{"target", "vertices"}};
    corner.references["vertices"] = {refTo(s, vertexAt(s.shape(), 0, 0, 10))};
    add(doc, corner);
    doc.rebuild();
    s = doc.finalShape();
    // Ссылки на элементы, созданные A2-операциями: дуга на торце ребра (граница цилиндра полного
    // скругления) и ребро грани, созданной фаской в вершине.
    add(doc, filletSpec("ArcRound", {{"radius", "r1"}}, {}, {{"edges", {refTo(s, arcAt(s.shape(), 0, 4))}}}));
    add(doc, filletSpec("CornerRound", {{"radius", "r2"}}, {},
                        {{"edges", {refTo(s, segmentBetween(s.shape(), gp_Pnt(5, 0, 10), gp_Pnt(0, 5, 10)))}}}));
    doc.rebuild();
    for (const char* id : {"Full", "VarRound", "Corner", "ArcRound", "CornerRound"})
        ASSERT_EQ(info(doc, id).state, FeatureState::Ok) << id << ": " << messages(info(doc, id));
    EXPECT_TRUE(hasTorusMinor(doc.finalShape().shape(), 1.0));
    EXPECT_TRUE(hasCylinderRadius(doc.finalShape().shape(), 0.8));

    struct Scenario {
        std::string name;
        std::map<std::string, double> v;
    };
    const std::vector<Scenario> scenarios{
        {"longer box", {{"L", 100}}},
        {"shorter box", {{"L", 70}}},
        {"wider box", {{"W", 70}}},
        {"narrower box", {{"W", 40}}},
        {"taller base", {{"H", 14}}},
        {"lower base", {{"H", 8}}},
        {"wider rib", {{"w", 12}}},
        {"narrow rib", {{"w", 6}}},
        {"taller rib", {{"hr", 20}}},
        {"low rib", {{"hr", 9}}},
        {"bigger variable radii", {{"ra", 3}, {"rb", 5}}},
        {"swapped variable radii", {{"ra", 4}, {"rb", 2}}},
        {"bigger corner chamfer", {{"dc", 9}}},
        {"bigger arc fillet", {{"r1", 1.5}}},
        {"bigger corner fillet", {{"r2", 1.2}}},
        {"scaled", {{"L", 120}, {"W", 75}, {"H", 15}, {"w", 10}, {"hr", 18}}},
    };
    const std::map<std::string, double> base{{"L", 80}, {"W", 50}, {"H", 10}, {"w", 8}, {"hr", 12}, {"ra", 2},
                                             {"rb", 4},  {"dc", 5}, {"r1", 1},  {"r2", 0.8}};
    int total = 0, survived = 0, broken = 0;
    auto run = [&](const std::string& name, const std::map<std::string, double>& v) {
        for (const auto& [k, x] : v) setVar(doc, k, x);
        doc.rebuild();
        const double w = v.at("w"), r1 = v.at("r1"), r2 = v.at("r2");
        for (const char* id : {"Full", "VarRound", "Corner", "ArcRound", "CornerRound"}) {
            const FeatureInfo fi = info(doc, id);
            for (const auto& rep : fi.referenceReports) {
                ++total;
                broken += rep.resolution.method == ResolveMethod::Broken;
            }
            bool ok = fi.state == FeatureState::Ok;
            const TopoDS_Shape shape = doc.finalShape().shape();
            if (std::string(id) == "Full") ok = ok && hasCylinderRadius(shape, w / 2);
            if (std::string(id) == "ArcRound") ok = ok && hasTorusMinor(shape, r1);
            if (std::string(id) == "CornerRound") ok = ok && hasCylinderRadius(shape, r2);
            if (ok) {
                survived += static_cast<int>(fi.referenceReports.size());
            } else {
                ADD_FAILURE() << name << ": " << id << " is " << toString(fi.state) << ": " << messages(fi);
            }
        }
        EXPECT_TRUE(valid(doc)) << name;
    };
    run("base", base);
    for (const auto& sc : scenarios) {
        auto v = base;
        for (const auto& [k, x] : sc.v) v[k] = x;
        run(sc.name, v);
    }
    run("back to base", base);
    std::printf("[naming survival A2] scenarios: %zu, references checked: %d, survived: %d, broken: %d\n",
                scenarios.size() + 2, total, survived, broken);
    ASSERT_GT(total, 0);
    EXPECT_EQ(survived, total);
    EXPECT_EQ(broken, 0);
}
