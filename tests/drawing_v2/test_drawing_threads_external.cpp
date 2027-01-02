// Изображение наружной и конической резьбы по ГОСТ 2.311 (docs/drawing/ANNOTATIONS.md, «Резьба»).
// Эталон — таблицы и формулы резьбы, записанные в тесте от номинала и шага:
//   наружная M10×1,5 (ГОСТ 24705): d1 = d − 1,0825·P = 10 − 1,62375 = 8,37625;
//     основная линия — стенка стержня (⌀10), сплошная тонкая — по d1, граница резьбы — поперёк
//     оси на длине резьбы, по основным линиям; на виде вдоль оси дуга 3/4 по d1 (п. 2.2);
//   коническая Rc 1/4 (ГОСТ 6211): d = 13,157 в основной плоскости, конусность 1:16 по диаметру —
//     линии резьбы параллельны образующей: диаметр на глубине z равен d − z/16.

#include "test_drawing_document_support.hpp"
#include "../modeling/modeling_document_test_util.hpp"
#include "../modeling/reference_parts.hpp"

#include <bendcore/drawing_v2/threads.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace ddtest;
using namespace bendcore::drawing_v2::annotations;
using namespace bendcore::drawing_v2::views;
namespace m = bendcore::modeling;
using namespace bendcore::modeling::testutil;
using namespace bendcore::modeling::refparts;

