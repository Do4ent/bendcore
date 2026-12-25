// Вид «Развёртка» листовой детали, линии сгиба, таблица гибов (docs/drawing/SHEET_METAL_VIEWS.md).
// Эталоны — формулы листового металла, записанные в тесте от размеров детали, а не из кода:
//   BA = π·(R + K·s)·α/180 (длина зоны гиба по нейтральному слою),
//   длина развёртки L = Σ прямых + Σ BA; прямая стенка = длина по наружной стороне − (R + s) на гиб,
//   линия сгиба — на середине зоны гиба: расстояние от ближнего края развёртки равно сумме прямых
//   участков до гиба плюс BA/2.
// Швеллер 40 × 60 × 40 (внешние размеры по стороне A), глубина 30, s = 2, R = 3, K = 0,44:
//   прямые: 35 + 50 + 35 = 120, BA = π(3 + 0,88)/2 = 6,0947, L = 120 + 2·BA = 132,1894;
//   линии сгиба на 35 + BA/2 = 38,0473 и на L − 38,0473 от края.

#include "test_drawing_document_support.hpp"
#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/line_types.hpp>
#include <bendcore/modeling/sheet_document.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <regex>

using namespace ddtest;
namespace m = bendcore::modeling;
using namespace bendcore::modeling::testutil;

namespace {

double ba(double R, double K, double s, double deg) { return std::numbers::pi * (R + K * s) * deg / 180.0; }

// Швеллер (два гиба) или уголок (один): профиль в плоскости XY, глубина вдоль Z.
struct SheetPart {
    m::PartDocument doc{m::partRegistry()};
    explicit SheetPart(bool channel, double s = 2.0, double r = 3.0, double k = 0.44, double depth = 30.0) {
        m::SheetMetalSettings st;
        st.thickness = num(s);
        st.radius = num(r);
        st.kFactor = num(k);
        EXPECT_TRUE(doc.setSheetMetal(st).ok());
        m::SketchBuilder b;
        if (channel) {
            const int p0 = b.point("0", "40", true), p1 = b.point("0", "0", true), p2 = b.point("60", "0", true), p3 = b.point("60", "40", true);
            b.line(p0, p1);
            b.line(p1, p2);
            b.line(p2, p3);
        } else {
            const int p0 = b.point("0", "40", true), p1 = b.point("0", "0", true), p2 = b.point("60", "0", true);
            b.line(p0, p1);
            b.line(p1, p2);
        }
        m::FeatureSpec sk;
        sk.type = "Sketch";
        sk.id = "Profile";
        sk.options = {{"plane", "XY"}, {"contour", "open"}};
        sk.sketch = b.build();
        const std::string sketch = add(doc, sk);
        m::FeatureSpec bf;
        bf.type = "SheetBaseFlange";
        bf.id = "Base";
        bf.parameters = {{"depth", num(depth)}};
        bf.links = {{"sketch", sketch}};
        bf.options = {{"side", "left"}};
        add(doc, bf);
        doc.rebuild();
    }
    void set(const std::string& thickness, const std::string& radius, const std::string& k) {
        m::SheetMetalSettings st = *doc.sheetMetal();
        st.thickness = thickness;
        st.radius = radius;
        st.kFactor = k;
        ASSERT_TRUE(doc.setSheetMetal(st).ok());
        doc.rebuild();
    }
};

// Лист: главный вид сверху (профиль в плоскости вида) и развёртка, таблица гибов.
DrawingDocument flatDrawing(bool withTable = true) {
    DrawingDocument d;
    SheetDef sd;
    sd.id = "S1";
    sd.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    f.toward = {0, 0, 1};
    f.right = {1, 0, 0};
    ViewDef u;
    u.id = "U";
    u.kind = ViewKind::Flat;
    sd.views = {f, u};
    if (withTable) sd.bendTable = BendTableDef{"U"};
    d.sheets().push_back(std::move(sd));
    return d;
}

const ComputedView& view(const DrawingDocument& d, const std::string& id) {
    for (const ComputedView& v : d.computedSheets().at(0).views)
        if (v.id == id) return v;
    throw std::runtime_error("no view " + id);
}

Result<UpdateReport> refresh(DrawingDocument& d, const m::PartDocument& part, views::ViewCache& cache) {
    auto snap = snapshotPart(part, d.model().properties);
    if (!snap.ok()) return snap.error();
    return d.update(snap.value(), cache);
}

// Положения линий сгиба вдоль нормали к ним от нижнего края габарита контура развёртки (мм модели).
std::vector<double> bendPositions(const ComputedView& cv) {
    std::vector<double> out;
    const views::Box2& b = cv.sheetView.view.bounds;
    for (const annotations::FlatBendLine& l : cv.bendLines) {
        const double dx = l.b.x - l.a.x, dy = l.b.y - l.a.y, len = std::hypot(dx, dy);
        const double nx = -dy / len, ny = dx / len;
        double lo = 1e300;
        for (double x : {b.minX, b.maxX})
            for (double y : {b.minY, b.maxY}) lo = std::min(lo, x * nx + y * ny);
        out.push_back(l.a.x * nx + l.a.y * ny - lo);
    }
    return out;
}

double bendLineLength(const annotations::FlatBendLine& l) { return std::hypot(l.b.x - l.a.x, l.b.y - l.a.y); }

}  // namespace

