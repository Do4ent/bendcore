// Подложка листа из DXF (docs/drawing/DXF_IMPORT.md, «Подложка листа чертежа»): разбор файла в
// дюймах со слоями (выключенный слой, пространство листа, нечитаемый примитив), перенос на лист
// сдвигом и масштабом, сохранение в файле чертежа, экспорт листа в DXF — координаты примитивов
// слоя UNDERLAY в выходном файле (наш разбор и ezdxf) = position + scale·25,4·координаты DXF.

#include "test_drawing_document_support.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace ddtest;
using bendcore::modeling::ElementKind;

namespace {

std::string g(int code, const std::string& v) { return std::to_string(code) + "\n" + v + "\n"; }
std::string g(int code, double v) {
    std::ostringstream os;
    os.precision(17);
    os << v;
    return g(code, os.str());
}

// DXF R2000 в дюймах: слои CONTOUR (CONTINUOUS), AXES (CENTER), FROZEN (заморожен).
std::string inchDxf() {
    std::string s;
    s += g(0, "SECTION") + g(2, "HEADER") + g(9, "$ACADVER") + g(1, "AC1015") + g(9, "$INSUNITS") + g(70, "1") +
         g(0, "ENDSEC");
    s += g(0, "SECTION") + g(2, "TABLES") + g(0, "TABLE") + g(2, "LAYER");
    for (auto [name, flags, lt] : {std::tuple{"CONTOUR", "0", "CONTINUOUS"}, std::tuple{"AXES", "0", "CENTER"},
                                   std::tuple{"FROZEN", "1", "CONTINUOUS"}})
        s += g(0, "LAYER") + g(2, name) + g(70, flags) + g(62, "7") + g(6, lt);
    s += g(0, "ENDTAB") + g(0, "ENDSEC");
    s += g(0, "SECTION") + g(2, "ENTITIES");
    auto line = [&](const char* layer, double x0, double y0, double x1, double y1, bool paper = false) {
        s += g(0, "LINE") + g(8, layer);
        if (paper) s += g(67, "1");
        s += g(10, x0) + g(20, y0) + g(11, x1) + g(21, y1);
    };
    line("CONTOUR", 0, 0, 4, 0);
    line("AXES", 0, 1, 4, 1);
    line("FROZEN", 0, 0, 4, 2);
    line("CONTOUR", 0, 0, 1, 1, true);
    s += g(0, "CIRCLE") + g(8, "CONTOUR") + g(10, 2.0) + g(20, 1.0) + g(40, 0.5);
    s += g(0, "ARC") + g(8, "CONTOUR") + g(10, 0.0) + g(20, 1.0) + g(40, 1.0) + g(50, 90.0) + g(51, 270.0);
    // Полуокружность выпуклостью 1 от (4, 0) к (4, 2): дуга против часовой стрелки с центром (4, 1).
    s += g(0, "LWPOLYLINE") + g(8, "CONTOUR") + g(90, "2") + g(70, "0") + g(10, 4.0) + g(20, 0.0) + g(42, 1.0) +
         g(10, 4.0) + g(20, 2.0);
    // Кубическая кривая Безье (0, 2) – (1, 3) – (3, 3) – (4, 2): середина (2, 2,75).
    s += g(0, "SPLINE") + g(8, "CONTOUR") + g(70, "8") + g(71, "3") + g(72, "8") + g(73, "4");
    for (double k : {0, 0, 0, 0, 1, 1, 1, 1}) s += g(40, k);
    for (auto [x, y] : {std::pair{0.0, 2.0}, {1.0, 3.0}, {3.0, 3.0}, {4.0, 2.0}}) s += g(10, x) + g(20, y) + g(30, 0.0);
    s += g(0, "TEXT") + g(8, "CONTOUR") + g(10, 0.5) + g(20, 0.25) + g(40, 0.14) + g(1, "UNDERLAY-A");
    s += g(0, "ELLIPSE") + g(8, "CONTOUR") + g(10, 2.0) + g(20, 1.0) + g(11, 1.0) + g(21, 0.0) + g(40, 0.5) +
         g(41, 0.0) + g(42, 6.283185307179586);
    s += g(0, "ENDSEC") + g(0, "EOF");
    return s;
}

}  // namespace

