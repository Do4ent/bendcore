// Таблица отверстий (docs/drawing/SHEET_METAL_VIEWS.md, «Таблица отверстий»): распознавание по
// геометрии модели, координаты от базы, обозначения, описание и количество, метки на виде,
// ассоциативность. Эталон — аналитические координаты построения детали, записанные в тесте.
// Фланец: 6 отверстий Ø10 на окружности BC/2 = 47,5, первое на оси X, шаг 60°.

#include "test_drawing_document_support.hpp"
#include "../modeling/modeling_document_test_util.hpp"
#include "../modeling/reference_parts.hpp"

#include <bendcore/drawing_v2/export.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>

using namespace ddtest;
namespace m = bendcore::modeling;
using namespace bendcore::modeling::testutil;
using namespace bendcore::modeling::refparts;
using bendcore::drawing_v2::annotations::HoleMarking;

namespace {

// Брусок 60 × 50 × 20 (угол в начале координат), отверстия сверху по мастеру отверстий.
struct Plate {
    m::PartDocument doc{m::partRegistry()};
    m::TopoReference top;
    Plate() {
        add(doc, {"Box", "Body", "", {{"length", "60"}, {"width", "50"}, {"height", "20"}}, {}, {}, false});
        m::NamedShape s = built(doc);
        top = refTo(s, planarFace(s.shape(), gp::DZ(), 20));
    }
    void hole(const std::string& id, std::map<std::string, std::string> params, std::map<std::string, std::string> options) {
        add(doc, {"HoleWizard", id, "", std::move(params), {{"face", {top}}}, std::move(options), false});
    }
};

DrawingDocument topDrawing(HoleMarking marking, bool flat = false) {
    DrawingDocument d;
    SheetDef sd;
    sd.id = "S1";
    sd.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    f.toward = {0, 0, 1};
    f.right = {1, 0, 0};
    sd.views = {f};
    annotations::HoleTableDef t;
    t.id = "H1";
    t.view = "F";
    t.marking = marking;
    sd.holeTables.push_back(t);
    (void)flat;
    d.sheets().push_back(std::move(sd));
    return d;
}

Result<UpdateReport> refresh(DrawingDocument& d, const m::PartDocument& part, views::ViewCache& cache) {
    auto snap = snapshotPart(part, d.model().properties);
    if (!snap.ok()) return snap.error();
    return d.update(snap.value(), cache);
}

const annotations::HoleTable& table(const DrawingDocument& d, std::size_t i = 0) {
    const auto& t = d.computedSheets().at(0).holeTables.at(i);
    if (!t) throw std::runtime_error("hole table not built");
    return *t;
}

}  // namespace