TEST(SheetMetalDrawing, FlatViewFollowsFormulaForChannel) {
    SheetPart part(true);
    DrawingDocument d = flatDrawing();
    views::ViewCache cache(8, 0);
    auto rep = refresh(d, part.doc, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const ComputedView& u = view(d, "U");
    const double BA = ba(3, 0.44, 2, 90);
    const double L = (40 - 5) + (60 - 10) + (40 - 5) + 2 * BA;
    // Габарит изображения: L × глубина 30 (сторона развёртки вдоль профиля может быть x или y).
    const double w = u.sheetView.view.bounds.width(), h = u.sheetView.view.bounds.height();
    EXPECT_NEAR(std::max(w, h), L, 1e-6);
    EXPECT_NEAR(std::min(w, h), 30.0, 1e-6);
    // Две линии сгиба на 35 + BA/2 и L − (35 + BA/2) от края, длиной 30.
    ASSERT_EQ(u.bendLines.size(), 2u);
    std::vector<double> pos = bendPositions(u);
    std::sort(pos.begin(), pos.end());
    EXPECT_NEAR(pos[0], 35 + BA / 2, 1e-6);
    EXPECT_NEAR(pos[1], L - (35 + BA / 2), 1e-6);
    for (const auto& l : u.bendLines) {
        EXPECT_NEAR(bendLineLength(l), 30.0, 1e-6);
        EXPECT_NEAR(l.angleDeg, 90.0, 1e-9);
        EXPECT_NEAR(l.allowance, BA, 1e-9);
    }
    // Контур — отрезки прямоугольника развёртки: площадь сторон = L · 30.
    EXPECT_NEAR(u.sheetView.view.bounds.width() * u.sheetView.view.bounds.height(), L * 30.0, 1e-5);
    // Надпись над видом и масштаб вида.
    EXPECT_EQ(u.kind, ViewKind::Flat);
    EXPECT_EQ(u.label.substr(0, std::string("Развёртка").size()), "Развёртка");
}

TEST(SheetMetalDrawing, BendTableRowsMatchFormulas) {
    SheetPart part(true);
    DrawingDocument d = flatDrawing();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(refresh(d, part.doc, cache).ok());
    const ComputedSheet& cs = d.computedSheets().at(0);
    ASSERT_TRUE(cs.bendTable.has_value());
    const auto& t = *cs.bendTable;
    ASSERT_EQ(t.header.size(), 7u);
    EXPECT_EQ(t.header[0], "№");
    ASSERT_EQ(t.rows.size(), 2u);
    for (std::size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(t.rows[i][0], std::to_string(i + 1));
        EXPECT_TRUE(t.rows[i][1] == "Вверх" || t.rows[i][1] == "Вниз");
        EXPECT_EQ(t.rows[i][2], "90°");
        EXPECT_EQ(t.rows[i][3], "3");
        EXPECT_EQ(t.rows[i][4], "30");
        EXPECT_EQ(t.rows[i][5], "0,44");
        // BA = π(3 + 0,44·2)/2 = 6,0947 → «6,09»
        EXPECT_EQ(t.rows[i][6], "6,09");
    }
    // Оба гиба швеллера в одну сторону.
    EXPECT_EQ(t.rows[0][1], t.rows[1][1]);
}

TEST(SheetMetalDrawing, AssociativeToThicknessRadiusAndK) {
    SheetPart part(true);
    DrawingDocument d = flatDrawing();
    views::ViewCache cache(8, 0);
    auto rep0 = refresh(d, part.doc, cache);
    ASSERT_TRUE(rep0.ok());
    const std::string hash0 = rep0.value().currentHash;
    struct Case {
        double s, r, k;
    };
    for (const Case& c : {Case{1.5, 3.0, 0.44}, Case{2.0, 4.0, 0.44}, Case{2.0, 3.0, 0.33}, Case{3.0, 5.0, 0.5}}) {
        part.set(num(c.s), num(c.r), num(c.k));
        auto rep = refresh(d, part.doc, cache);
        ASSERT_TRUE(rep.ok()) << rep.error().message;
        EXPECT_TRUE(rep.value().modelChanged);
        EXPECT_NE(rep.value().currentHash, hash0);
        const ComputedView& u = view(d, "U");
        const double B = ba(c.r, c.k, c.s, 90);
        const double L = (40 - (c.r + c.s)) * 2 + (60 - 2 * (c.r + c.s)) + 2 * B;
        EXPECT_NEAR(std::max(u.sheetView.view.bounds.width(), u.sheetView.view.bounds.height()), L, 1e-6) << c.s << " " << c.r << " " << c.k;
        std::vector<double> pos = bendPositions(u);
        std::sort(pos.begin(), pos.end());
        ASSERT_EQ(pos.size(), 2u);
        EXPECT_NEAR(pos[0], 40 - (c.r + c.s) + B / 2, 1e-6);
        EXPECT_NEAR(pos[1], L - (40 - (c.r + c.s) + B / 2), 1e-6);
        // Таблица: радиус, K и припуск перестроены.
        const auto& row = d.computedSheets().at(0).bendTable->rows.at(0);
        EXPECT_EQ(row[3], annotations::formatNumber(c.r, 2));
        EXPECT_EQ(row[5], annotations::formatNumber(c.k, 3));
        EXPECT_EQ(row[6], annotations::formatNumber(B, 2));
    }
}

TEST(SheetMetalDrawing, OrientationRotationAndFlip) {
    SheetPart part(false);  // уголок: один гиб
    views::ViewCache cache(8, 0);
    const double BA = ba(3, 0.44, 2, 90);
    const double L = 35 + 55 + BA;
    double w0 = 0, h0 = 0;
    std::string dir0;
    for (int rot : {0, 90, 180, 270}) {
        DrawingDocument d = flatDrawing();
        d.sheets()[0].views[1].flatRotation = rot;
        ASSERT_TRUE(refresh(d, part.doc, cache).ok());
        const ComputedView& u = view(d, "U");
        const double w = u.sheetView.view.bounds.width(), h = u.sheetView.view.bounds.height();
        if (rot == 0) {
            w0 = w;
            h0 = h;
            dir0 = d.computedSheets()[0].bendTable->rows[0][1];
        }
        EXPECT_NEAR(std::max(w, h), L, 1e-6);
        // Поворот на 90° и 270° меняет ширину и высоту местами, 180° — нет.
        if (rot == 90 || rot == 270) {
            EXPECT_NEAR(w, h0, 1e-6);
            EXPECT_NEAR(h, w0, 1e-6);
        } else {
            EXPECT_NEAR(w, w0, 1e-6);
            EXPECT_NEAR(h, h0, 1e-6);
        }
        // Поворот не меняет таблицу и положение линии сгиба относительно габарита.
        EXPECT_EQ(d.computedSheets()[0].bendTable->rows[0][1], dir0);
        const double p = bendPositions(u).at(0);
        EXPECT_TRUE(std::abs(p - (35 + BA / 2)) < 1e-6 || std::abs(p - (55 + BA / 2)) < 1e-6) << p;
    }
    // Вид со стороны B: направление гиба меняется на обратное, размеры те же.
    DrawingDocument d = flatDrawing();
    d.sheets()[0].views[1].flatFlip = true;
    ASSERT_TRUE(refresh(d, part.doc, cache).ok());
    EXPECT_NE(d.computedSheets()[0].bendTable->rows[0][1], dir0);
    EXPECT_NEAR(std::max(view(d, "U").sheetView.view.bounds.width(), view(d, "U").sheetView.view.bounds.height()), L, 1e-6);
    // Масштаб вида на листе: заданный масштаб (2:1) и масштаб в надписи.
    DrawingDocument s = flatDrawing();
    s.sheets()[0].views[1].scale = views::ScaleRatio{1, 2};
    ASSERT_TRUE(refresh(s, part.doc, cache).ok());
    const ComputedView& u = view(s, "U");
    EXPECT_NEAR(u.scale.value(), 0.5, 1e-12);
    EXPECT_NE(u.label.find("1:2"), std::string::npos);
}

TEST(SheetMetalDrawing, DiagnosticsForNonSheetPartAndDimensions) {
    auto flange = makeFlange();
    DrawingDocument d = flatDrawing();
    views::ViewCache cache(8, 0);
    auto snap = snapshotPart(*flange, d.model().properties);
    ASSERT_TRUE(snap.ok());
    EXPECT_EQ(snap.value().flat, nullptr);
    auto rep = d.update(snap.value(), cache);
    ASSERT_FALSE(rep.ok());
    EXPECT_NE(rep.error().message.find("flat pattern"), std::string::npos) << rep.error().message;
    // Размеры на развёртке не ставятся.
    DrawingDocument d2 = flatDrawing();
    d2.sheets()[0].dimensions.push_back(dimension("D1", "U", annotations::DimensionType::Horizontal, {}));
    EXPECT_FALSE(d2.validate().ok());
    // Таблица гибов — только у развёртки; поворот — кратно 90°.
    DrawingDocument d3 = flatDrawing();
    d3.sheets()[0].bendTable = BendTableDef{"F"};
    EXPECT_FALSE(d3.validate().ok());
    DrawingDocument d4 = flatDrawing();
    d4.sheets()[0].views[1].flatRotation = 45;
    EXPECT_FALSE(d4.validate().ok());
    DrawingDocument d5 = flatDrawing();
    d5.sheets()[0].views[0].flatFlip = true;  // не у развёртки
    EXPECT_FALSE(d5.validate().ok());
}

TEST(SheetMetalDrawing, FlatOnlySheetAndFileRoundTrip) {
    SheetPart part(true);
    DrawingDocument d;
    SheetDef sd;
    sd.id = "S1";
    sd.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef u;
    u.id = "U";
    u.kind = ViewKind::Flat;
    u.flatRotation = 90;
    u.flatFlip = true;
    u.bendLines = false;
    sd.views = {u};
    sd.bendTable = BendTableDef{"U"};
    d.sheets().push_back(std::move(sd));
    views::ViewCache cache(8, 0);
    auto rep = refresh(d, part.doc, cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_TRUE(view(d, "U").bendLines.empty());
    const std::string text = d.toJson().value();
    // The new fields are optional; the file carries the current format version.
    EXPECT_NE(text.find("\"version\": " + std::to_string(DrawingDocument::kFormatVersion)), std::string::npos);
    EXPECT_NE(text.find("\"flat\""), std::string::npos);
    int ver = 0;
    auto loaded = DrawingDocument::fromJson(text, &ver);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(ver, DrawingDocument::kFormatVersion);
    EXPECT_EQ(loaded.value().toJson().value(), text);
    const ViewDef& lv = loaded.value().sheets()[0].views[0];
    EXPECT_EQ(lv.kind, ViewKind::Flat);
    EXPECT_EQ(lv.flatRotation, 90);
    EXPECT_TRUE(lv.flatFlip);
    EXPECT_FALSE(lv.bendLines);
    ASSERT_TRUE(loaded.value().sheets()[0].bendTable.has_value());
    EXPECT_EQ(loaded.value().sheets()[0].bendTable->view, "U");
    // Прежний файл (без полей развёртки) читается и сохраняется без них.
    DrawingDocument plain = flatDrawing(false);
    plain.sheets()[0].views.pop_back();
    const std::string old = plain.toJson().value();
    EXPECT_EQ(old.find("bendTable"), std::string::npos);
    EXPECT_EQ(old.find("flatRotation"), std::string::npos);
    ASSERT_TRUE(DrawingDocument::fromJson(old).ok());
    // Таблица гибов, ссылающаяся не на развёртку, — ошибка чтения.
    std::string bad = text;
    const std::size_t at = bad.find("\"bendTable\"");
    ASSERT_NE(at, std::string::npos);
    const std::size_t v0 = bad.find("\"view\": \"U\"", at);
    ASSERT_NE(v0, std::string::npos);
    bad.replace(v0, std::string("\"view\": \"U\"").size(), "\"view\": \"Z\"");
    EXPECT_FALSE(DrawingDocument::fromJson(bad).ok());
}

TEST(SheetMetalDrawing, ExportContainsBendLinesTableAndLabel) {
    SheetPart part(true);
    DrawingDocument d = flatDrawing();
    views::ViewCache cache(8, 0);
    ASSERT_TRUE(refresh(d, part.doc, cache).ok());
    auto sheets = d.render(dv2test::systemFont());
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& dr = sheets.value()[0];
    const ComputedView& u = view(d, "U");
    const std::string dir = dv2test::outPath("sheet_metal");
    std::filesystem::create_directories(dir);

    // Состав чертежа: линии сгиба — штрихпунктирная с двумя точками (ГОСТ 2.303, п. 9) на слое BEND,
    // координаты — линии сгиба вида в масштабе листа.
    std::vector<const LineSeg*> bendSegs;
    for (const Entity& e : dr.entities())
        if (e.layer == "BEND") {
            EXPECT_EQ(e.lineType, LineType::DashDotDot);
            bendSegs.push_back(std::get_if<LineSeg>(&e.geometry));
        }
    ASSERT_EQ(bendSegs.size(), 2u);
    for (std::size_t i = 0; i < 2; ++i) {
        ASSERT_NE(bendSegs[i], nullptr);
        const Point2 a = u.sheetView.toSheet(u.bendLines[i].a), b = u.sheetView.toSheet(u.bendLines[i].b);
        EXPECT_NEAR(bendSegs[i]->a.x, a.x, 1e-9);
        EXPECT_NEAR(bendSegs[i]->a.y, a.y, 1e-9);
        EXPECT_NEAR(bendSegs[i]->b.x, b.x, 1e-9);
        EXPECT_NEAR(bendSegs[i]->b.y, b.y, 1e-9);
        EXPECT_NEAR(std::hypot(bendSegs[i]->b.x - bendSegs[i]->a.x, bendSegs[i]->b.y - bendSegs[i]->a.y), 30.0 * u.scale.value(), 1e-6);
    }

    // DXF: те же линии (слой BEND, тип линии из таблицы типов), тексты таблицы и надписи, номера гибов.
    ASSERT_TRUE(saveToFile(dir + "/flat.dxf", writeDxf(dr).value()).ok());
    const std::string dxfText = dv2test::readFile(dir + "/flat.dxf");
    const dv2test::DxfFile dxf = dv2test::parseDxf(dxfText);
    const auto* ents = dxf.section("ENTITIES");
    ASSERT_NE(ents, nullptr);
    std::size_t bendLines = 0;
    for (const auto& e : *ents)
        if (e.type == "LINE" && e.first(8).value_or("") == "BEND") {
            ++bendLines;
            EXPECT_EQ(e.first(6).value_or(""), defaultLineTypeSpec(LineType::DashDotDot).dxfName);
        }
    EXPECT_EQ(bendLines, 2u);
    const DxfContent content = readDxf(dir + "/flat.dxf");
    for (const char* text : {"Таблица гибов", "№", "Направление", "Угол", "R, мм", "Длина, мм", "K", "Припуск, мм", "90°", "0,44", "6,09"})
        EXPECT_TRUE(hasText(content, text)) << text;
    EXPECT_TRUE(hasText(content, u.label));
    EXPECT_TRUE(hasText(content, "1"));
    EXPECT_TRUE(hasText(content, "2"));
    // Знак «развёрнуто» — дуга 270° и стрелка рядом с надписью: на листе есть ARC слоя SYMBOLS.
    bool sign = false;
    for (const auto& e : *ents) sign = sign || (e.type == "ARC" && e.first(8).value_or("") == "SYMBOLS");
    EXPECT_TRUE(sign);

    // SVG: штриховка линий сгиба (stroke-dasharray) и текст таблицы.
    ASSERT_TRUE(saveToFile(dir + "/flat.svg", writeSvg(dr).value()).ok());
    const std::string svg = dv2test::readFile(dir + "/flat.svg");
    // Шаблон штрихов (6 чисел) задан в SVG для обеих линий сгиба.
    {
        const std::regex dash(R"(stroke-dasharray="(-?[0-9.]+,){5}-?[0-9.]+")");
        EXPECT_EQ(std::distance(std::sregex_iterator(svg.begin(), svg.end(), dash), std::sregex_iterator()), 2);
    }
    EXPECT_NE(svg.find("Таблица гибов"), std::string::npos);

    // PDF: шаблон штрихов линии «штрихпунктирная с двумя точками» (6 чисел) в потоке страницы.
    ASSERT_TRUE(saveToFile(dir + "/flat.pdf", writePdf(dr).value()).ok());
    const dv2test::PdfFile pdf = dv2test::parsePdf(dv2test::readFile(dir + "/flat.pdf"));
    std::size_t withPattern = 0;
    const std::regex six(R"(\[(-?[0-9.]+ ){5}-?[0-9.]+\] 0 d)");
    for (const auto& o : pdf.objects) {
        auto it = std::sregex_iterator(o.stream.begin(), o.stream.end(), six);
        withPattern += std::size_t(std::distance(it, std::sregex_iterator()));
    }
    EXPECT_GE(withPattern, 1u);
}

// Деталь из файла с кэшем формы (так её сохраняет редактор): развёртка строится так же, как у
// только что перестроенной детали.
TEST(SheetMetalDrawing, PartLoadedWithShapeCacheGivesTheSameFlatPattern) {
    SheetPart part(true);
    auto text = part.doc.toJson({.includeCache = true});
    ASSERT_TRUE(text.ok());
    auto loaded = m::PartDocument::fromJson(text.value(), m::partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    DrawingDocument d = flatDrawing();
    views::ViewCache cache(8, 0);
    auto rep = refresh(d, loaded.value(), cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    const ComputedView& u = view(d, "U");
    EXPECT_NEAR(std::max(u.sheetView.view.bounds.width(), u.sheetView.view.bounds.height()), (40 - 5) * 2 + 50 + 2 * ba(3, 0.44, 2, 90), 1e-6);
}

// Деталь для сценариев интерфейса и узла: швеллер с переменными s (толщина), R (радиус) и K
// (коэффициент); tests/wasm/fixtures/sheet_channel.part.json. Файл пишется только при заданной
// переменной BENDCORE_WRITE_FIXTURES (папка), в обычном прогоне тест ничего не пишет.
TEST(SheetMetalDrawing, WriteChannelFixture) {
    const char* dir = std::getenv("BENDCORE_WRITE_FIXTURES");
    if (!dir) GTEST_SKIP() << "BENDCORE_WRITE_FIXTURES is not set";
    SheetPart part(true);
    setVar(part.doc, "s", 2.0);
    setVar(part.doc, "R", 3.0);
    setVar(part.doc, "K", 0.44);
    m::SheetMetalSettings st = *part.doc.sheetMetal();
    st.thickness = "s";
    st.radius = "R";
    st.kFactor = "K";
    ASSERT_TRUE(part.doc.setSheetMetal(st).ok());
    part.doc.rebuild();
    ASSERT_TRUE(m::documentFlatPattern(part.doc).ok());
    auto text = part.doc.toJson();
    ASSERT_TRUE(text.ok());
    ASSERT_TRUE(saveToFile(std::string(dir) + "/sheet_channel.part.json", text.value()).ok());
}