TEST(DrawingUnderlay, ImportPlaceExport) {
    auto imp = underlayFromDxf(inchDxf(), {.id = "U1", .source = "plate.dxf"});
    ASSERT_TRUE(imp.ok()) << imp.error().message;
    const UnderlayImport& u = imp.value();
    EXPECT_EQ(u.counts.at("LINE"), 2);
    EXPECT_EQ(u.counts.at("CIRCLE"), 1);
    EXPECT_EQ(u.counts.at("ARC"), 1);
    EXPECT_EQ(u.counts.at("POLYLINE"), 1);
    EXPECT_EQ(u.counts.at("SPLINE"), 1);
    EXPECT_EQ(u.counts.at("TEXT"), 1);
    EXPECT_EQ(u.skipped.at("layer off"), 1);
    EXPECT_EQ(u.skipped.at("paper space"), 1);
    EXPECT_EQ(u.skipped.at("ELLIPSE"), 1);
    // Габарит в мм: x — от дуги R 1 in у x = 0 (до −1 in) до полуокружности у x = 4 (до 5 in).
    ASSERT_TRUE(u.bounds);
    EXPECT_NEAR(u.bounds->x0, -25.4, 1e-9);
    EXPECT_NEAR(u.bounds->x1, 5 * 25.4, 1e-9);
    EXPECT_NEAR(u.bounds->y0, 0.0, 1e-9);
    EXPECT_NEAR(u.bounds->y1, 3 * 25.4 * 0.75 + 2 * 25.4 * 0.25, 1e-6);  // вершина кривой Безье (2, 2,75 in)
    // Ось на слое с типом линии CENTER — штрихпунктирная тонкая.
    int dashDot = 0;
    for (const Entity& e : u.item.entities) dashDot += e.lineType == LineType::DashDotThin;
    EXPECT_EQ(dashDot, 1);

    // Без единиц — мм с предупреждением; явный множитель — без предупреждения.
    std::string noUnits = inchDxf();
    noUnits.replace(noUnits.find("$INSUNITS\n70\n1\n"), std::string("$INSUNITS\n70\n1\n").size(), "$INSUNITS\n70\n0\n");
    auto mm = underlayFromDxf(noUnits, {});
    ASSERT_TRUE(mm.ok());
    EXPECT_NEAR(mm.value().bounds->x1, 5.0, 1e-9);
    EXPECT_FALSE(mm.value().warnings.empty());
    auto cm = underlayFromDxf(noUnits, {.unitMm = 10.0});
    ASSERT_TRUE(cm.ok());
    EXPECT_NEAR(cm.value().bounds->x1, 50.0, 1e-9);
    EXPECT_TRUE(cm.value().warnings.empty());
    auto chosen = underlayFromDxf(inchDxf(), {.layers = {"AXES"}});
    ASSERT_TRUE(chosen.ok());
    EXPECT_EQ(chosen.value().item.entities.size(), 1u);
    EXPECT_FALSE(underlayFromDxf(inchDxf(), {.layers = {"NONE"}}).ok());

    // Лист с видом кронштейна и подложкой: начало DXF — в точку (100, 60), масштаб 1:2.
    const TrueTypeFont* font = dv2test::systemFont();
    auto part = makeBracket();
    auto snap = snapshotPart(*part, {"РД.10.001", "Кронштейн", "Сталь 20", 7850.0});
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    DrawingDocument doc;
    doc.model().kind = ModelKind::Part;
    doc.model().path = "bracket.json";
    doc.setFont(font);
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    ViewDef f;
    f.id = "F";
    s.views.push_back(f);
    UnderlayItem item = u.item;
    item.position = {100, 60};
    item.scale = 0.5;
    s.underlays.push_back(item);
    doc.sheets().push_back(std::move(s));
    views::ViewCache cache(8, 2);
    auto rep = doc.update(snap.value(), cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;

    auto sheets = doc.render(font);
    ASSERT_TRUE(sheets.ok()) << sheets.error().message;
    const Drawing& d = sheets.value()[0];
    ASSERT_NE(d.findLayer(kUnderlayLayer), nullptr);
    std::size_t onLayer = 0;
    bool textOk = false;
    for (const Entity& e : d.entities()) {
        if (e.layer != kUnderlayLayer) continue;
        ++onLayer;
        EXPECT_NE(e.lineType, LineType::SolidThick);
        if (const auto* t = std::get_if<Text>(&e.geometry)) {
            // 0,14 in · 25,4 · 0,5 = 1,78 мм → ближайшая высота ряда ГОСТ 2.304 — 2,5.
            EXPECT_DOUBLE_EQ(t->height, 2.5);
            EXPECT_NEAR(t->position.x, 100 + 0.5 * 0.5 * 25.4, 1e-9);
            textOk = true;
        }
    }
    EXPECT_EQ(onLayer, u.item.entities.size());
    EXPECT_TRUE(textOk);

    // Файл чертежа: подложка сохраняется и читается без потерь.
    auto json = doc.toJson();
    ASSERT_TRUE(json.ok());
    auto loaded = DrawingDocument::fromJson(json.value());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    ASSERT_EQ(loaded.value().sheets()[0].underlays.size(), 1u);
    EXPECT_EQ(loaded.value().sheets()[0].underlays[0].source, "plate.dxf");
    EXPECT_EQ(loaded.value().toJson().value(), json.value());
    // Неверный масштаб — ошибка проверки документа.
    {
        DrawingDocument bad = loaded.value();
        bad.sheets()[0].underlays[0].scale = 0;
        EXPECT_FALSE(bad.validate().ok());
    }

    // Экспорт: отрезок CONTOUR (0, 0)–(4, 0) in → (100, 60)–(150,8, 60) на слое UNDERLAY.
    const std::string dir = dv2test::outPath("underlay");
    ExportKitOptions ko;
    ko.directory = dir;
    ko.baseName = "underlay";
    ko.font = font;
    auto kit = exportKit(doc, nullptr, ko);
    ASSERT_TRUE(kit.ok()) << kit.error().message;
    const std::string dxf = dir + "/underlay_S1.dxf";
    const DxfContent dc = readDxf(dxf);
    bool contour = false, axis = false;
    for (const auto& l : dc.lines) {
        if (l.layer != kUnderlayLayer) continue;
        auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
        contour = contour || (near(l.x0, 100) && near(l.y0, 60) && near(l.x1, 150.8) && near(l.y1, 60));
        axis = axis || (near(l.x0, 100) && near(l.y0, 60 + 12.7) && near(l.x1, 150.8) && near(l.y1, 60 + 12.7));
    }
    EXPECT_TRUE(contour);
    EXPECT_TRUE(axis);

    // ezdxf: окружность, дуги (своя и из полилинии), ломаная сплайна — в масштабе листа.
    const char* py = std::getenv("BENDCORE_PYTHON_EZDXF");
    if (!py || !*py) return;
    const std::string script =
        "import sys, ezdxf\n"
        "doc = ezdxf.readfile(sys.argv[1])\n"
        "assert len(doc.audit().errors) == 0\n"
        "q = doc.modelspace().query('*[layer==\"UNDERLAY\"]')\n"
        "for e in q.query('CIRCLE'): print('C %.6f %.6f %.6f' % (e.dxf.center.x, e.dxf.center.y, e.dxf.radius))\n"
        "for e in q.query('ARC'): print('A %.6f %.6f %.6f %.6f %.6f' % (e.dxf.center.x, e.dxf.center.y, e.dxf.radius,"
        " e.dxf.start_angle, e.dxf.end_angle))\n"
        "for e in q.query('LWPOLYLINE'):\n"
        "    p = list(e.vertices_in_wcs())\n"
        "    m = min(p, key=lambda v: abs(v.x - 125.4))\n"
        "    print('P %d %.6f %.6f %.6f %.6f %.6f' % (len(p), p[0].x, p[0].y, p[-1].x, p[-1].y, max(v.y for v in p)))\n"
        "print('L', q.query('LINE').first.dxf.linetype if len(q.query('LINE')) else '')\n";
    const std::string sp = dv2test::outPath("underlay_ezdxf.py");
    {
        std::ofstream f(sp);
        f << script;
    }
    int code = 0;
    const std::string out = dv2test::runCommand(std::string(py) + " " + sp + " '" + dxf + "'", &code);
    ASSERT_EQ(code, 0) << out;
    // Окружность (2, 1) in R 0,5 in → центр (125,4, 72,7), R 6,35.
    EXPECT_NE(out.find("C 125.400000 72.700000 6.350000"), std::string::npos) << out;
    // Дуга (0, 1) R 1 in 90…270° → центр (100, 72,7), R 12,7.
    EXPECT_NE(out.find("A 100.000000 72.700000 12.700000 90.000000 270.000000"), std::string::npos) << out;
    // Полуокружность полилинии: центр (4, 1) in → (150,8, 72,7), R 12,7, от −90° до 90°.
    EXPECT_NE(out.find("A 150.800000 72.700000 12.700000 270.000000 90.000000"), std::string::npos) << out;
    // Кривая Безье: от (0, 2) in → (100, 85,4) до (4, 2) in → (150,8, 85,4), вершина y = 60 + 2,75·12,7.
    std::istringstream is(out);
    std::string line;
    bool spline = false;
    while (std::getline(is, line)) {
        if (line.rfind("P ", 0) != 0) continue;
        int n = 0;
        double x0, y0, x1, y1, ymax;
        std::istringstream ls(line.substr(2));
        ls >> n >> x0 >> y0 >> x1 >> y1 >> ymax;
        if (std::fabs(x0 - 100) < 1e-6 && std::fabs(y0 - 85.4) < 1e-6 && std::fabs(x1 - 150.8) < 1e-6) {
            spline = true;
            EXPECT_GT(n, 8);
            EXPECT_NEAR(ymax, 60 + 2.75 * 12.7, 0.01);
        }
    }
    EXPECT_TRUE(spline) << out;
}