namespace {

constexpr double kD1Factor = 1.0825;
// Таблица резьб хранит d1 с тремя знаками (ISO 261: 8,376), формула ГОСТ 24705 даёт 8,37625.
constexpr double kTableTol = 1e-4;

struct Model {
    m::NamedShape named;
    ModelBinding binding;
    std::vector<m::ThreadInfo> threads;
};

Model modelOf(const m::PartDocument& doc) {
    m::NamedShape n = doc.finalShape();
    auto b = ModelBinding::fromNamedShape(n).value();
    auto t = m::threadsOf(n);
    return {std::move(n), std::move(b), std::move(t)};
}

// Стержень R = 5, L = 40 с наружной резьбой M10×1,5 длиной 25 на боковой грани.
std::unique_ptr<m::PartDocument> threadedRod() {
    auto doc = makeRod(5, 40);
    m::NamedShape s = doc->finalShape();
    for (TopExp_Explorer ex(s.shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        BRepAdaptor_Surface surf(TopoDS::Face(ex.Current()));
        if (surf.GetType() != GeomAbs_Cylinder) continue;
        add(*doc, {"CosmeticThread", "Ext", "", {{"thread", "10"}, {"pitch", "1.5"}, {"length", "25"}}, {{"faces", {refTo(s, ex.Current())}}}, {}, false});
        break;
    }
    doc->rebuild();
    EXPECT_EQ(info(*doc, "Ext").state, m::FeatureState::Ok) << messages(info(*doc, "Ext"));
    return doc;
}

}  // namespace

TEST(DrawingThreadsExternal, SideViewLinesAtMinorDiameterAndBoundary) {
    auto part = threadedRod();
    const Model md = modelOf(*part);
    ASSERT_EQ(md.threads.size(), 1u);
    EXPECT_FALSE(md.threads[0].thread.internal);
    const auto fv = projectShape(md.binding.shape(), defaultFrontFrame()).value();
    auto imgs = threadImages(md.threads, md.binding.topology(), fv);
    ASSERT_TRUE(imgs.ok()) << imgs.error().message;
    ASSERT_EQ(imgs.value().size(), 1u);
    const ThreadImage& t = imgs.value()[0];
    const double d1 = 10 - kD1Factor * 1.5;
    EXPECT_TRUE(t.external);
    EXPECT_EQ(t.aspect, ThreadAspect::Side);
    EXPECT_EQ(t.visibility, Visibility::Visible);
    EXPECT_NEAR(t.majorDiameter, 10.0, 1e-9);
    EXPECT_NEAR(t.minorDiameter, d1, kTableTol);
    // Сплошные тонкие линии по d1 на длину резьбы 25.
    for (const LineSeg& l : t.majorLines) {
        EXPECT_NEAR(std::abs(l.a.x), d1 / 2, kTableTol);
        EXPECT_NEAR(std::abs(l.b.x), d1 / 2, kTableTol);
        EXPECT_NEAR(std::abs(l.b.y - l.a.y), 25.0, 1e-9);
    }
    EXPECT_NEAR(t.majorLines[0].a.x, -t.majorLines[1].a.x, 1e-9);
    // Граница резьбы — поперёк оси по основным линиям (⌀10), на расстоянии 25 от входа.
    ASSERT_TRUE(t.boundary.has_value());
    EXPECT_NEAR(curveLength(*t.boundary), 10.0, 1e-9);
    EXPECT_NEAR(std::abs(t.boundary->a.y - t.entry.y), 25.0, 1e-9);

    // Вывод: тонкие линии на слое THIN, граница — основная (VISIBLE); тонкая не ближе 0,8 мм к
    // основной линии (масштаб 2:1 даёт зазор (5 − 4,188)·2 = 1,62 мм).
    Drawing d = Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value();
    const SheetView sv{fv, 2.0, {100, 100}};
    ASSERT_TRUE(renderThreads(d, sv, imgs.value()).ok());
    int thin = 0, thick = 0;
    for (const auto& e : d.entities()) {
        const auto& l = std::get<LineSeg>(e.geometry);
        if (e.layer == "THIN") {
            ++thin;
            EXPECT_EQ(e.lineType, LineType::SolidThin);
            EXPECT_NEAR(std::abs(l.a.x - 100), d1 / 2 * 2.0, 2 * kTableTol);
        } else {
            ++thick;
            EXPECT_EQ(e.layer, "VISIBLE");
            EXPECT_NEAR(std::abs(l.b.x - l.a.x), 10.0 * 2.0, 1e-9);
        }
    }
    EXPECT_EQ(thin, 2);
    EXPECT_EQ(thick, 1);
    // Мелкий масштаб 1:1: зазор 0,81 — линия ближе 0,8 не подходит к основной.
    Drawing d2 = Drawing::create(gostSheet(GostFormat::A3, 1, Orientation::Landscape).value()).value();
    ASSERT_TRUE(renderThreads(d2, SheetView{fv, 1.0, {100, 100}}, imgs.value()).ok());
    for (const auto& e : d2.entities())
        if (e.layer == "THIN") EXPECT_LE(std::abs(std::get<LineSeg>(e.geometry).a.x - 100), 5.0 - 0.8 + 1e-9);
}

TEST(DrawingThreadsExternal, EndViewArcThreeQuartersAtMinorDiameter) {
    auto part = threadedRod();
    const Model md = modelOf(*part);
    const auto tv = projectShape(md.binding.shape(), standardFrame(defaultFrontFrame(), StandardView::Top)).value();
    auto imgs = threadImages(md.threads, md.binding.topology(), tv);
    ASSERT_TRUE(imgs.ok()) << imgs.error().message;
    ASSERT_EQ(imgs.value().size(), 1u);
    const ThreadImage& t = imgs.value()[0];
    EXPECT_EQ(t.aspect, ThreadAspect::End);
    EXPECT_TRUE(t.external);
    EXPECT_NEAR(t.majorArc.radius, (10 - kD1Factor * 1.5) / 2, kTableTol);
    EXPECT_NEAR(std::fmod(t.majorArc.endDeg - t.majorArc.startDeg + 720.0, 360.0), 270.0, 1e-9);
    // Обозначение: крупный шаг M10 не пишется.
    EXPECT_EQ(threadDesignationText(md.threads[0].thread, "6g"), "M10-6g");
}

TEST(DrawingThreadsExternal, ConicalRcFollowsTheCone) {
    m::PartDocument doc{m::partRegistry()};
    add(doc, {"Box", "Body", "", {{"length", "60"}, {"width", "50"}, {"height", "20"}}, {}, {}, false});
    m::NamedShape s0 = built(doc);
    const m::TopoReference top = refTo(s0, planarFace(s0.shape(), gp::DZ(), 20));
    add(doc, {"HoleWizard", "Rc", "", {{"threadLength", "10"}, {"x", "30"}, {"y", "25"}, {"z", "20"}}, {{"face", {top}}},
              {{"kind", "tapped"}, {"threadStandard", "pipeTaper"}, {"size", "1/4"}, {"end", "blind"}}, false});
    doc.rebuild();
    ASSERT_EQ(info(doc, "Rc").state, m::FeatureState::Ok) << messages(info(doc, "Rc"));
    const Model md = modelOf(doc);
    ASSERT_EQ(md.threads.size(), 1u);
    const m::ThreadSpec& sp = md.threads[0].thread;
    EXPECT_NEAR(sp.taper, 1.0 / 16.0, 1e-9);
    const auto fv = projectShape(md.binding.shape(), defaultFrontFrame()).value();
    auto imgs = threadImages(md.threads, md.binding.topology(), fv);
    ASSERT_TRUE(imgs.ok()) << imgs.error().message;
    ASSERT_EQ(imgs.value().size(), 1u);
    const ThreadImage& t = imgs.value()[0];
    EXPECT_NEAR(t.taper, 1.0 / 16.0, 1e-9);
    EXPECT_NEAR(t.majorDiameter, 13.157, 1e-3);
    // Линии не параллельны оси: радиус сужается по глубине на taper/2 на единицу.
    const LineSeg& a = t.majorLines[0];
    const double dr = std::abs(a.b.x - 30) - std::abs(a.a.x - 30);
    const double dz = std::abs(a.b.y - a.a.y);
    EXPECT_NEAR(std::abs(dr) / dz, (1.0 / 16.0) / 2, 1e-9);
    EXPECT_NEAR(dz, 10.0, 1e-9);
    EXPECT_EQ(threadDesignationText(sp), "Rc1/4");
}