TEST(DrawingHoles, FlangeBoltCircleCoordinatesMatchConstruction) {
    auto flange = makeFlange();
    DrawingDocument d = topDrawing(HoleMarking::PerHole);
    views::ViewCache cache(8, 0);
    auto rep = refresh(d, *flange, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const auto& t = table(d);
    // 6 отверстий Ø10 на окружности и центральное Ø40 (две грани входа: торец ступицы и фланец).
    ASSERT_EQ(t.holes.size(), 7u);
    ASSERT_EQ(t.rows.size(), 7u);
    // Типоразмеры по первой встрече при обходе (x, затем y): левое Ø10 — A (6 шт.), Ø40 — B.
    ASSERT_EQ(t.typeMarks.size(), 2u);
    EXPECT_EQ(t.typeDescriptions[0], "⌀10 сквозное");
    EXPECT_EQ(t.typeCounts[0], 6u);
    EXPECT_EQ(t.typeDescriptions[1], "⌀40 сквозное");
    EXPECT_EQ(t.typeCounts[1], 1u);
    for (const auto& h : t.holes) {
        EXPECT_TRUE(h.through);
        EXPECT_NEAR(h.diameter, h.position.x * h.position.x + h.position.y * h.position.y < 1e-6 ? 40.0 : 10.0, 1e-9);
    }
    // Положения центров относительно базы: аналитически (47,5·cos 60°k, 47,5·sin 60°k) минус база.
    std::vector<Point2> expect;
    for (int k = 0; k < 6; ++k) expect.push_back({47.5 * std::cos(k * std::numbers::pi / 3), 47.5 * std::sin(k * std::numbers::pi / 3)});
    expect.push_back({0, 0});
    for (const auto& r : t.rows) {
        const Point2 p{r.x + t.origin.x, r.y + t.origin.y};
        bool found = false;
        for (const Point2& e : expect) found = found || (std::abs(p.x - e.x) < 1e-6 && std::abs(p.y - e.y) < 1e-6);
        EXPECT_TRUE(found) << r.mark << " " << p.x << "," << p.y;
    }
    // База по умолчанию — левый нижний угол граней отверстий: габарит фланца (D = 120), центры
    // отсчитываются от (−60, −60) либо от угла с учётом фаски кромки — но не от нуля модели.
    EXPECT_LE(t.origin.x, -58.0);
    EXPECT_LE(t.origin.y, -58.0);
    // Метки внутри типоразмера: A1..A6 без повторов.
    std::vector<std::string> marks;
    for (const auto& r : t.rows) marks.push_back(r.mark);
    std::sort(marks.begin(), marks.end());
    EXPECT_EQ(marks, (std::vector<std::string>{"A1", "A2", "A3", "A4", "A5", "A6", "B1"}));

    // Сдвиг базы на (10, 20) сдвигает координаты на (−10, −20).
    DrawingDocument s = topDrawing(HoleMarking::PerHole);
    s.sheets()[0].holeTables[0].originShift = {10, 20};
    ASSERT_TRUE(refresh(s, *flange, cache).ok());
    const auto& t2 = table(s);
    EXPECT_NEAR(t2.origin.x - t.origin.x, 10.0, 1e-9);
    EXPECT_NEAR(t2.origin.y - t.origin.y, 20.0, 1e-9);
    for (std::size_t i = 0; i < t.rows.size(); ++i) {
        EXPECT_NEAR(t.rows[i].x - t2.rows[i].x, 10.0, 1e-9);
        EXPECT_NEAR(t.rows[i].y - t2.rows[i].y, 20.0, 1e-9);
    }
    // По типоразмерам: строки «A — ⌀10 сквозное — 6», «B — ⌀40 сквозное — 1».
    DrawingDocument bt = topDrawing(HoleMarking::ByType);
    ASSERT_TRUE(refresh(bt, *flange, cache).ok());
    ASSERT_EQ(table(bt).rows.size(), 2u);
    EXPECT_EQ(table(bt).rows[0].mark, "A");
    EXPECT_EQ(table(bt).rows[0].count, 6u);
    EXPECT_EQ(table(bt).rows[0].description, "⌀10 сквозное");
}

TEST(DrawingHoles, WizardHolesTypesDescriptionsAndAssociativity) {
    Plate p;
    // Сквозное Ø9 с цековкой Ø15 × 9 (M8, ряд 2) в двух местах, глухая резьба M10×1,25 глубиной 12,
    // простое сквозное Ø6,6.
    p.hole("Cb1", {{"thread", "8"}, {"x", "15"}, {"y", "15"}, {"z", "20"}}, {{"kind", "clearance"}, {"head", "counterbore"}, {"clearanceRow", "2"}, {"end", "through"}});
    p.hole("Cb2", {{"thread", "8"}, {"x", "45"}, {"y", "15"}, {"z", "20"}}, {{"kind", "clearance"}, {"head", "counterbore"}, {"clearanceRow", "2"}, {"end", "through"}});
    p.hole("Tap", {{"thread", "10"}, {"pitch", "1.25"}, {"threadLength", "12"}, {"x", "30"}, {"y", "35"}, {"z", "20"}},
           {{"kind", "tapped"}, {"end", "blind"}, {"drillPoint", "false"}});
    p.hole("Pl", {{"diameter", "6.6"}, {"x", "10"}, {"y", "40"}, {"z", "20"}}, {{"kind", "plain"}, {"end", "through"}});
    p.doc.rebuild();
    for (const char* id : {"Cb1", "Cb2", "Tap", "Pl"}) ASSERT_EQ(info(p.doc, id).state, m::FeatureState::Ok) << id << messages(info(p.doc, id));

    DrawingDocument d = topDrawing(HoleMarking::PerHole);
    views::ViewCache cache(8, 0);
    auto rep = refresh(d, p.doc, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const auto& t = table(d);
    ASSERT_EQ(t.holes.size(), 4u);
    // База — левый нижний угол грани (0, 0): координаты равны заданным в мастере.
    EXPECT_NEAR(t.origin.x, 0.0, 1e-9);
    EXPECT_NEAR(t.origin.y, 0.0, 1e-9);
    ASSERT_EQ(t.typeMarks.size(), 3u);
    // Порядок типоразмеров — по первой встрече при обходе (x, затем y): ⌀6,6 (x=10), цековки (x=15), резьба (x=30).
    EXPECT_EQ(t.typeDescriptions[0], "⌀6,6 сквозное");
    EXPECT_NE(t.typeDescriptions[1].find("⌀9 сквозное"), std::string::npos) << t.typeDescriptions[1];
    EXPECT_NE(t.typeDescriptions[1].find("цековка ⌀15"), std::string::npos);
    EXPECT_NE(t.typeDescriptions[1].find("глуб. 9"), std::string::npos);
    EXPECT_EQ(t.typeCounts[1], 2u);
    EXPECT_NE(t.typeDescriptions[2].find("M10×1,25-6H"), std::string::npos) << t.typeDescriptions[2];
    EXPECT_NE(t.typeDescriptions[2].find("резьба 12"), std::string::npos);
    auto rowOf = [&](const std::string& mark) -> const annotations::HoleTableRowData& {
        for (const auto& r : t.rows)
            if (r.mark == mark) return r;
        throw std::runtime_error("no mark " + mark);
    };
    EXPECT_NEAR(rowOf("A1").x, 10, 1e-6);
    EXPECT_NEAR(rowOf("A1").y, 40, 1e-6);
    EXPECT_NEAR(rowOf("B1").x, 15, 1e-6);
    EXPECT_NEAR(rowOf("B1").y, 15, 1e-6);
    EXPECT_NEAR(rowOf("B2").x, 45, 1e-6);
    EXPECT_NEAR(rowOf("C1").x, 30, 1e-6);
    EXPECT_NEAR(rowOf("C1").y, 35, 1e-6);

    // Ассоциативность: смещение отверстия и смена диаметра перестраивают таблицу.
    ASSERT_TRUE(p.doc.setParameter("Pl", "x", "22").ok());
    ASSERT_TRUE(p.doc.setParameter("Pl", "diameter", "5.5").ok());
    p.doc.rebuild();
    auto rep2 = refresh(d, p.doc, cache);
    ASSERT_TRUE(rep2.ok()) << rep2.error().message;
    EXPECT_TRUE(rep2.value().modelChanged);
    const auto& t2 = table(d);
    bool seen = false;
    for (const auto& r : t2.rows)
        if (r.description == "⌀5,5 сквозное") {
            seen = true;
            EXPECT_NEAR(r.x, 22, 1e-6);
            EXPECT_NEAR(r.y, 40, 1e-6);
        }
    EXPECT_TRUE(seen);

    // Экспорт: DXF с текстами таблицы (метки, координаты, описание) и метками у отверстий.
    auto sheets = d.render(dv2test::systemFont());
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const std::string dir = dv2test::outPath("holes");
    std::filesystem::create_directories(dir);
    ASSERT_TRUE(saveToFile(dir + "/holes.dxf", writeDxf(sheets.value()[0]).value()).ok());
    const DxfContent c = readDxf(dir + "/holes.dxf");
    for (const char* s : {"A1", "A2", "B1", "C1", "⌀5,5 сквозное", "22", "40"}) EXPECT_TRUE(hasText(c, s)) << s;
}

TEST(DrawingHoles, ErrorsForMissingHolesAndFlatOrigin) {
    // Вид деталей без отверстий — предупреждение, таблица не строится.
    Plate p;
    DrawingDocument d = topDrawing(HoleMarking::PerHole);
    views::ViewCache cache(8, 0);
    auto rep = refresh(d, p.doc, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_FALSE(d.computedSheets().at(0).holeTables.at(0).has_value());
    // Таблица на несуществующем виде не проходит проверку.
    DrawingDocument bad = topDrawing(HoleMarking::PerHole);
    bad.sheets()[0].holeTables[0].view = "Z";
    EXPECT_FALSE(bad.validate().ok());
    // Файл: таблица отверстий читается и пишется без потерь.
    DrawingDocument r = topDrawing(HoleMarking::ByType);
    r.sheets()[0].holeTables[0].originShift = {5, 6};
    r.sheets()[0].holeTables[0].marks = false;
    const std::string text = r.toJson().value();
    auto loaded = DrawingDocument::fromJson(text);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().toJson().value(), text);
    EXPECT_EQ(loaded.value().sheets()[0].holeTables[0].marking, HoleMarking::ByType);
    EXPECT_FALSE(loaded.value().sheets()[0].holeTables[0].marks);
}

// Деталь для сценариев интерфейса и узла: брусок 60 × 50 × 20 с двумя цековками Ø15 × 9 (сквозное
// Ø9), резьбой M10×1,25 глубиной 12 и сквозным Ø6,6; положение первой цековки — переменная hx.
// tests/wasm/fixtures/hole_plate.part.json. Файл пишется только при заданной переменной
// BENDCORE_WRITE_FIXTURES (папка).
TEST(DrawingHoles, WriteHolePlateFixture) {
    const char* dir = std::getenv("BENDCORE_WRITE_FIXTURES");
    if (!dir) GTEST_SKIP() << "BENDCORE_WRITE_FIXTURES is not set";
    Plate p;
    setVar(p.doc, "hx", 15.0);
    p.hole("Cb1", {{"thread", "8"}, {"x", "hx"}, {"y", "15"}, {"z", "20"}}, {{"kind", "clearance"}, {"head", "counterbore"}, {"clearanceRow", "2"}, {"end", "through"}});
    p.hole("Cb2", {{"thread", "8"}, {"x", "45"}, {"y", "15"}, {"z", "20"}}, {{"kind", "clearance"}, {"head", "counterbore"}, {"clearanceRow", "2"}, {"end", "through"}});
    p.hole("Tap", {{"thread", "10"}, {"pitch", "1.25"}, {"threadLength", "12"}, {"x", "30"}, {"y", "35"}, {"z", "20"}},
           {{"kind", "tapped"}, {"end", "blind"}, {"drillPoint", "false"}});
    p.hole("Pl", {{"diameter", "6.6"}, {"x", "10"}, {"y", "40"}, {"z", "20"}}, {{"kind", "plain"}, {"end", "through"}});
    p.doc.rebuild();
    auto text = p.doc.toJson();
    ASSERT_TRUE(text.ok());
    ASSERT_TRUE(saveToFile(std::string(dir) + "/hole_plate.part.json", text.value()).ok());
}
