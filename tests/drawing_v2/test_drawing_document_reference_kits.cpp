// Комплекты чертежей эталонных деталей №4–13 (docs/modeling/REFERENCE_PARTS.md) — продолжение
// test_drawing_document_parts.cpp (№1–3). Каждая деталь строится через документ детали теми же
// операциями, что и в tests/modeling/test_modeling_document_reference_parts.cpp (построители
// перенесены ниже без изменений), объём сверяется с аналитической формулой. Чертёж: главный
// вид, вид сверху, вид слева (ГОСТ 2.305, п. 5.1), изометрия (ГОСТ 2.317), у деталей с
// внутренними полостями — разрез (ГОСТ 2.305, разд. 6); размеры (ГОСТ 2.307), основная надпись
// (ГОСТ 2.104, форма 1), технические требования (ГОСТ 2.316).
// Проверки комплекта:
//   * каждый вид не пуст, габарит главного вида, вида сверху и вида слева (мм модели) равен
//     габариту детали по соответствующим осям;
//   * значение и текст каждого размера равны параметру модели (или выражению из параметров),
//     размерная линия линейного размера в DXF = значение · масштаб листа;
//   * основная надпись — обозначение, наименование, материал, масштаб, масса = объём · плотность;
//   * экспорт (PDF, DXF, SVG): ezdxf — AC1015, audit без ошибок, $INSUNITS = 4, все тексты
//     размеров и обозначение, отрезки слоя VISIBLE в габарите каждого вида; pdfinfo — 1 страница
//     А3; pdftotext — обозначение и наименование;
//   * изменение параметра модели → новое значение размера и отчёт об устаревших размерах.

#include "test_drawing_document_support.hpp"

#include "../modeling/reference_parts.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <sstream>

// ------------------------------------------------------------------ построители деталей
// Копия построителей №4–13 из tests/modeling/test_modeling_document_reference_parts.cpp (там
// они во внутреннем пространстве имён файла теста модели).
namespace kitparts {

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using namespace bendcore::modeling::refparts;

ReferencePart cover() {
    ReferencePart p;
    p.name = "cover with rounded corners";
    p.base = {{"L", 100}, {"W", 60}, {"H", 12}, {"r", 8}, {"e", 10}, {"dh", 6}};
    p.volume = [](const Values& v) {
        const double H = v.at("H"), r = v.at("r"), dh = v.at("dh");
        return v.at("L") * v.at("W") * H - 4 * filletLoss(r, H) - 4 * kPi * dh * dh / 4 * H;
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Body", "Outline", {}, {{"distance", "H"}}));
        NamedShape s = built(doc);
        std::vector<TopoReference> corners;
        for (auto [x, y] : {std::pair{0.0, 0.0}, {100.0, 0.0}, {100.0, 60.0}, {0.0, 60.0}}) {
            corners.push_back(refTo(s, singleLine(s.shape(), 2, x, y)));
        }
        add(doc, {"Fillet", "Corners", "", {{"radius", "r"}}, {{"edges", corners}}, {}, false});
        s = built(doc);
        const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 12));
        SketchBuilder hb;
        hb.point("e", "e", true);
        add(doc, faceSketch("HoleSketch", top, "0", "0", "H", hb.build()));
        FeatureSpec hole{"Hole", "Screw", "", {{"diameter", "dh"}}, {{"face", {top}}}, {{"end", "through"}}, false};
        hole.links = {{"sketch", "HoleSketch"}};
        add(doc, hole);
        add(doc, {"LinearPattern", "ScrewGrid", "",
                  {{"count1", "2"}, {"spacing1", "L - 2*e"}, {"count2", "2"}, {"spacing2", "W - 2*e"}}, {},
                  {{"direction1", "X"}, {"direction2", "Y"}}, false, {{"feature", "Screw"}}});
    };
    return p;
}

ReferencePart housing() {
    ReferencePart p;
    p.name = "housing with shell";
    p.base = {{"L", 80}, {"W", 50}, {"H", 40}, {"t", 3}, {"d", 10}};
    p.volume = [](const Values& v) {
        const double L = v.at("L"), W = v.at("W"), H = v.at("H"), t = v.at("t"), d = v.at("d");
        return L * W * H - (L - 2 * t) * (W - 2 * t) * (H - t) - kPi * d * d / 4 * t;
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Block", "Outline", {}, {{"distance", "H"}}));
        NamedShape s = built(doc);
        add(doc, {"Shell", "Hollow", "", {{"thickness", "t"}}, {{"faces", {refTo(s, planarFace(s.shape(), gp::DZ(), 40))}}}, {}, false});
        s = built(doc);
        const TopoReference front = refTo(s, planarFace(s.shape(), gp::DY().Reversed(), 0));
        SketchBuilder hb;
        hb.point("0", "0", true);
        add(doc, faceSketch("PortSketch", front, "L/2", "0", "H/2", hb.build()));
        FeatureSpec hole{"Hole", "Port", "", {{"diameter", "d"}, {"depth", "t + 2"}}, {{"face", {front}}},
                         {{"drillPoint", "false"}}, false};
        hole.links = {{"sketch", "PortSketch"}};
        add(doc, hole);
    };
    return p;
}

ReferencePart counterboredPlate() {
    ReferencePart p;
    p.name = "plate with counterbores";
    p.base = {{"L", 120}, {"W", 80}, {"T", 20}, {"d", 9}, {"D", 15}, {"k", 9}, {"p1", 30}, {"p2", 90}, {"c", 2}};
    p.volume = [](const Values& v) {
        const double T = v.at("T"), d = v.at("d"), D = v.at("D"), k = v.at("k");
        return v.at("L") * v.at("W") * T - 2 * (kPi * D * D / 4 * k + kPi * d * d / 4 * (T - k)) -
               chamferLoss(v.at("c"), v.at("L"));
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Plate", "Outline", {}, {{"distance", "T"}}));
        NamedShape s = built(doc);
        const TopoReference top = refTo(s, planarFace(s.shape(), gp::DZ(), 20));
        SketchBuilder hb;
        hb.point("p1", "W/2", true);
        hb.point("p2", "W/2", true);
        add(doc, faceSketch("HoleSketch", top, "0", "0", "T", hb.build()));
        FeatureSpec hole{"Hole", "Counterbores", "", {{"diameter", "d"}, {"cbDiameter", "D"}, {"cbDepth", "k"}},
                         {{"face", {top}}}, {{"type", "counterbore"}, {"end", "through"}}, false};
        hole.links = {{"sketch", "HoleSketch"}};
        add(doc, hole);
        s = built(doc);
        add(doc, {"Chamfer", "EdgeBreak", "", {{"distance", "c"}}, {{"edges", {refTo(s, singleLine(s.shape(), 0, 0, 20))}}}, {}, false});
    };
    return p;
}

ReferencePart pulley() {
    ReferencePart p;
    p.name = "pulley with groove";
    p.base = {{"R", 50}, {"ri", 15}, {"w", 30}, {"g", 8}, {"gw", 10}, {"rf", 1.5}};
    p.volume = [](const Values& v) {
        const double R = v.at("R"), g = v.at("g");
        return kPi * (R * R - v.at("ri") * v.at("ri")) * v.at("w") - kPi * (R * R - (R - g) * (R - g)) * v.at("gw") +
               2 * ringFillet(v.at("rf"), R - g);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedPolygon({{"ri", "0"}, {"R", "0"}, {"R", "w"}, {"ri", "w"}});
        add(doc, sketchSpec("Section", "XZ", b.build()));
        add(doc, {"Revolve", "Wheel", "", {}, {}, {{"axis", "Z"}}, false, {{"sketch", "Section"}}});
        SketchBuilder g;
        g.fixedPolygon({{"R - g", "w/2 - gw/2"}, {"R + 2", "w/2 - gw/2"}, {"R + 2", "w/2 + gw/2"}, {"R - g", "w/2 + gw/2"}});
        add(doc, sketchSpec("GrooveSection", "XZ", g.build()));
        add(doc, {"Revolve", "Groove", "", {}, {}, {{"axis", "Z"}, {"mode", "cut"}}, false, {{"sketch", "GrooveSection"}}});
        NamedShape s = built(doc);
        add(doc, {"Fillet", "GrooveRounds", "", {{"radius", "rf"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 10), 42, 2)),
                              refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 20), 42, 2))}}},
                  {}, false});
    };
    return p;
}

ReferencePart bushing() {
    ReferencePart p;
    p.name = "bushing with chamfers";
    p.base = {{"R", 25}, {"r", 15}, {"h", 40}, {"c1", 2}, {"c2", 1.5}};
    p.volume = [](const Values& v) {
        const double R = v.at("R"), r = v.at("r");
        return kPi * (R * R - r * r) * v.at("h") - ringChamfer(v.at("c1"), R, 1) - ringChamfer(v.at("c2"), r, -1);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedCircle("0", "0", "R");
        b.fixedCircle("0", "0", "r");
        add(doc, sketchSpec("Rings", "XY", b.build()));
        add(doc, extrudeSpec("Tube", "Rings", {}, {{"distance", "h"}}));
        NamedShape s = built(doc);
        add(doc, {"Chamfer", "OuterChamfer", "", {{"distance", "c1"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 40), 25, 2))}}}, {}, false});
        add(doc, {"Chamfer", "InnerChamfer", "", {{"distance", "c2"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(0, 0, 40), 15, 2))}}}, {}, false});
    };
    return p;
}

ReferencePart support() {
    ReferencePart p;
    p.name = "support with mirrored boss";
    p.base = {{"L", 120}, {"W", 40}, {"T", 10}, {"bx", 35}, {"rb", 8}, {"hb", 25}, {"rf", 2}};
    p.volume = [](const Values& v) {
        const double rb = v.at("rb");
        return v.at("L") * v.at("W") * v.at("T") + 2 * kPi * rb * rb * v.at("hb") + ringFillet(v.at("rf"), rb);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.fixedPolygon({{"-L/2", "0"}, {"L/2", "0"}, {"L/2", "W"}, {"-L/2", "W"}});
        add(doc, sketchSpec("Base", "XY", b.build()));
        add(doc, extrudeSpec("Plate", "Base", {}, {{"distance", "T"}}));
        NamedShape s = built(doc);
        SketchBuilder c;
        c.fixedCircle("bx", "W/2", "rb");
        add(doc, faceSketch("BossSketch", refTo(s, planarFace(s.shape(), gp::DZ(), 10)), "0", "0", "T", c.build()));
        add(doc, extrudeSpec("Boss", "BossSketch", {}, {{"distance", "hb"}}));
        add(doc, {"Mirror", "BossMirror", "", {}, {}, {{"what", "feature"}, {"plane", "YZ"}}, false, {{"feature", "Boss"}}});
        s = built(doc);
        add(doc, {"Fillet", "MirroredRoot", "", {{"radius", "rf"}},
                  {{"edges", {refTo(s, circleEdge(s.shape(), gp_Pnt(-35, 20, 10), 8, 2))}}}, {}, false});
    };
    return p;
}

ReferencePart gridPlate() {
    ReferencePart p;
    p.name = "grid plate with slot pattern";
    p.base = {{"L", 150}, {"W", 100}, {"T", 8}, {"a", 20}, {"b", 10}, {"x0", 20}, {"y0", 20},
              {"s1", 30}, {"s2", 25}, {"n1", 4}, {"n2", 3}, {"c", 1}};
    p.volume = [](const Values& v) {
        const double T = v.at("T");
        return v.at("L") * v.at("W") * T - v.at("n1") * v.at("n2") * v.at("a") * v.at("b") * T - chamferLoss(v.at("c"), v.at("L"));
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "L", "W");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Plate", "Outline", {}, {{"distance", "T"}}));
        NamedShape s = built(doc);
        SketchBuilder sl;
        sl.fixedPolygon({{"x0", "y0"}, {"x0 + a", "y0"}, {"x0 + a", "y0 + b"}, {"x0", "y0 + b"}});
        add(doc, faceSketch("SlotSketch", refTo(s, planarFace(s.shape(), gp::DZ(), 8)), "0", "0", "T", sl.build()));
        add(doc, extrudeSpec("Slot", "SlotSketch", {{"mode", "cut"}, {"reversed", "true"}, {"extent", "throughAll"}}, {}));
        add(doc, {"LinearPattern", "Slots", "", {{"count1", "n1"}, {"spacing1", "s1"}, {"count2", "n2"}, {"spacing2", "s2"}},
                  {}, {{"direction1", "X"}, {"direction2", "Y"}}, false, {{"feature", "Slot"}}});
        s = built(doc);
        add(doc, {"Chamfer", "EdgeBreak", "", {{"distance", "c"}}, {{"edges", {refTo(s, singleLine(s.shape(), 0, 0, 0))}}}, {}, false});
    };
    return p;
}

ReferencePart draftedBoss() {
    ReferencePart p;
    p.name = "cast boss with draft";
    p.base = {{"a", 40}, {"h", 20}, {"al", 5}};
    p.volume = [](const Values& v) {
        const double a = v.at("a"), h = v.at("h"), a2 = a - 2 * h * std::tan(v.at("al") * kPi / 180);
        return h / 3 * (a * a + a2 * a2 + a * a2);
    };
    p.build = [](PartDocument& doc) {
        SketchBuilder b;
        b.rectangle("0", "0", "a", "a");
        add(doc, sketchSpec("Outline", "XY", b.build()));
        add(doc, extrudeSpec("Block", "Outline", {}, {{"distance", "h"}}));
        NamedShape s = built(doc);
        std::vector<TopoReference> sides{refTo(s, planarFace(s.shape(), gp::DX().Reversed(), 0)),
                                         refTo(s, planarFace(s.shape(), gp::DX(), 40)),
                                         refTo(s, planarFace(s.shape(), gp::DY().Reversed(), 0)),
                                         refTo(s, planarFace(s.shape(), gp::DY(), 40))};
        add(doc, {"Draft", "Taper", "", {{"angle", "al"}},
                  {{"faces", sides}, {"neutralFace", {refTo(s, planarFace(s.shape(), gp::DZ().Reversed(), 0))}}},
                  {{"neutral", "face"}}, false});
    };
    return p;
}

ReferencePart sweptGrip() {
    ReferencePart p;
    p.name = "plate with swept grip";
    p.base = {{"L", 80}, {"W", 40}, {"T", 10}, {"r", 4}, {"gx", 20}, {"Hg", 25}, {"Rb", 20}, {"hx", 60}};
    p.volume = [](const Values& v) {
        const double drill = 6.75;  // M8: D − P
        return v.at("L") * v.at("W") * v.at("T") + kPi * v.at("r") * v.at("r") * (v.at("Hg") + kPi / 2 * v.at("Rb")) -
               kPi * drill * drill / 4 * v.at("T");
    };
    p.build = [](PartDocument& doc) {
        add(doc, {"Box", "Plate", "", {{"length", "L"}, {"width", "W"}, {"height", "T"}}, {}, {}, false});
        SketchBuilder c;
        c.fixedCircle("gx", "W/2", "r");
        FeatureSpec prof = sketchSpec("GripProfile", "XY", c.build());
        prof.parameters = {{"offset", "T"}};
        add(doc, prof);
        SketchBuilder path;  // XZ: (u, v) -> (u, -offset, v); offset -W/2 puts it at y = W/2
        const int a = path.point("gx", "T", true), b = path.point("gx", "T + Hg", true),
                  c0 = path.point("gx + Rb", "T + Hg", true), e = path.point("gx + Rb", "T + Hg + Rb", true);
        path.line(a, b);
        path.arc(c0, b, e, false);
        FeatureSpec ps = sketchSpec("GripPath", "XZ", path.build());
        ps.options["contour"] = "open";
        ps.parameters = {{"offset", "-W/2"}};
        add(doc, ps);
        add(doc, {"Sweep", "Grip", "", {}, {}, {}, false, {{"sketch", "GripProfile"}, {"pathSketch", "GripPath"}}});
        NamedShape s = built(doc);
        add(doc, {"ThreadedHole", "Tap", "", {{"nominal", "8"}, {"x", "hx"}, {"y", "W/2"}, {"z", "T"}},
                  {{"face", {refTo(s, planarFace(s.shape(), gp::DZ(), 10))}}}, {{"end", "through"}}, false});
    };
    return p;
}

ReferencePart ribbedBracket() {
    ReferencePart p;
    p.name = "ribbed bracket with lofted boss";
    p.base = {{"T", 5}, {"Lr", 22}, {"Hr", 25}, {"t", 2}, {"a", 10}, {"b", 7}, {"hb", 8}, {"bx", 32}};
    p.volume = [](const Values& v) {
        const double T = v.at("T"), a = v.at("a"), b = v.at("b"), hb = v.at("hb");
        return 40 * 20 * T + T * 20 * (40 - T) + (v.at("Lr") - T) * (v.at("Hr") - T) / 2 * v.at("t") +
               hb / 3 * (a * a + b * b + a * b) - kPi * 2.5 * 2.5 * 10;
    };
    p.build = [](PartDocument& doc) {
        add(doc, {"Box", "Base", "", {{"length", "40"}, {"width", "20"}, {"height", "T"}}, {}, {}, false});
        add(doc, {"Box", "Wall", "", {{"length", "T"}, {"width", "20"}, {"height", "40"}}, {}, {}, false});
        SketchBuilder line;
        line.line(line.point("T", "Hr", true), line.point("Lr", "T", true));
        FeatureSpec rs = sketchSpec("RibLine", "XZ", line.build());
        rs.options["contour"] = "open";
        rs.parameters = {{"offset", "-10"}};
        add(doc, rs);
        add(doc, {"Rib", "Rib", "", {{"thickness", "t"}}, {}, {}, false, {{"sketch", "RibLine"}}});
        SketchBuilder s1, s2;
        s1.fixedPolygon({{"bx - a/2", "10 - a/2"}, {"bx + a/2", "10 - a/2"}, {"bx + a/2", "10 + a/2"}, {"bx - a/2", "10 + a/2"}});
        s2.fixedPolygon({{"bx - b/2", "10 - b/2"}, {"bx + b/2", "10 - b/2"}, {"bx + b/2", "10 + b/2"}, {"bx - b/2", "10 + b/2"}});
        FeatureSpec f1 = sketchSpec("FootBottom", "XY", s1.build());
        f1.parameters = {{"offset", "T"}};
        FeatureSpec f2 = sketchSpec("FootTop", "XY", s2.build());
        f2.parameters = {{"offset", "T + hb"}};
        add(doc, f1);
        add(doc, f2);
        add(doc, {"Loft", "Boss", "", {}, {}, {{"surface", "ruled"}}, false, {{"section1", "FootBottom"}, {"section2", "FootTop"}}});
        NamedShape s = built(doc);
        add(doc, {"ThreadedHole", "Tap", "", {{"nominal", "6"}, {"threadLength", "8"}, {"drillDepth", "10"},
                                              {"x", "bx"}, {"y", "10"}, {"z", "T + hb"}},
                  {{"face", {refTo(s, planarFace(s.shape(), gp::DZ(), 13))}}}, {{"drillPoint", "false"}}, false});
    };
    return p;
}

// Документ детали с базовыми значениями параметров.
std::unique_ptr<PartDocument> instantiate(const ReferencePart& part) {
    auto doc = std::make_unique<PartDocument>(partRegistry());
    for (const auto& [k, x] : part.base) setVar(*doc, k, x);
    part.build(*doc);
    built(*doc);
    return doc;
}

}  // namespace kitparts

// ------------------------------------------------------------------ комплекты чертежей

using namespace ddtest;
using bendcore::modeling::ElementKind;
using bendcore::modeling::PartDocument;
using annotations::AnchorKind;
using annotations::DimensionType;
using kitparts::ReferencePart;
using kitparts::Values;

namespace {

constexpr double kPiKit = 3.14159265358979323846;

struct Expected {
    std::string id;
    std::function<double(const Values&)> value;  // параметр модели или выражение из параметров
    bool linear = false;                         // проверять длину размерной линии
    bool horizontal = false;
};

Expected param(const std::string& id, const std::string& name, bool linear = false, bool horizontal = false) {
    return {id, [name](const Values& v) { return v.at(name); }, linear, horizontal};
}

struct KitCase {
    std::string base;  // имя файлов комплекта
    ReferencePart part;
    ModelProperties props;
    Vec3 size;  // габарит детали по X, Y, Z (мм) при базовых параметрах
    std::function<Vec3(const Values&)> sizeOf;  // габарит при изменённых параметрах (необязательно)
    // Разрез: направление к наблюдателю, «вправо», точка плоскости, вид с обозначением.
    struct Section {
        Vec3 toward, right, point;
        std::string markView;
    };
    std::optional<Section> section;
    std::function<void(SheetDef&, const ModelSnapshot&)> annotate;
    std::vector<Expected> expected;
    std::map<std::string, double> change;  // изменение параметров модели
    std::vector<std::string> changedIds;   // размеры, значения которых меняются
};

void kitViews(SheetDef& s, const std::optional<KitCase::Section>& sec) {
    ViewDef f;
    f.id = "F";
    s.views.push_back(f);
    ViewDef t;
    t.id = "T";
    t.kind = ViewKind::Projected;
    t.parent = "F";
    t.side = views::SheetSide::Below;
    s.views.push_back(t);
    ViewDef l;
    l.id = "L";
    l.kind = ViewKind::Projected;
    l.parent = "F";
    l.side = views::SheetSide::RightOf;
    s.views.push_back(l);
    ViewDef iso;
    iso.id = "I";
    iso.kind = ViewKind::Axonometric;
    iso.parent = "F";
    iso.hidden = false;
    s.views.push_back(iso);
    if (sec) {
        ViewDef v;
        v.id = "S";
        v.kind = ViewKind::Section;
        v.toward = sec->toward;
        v.right = sec->right;
        v.planePoint = sec->point;
        v.markView = sec->markView;
        v.sectionKind = views::SectionKind::Cut;
        v.hidden = false;
        s.views.push_back(v);
    }
}

Values valuesOf(const PartDocument& d, const Values& base) {
    Values v;
    for (const auto& [k, x] : base) {
        (void)x;
        v[k] = d.variableValue(k).value();
    }
    return v;
}

annotations::Anchor vtx(const ModelSnapshot& m, Vec3 p, double tol = 1e-6) {
    return anchorOn(m, ElementKind::Vertex, vertexAt(m, p, tol), AnchorKind::Point);
}
annotations::Anchor circ(const ModelSnapshot& m, Vec3 c, double r, AnchorKind k = AnchorKind::Center) {
    return anchorOn(m, ElementKind::Edge, circleEdge(m, c, r), k);
}
annotations::Anchor onSection(const ModelSnapshot& m, ElementKind kind, std::optional<std::uint32_t> face, Point2 at) {
    annotations::Anchor a = anchorOn(m, kind, face, AnchorKind::Section);
    a.at = at;
    return a;
}

// Плоская грань с нормалью ±n, содержащая точку p (единственная).
std::optional<std::uint32_t> planeFace(const ModelSnapshot& m, Vec3 p, Vec3 n, double tol = 1e-6) {
    std::optional<std::uint32_t> out;
    const std::size_t count = m.named->count(ElementKind::Face);
    for (std::size_t i = 0; i < count; ++i) {
        BRepAdaptor_Surface s(TopoDS::Face(m.named->element(ElementKind::Face, i)));
        if (s.GetType() != GeomAbs_Plane) continue;
        const gp_Pln pl = s.Plane();
        if (!pl.Axis().Direction().IsParallel(gp_Dir(n.x, n.y, n.z), 1e-9)) continue;
        if (pl.Distance(gp_Pnt(p.x, p.y, p.z)) > tol) continue;
        BRepClass_FaceClassifier cls(TopoDS::Face(m.named->element(ElementKind::Face, i)), gp_Pnt(p.x, p.y, p.z), 1e-6);
        if (cls.State() != TopAbs_IN && cls.State() != TopAbs_ON) continue;
        if (out) return std::nullopt;
        out = std::uint32_t(i);
    }
    return out;
}

// Цилиндрическая грань радиуса r, содержащая точку p (цилиндр, разделённый канавкой, — две грани).
std::optional<std::uint32_t> cylinderFaceAt(const ModelSnapshot& m, double r, Vec3 p, double tol = 1e-6) {
    std::optional<std::uint32_t> out;
    const std::size_t count = m.named->count(ElementKind::Face);
    for (std::size_t i = 0; i < count; ++i) {
        const TopoDS_Face f = TopoDS::Face(m.named->element(ElementKind::Face, i));
        BRepAdaptor_Surface s(f);
        if (s.GetType() != GeomAbs_Cylinder || std::abs(s.Cylinder().Radius() - r) > tol) continue;
        BRepClass_FaceClassifier cls(f, gp_Pnt(p.x, p.y, p.z), 1e-6);
        if (cls.State() != TopAbs_IN && cls.State() != TopAbs_ON) continue;
        if (out) return std::nullopt;
        out = std::uint32_t(i);
    }
    return out;
}

void diameter(SheetDef& s, const std::string& id, const std::string& view, annotations::Anchor a, double angle) {
    DimensionItem d = dimension(id, view, DimensionType::Diameter, {std::move(a)});
    d.def.leaderAngleDeg = angle;
    s.dimensions.push_back(d);
}

// ---- №4 крышка: L × W × H, скругления r вертикальных рёбер, 4 отверстия dh с отступом e.
KitCase coverKit() {
    KitCase c;
    c.base = "cover";
    c.part = kitparts::cover();
    c.props = {"РД.10.004", "Крышка", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {100, 60, 12};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("H")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        // Вершины плоских боковых граней между скруглениями: (0, r, z), (L, r, z), (r, 0, z), (r, W, z).
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 8, 0}), vtx(m, {100, 8, 0})}, -12));
        s.dimensions.push_back(dimension("H", "F", DimensionType::Vertical, {vtx(m, {0, 8, 0}), vtx(m, {0, 8, 12})}, 10));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {8, 0, 12}), vtx(m, {8, 60, 12})}, 14));
        s.dimensions.push_back(dimension("e", "T", DimensionType::Horizontal, {vtx(m, {0, 8, 12}), circ(m, {10, 10, 12}, 3)}, -14));
        diameter(s, "dh", "T", circ(m, {90, 50, 12}, 3), 45);
        DimensionItem r = dimension("r", "T", DimensionType::Radius, {circ(m, {92, 8, 12}, 8)});
        r.def.leaderAngleDeg = -45;
        s.dimensions.push_back(r);
    };
    c.expected = {param("L", "L", true, true), param("H", "H", true, false), param("W", "W", true, false),
                  param("e", "e", true, true), {"dh", [](const Values& v) { return v.at("dh"); }}, param("r", "r")};
    c.change = {{"L", 120}};
    c.changedIds = {"L"};
    return c;
}

// ---- №5 корпус: L × W × H, оболочка t без верхней грани, отверстие d в передней стенке.
KitCase housingKit() {
    KitCase c;
    c.base = "housing";
    c.part = kitparts::housing();
    c.props = {"РД.10.005", "Корпус", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {80, 50, 40};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("H")}; };
    // Разрез А–А плоскостью x = L/2 через отверстие (обозначение на главном виде).
    c.section = KitCase::Section{{-1, 0, 0}, {0, -1, 0}, {40, 0, 0}, "F"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 0, 0})}, -12));
        s.dimensions.push_back(dimension("H", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {0, 0, 40})}, 12));
        diameter(s, "d", "F", circ(m, {40, 0, 20}, 5), 45);
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {80, 0, 40}), vtx(m, {80, 50, 40})}, -12));
        s.dimensions.push_back(dimension("t", "T", DimensionType::Horizontal, {vtx(m, {0, 50, 40}), vtx(m, {3, 47, 40})}, 12));
        // Толщина дна на разрезе: внутренняя грань дна z = t и наружная z = 0 (вид разреза: x = −y, y = z).
        const auto floorIn = planeFace(m, {40, 25, 3}, {0, 0, 1});
        const auto floorOut = planeFace(m, {40, 25, 0}, {0, 0, 1});
        s.dimensions.push_back(dimension("tb", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, floorIn, {-25, 3}),
                                          onSection(m, ElementKind::Face, floorOut, {-25, 0})},
                                         -10));
    };
    c.expected = {param("L", "L", true, true), param("H", "H", true, false), {"d", [](const Values& v) { return v.at("d"); }},
                  param("W", "W", true, false), param("t", "t", true, true), param("tb", "t", true, false)};
    c.change = {{"H", 50}};
    c.changedIds = {"H"};
    return c;
}

// ---- №6 плита с цековками: L × W × T, два отверстия d с цековкой D глубиной k, фаска c.
KitCase counterboredPlateKit() {
    KitCase c;
    c.base = "counterbored_plate";
    c.part = kitparts::counterboredPlate();
    c.props = {"РД.10.006", "Плита", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {120, 80, 20};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T")}; };
    // Разрез А–А плоскостью y = W/2 через оси отверстий (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 40, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {120, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "L", DimensionType::Vertical, {vtx(m, {0, 80, 0}), vtx(m, {0, 80, 20})}, 12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {120, 0, 0}), vtx(m, {120, 80, 0})}, -12));
        s.dimensions.push_back(dimension("p1", "T", DimensionType::Horizontal, {vtx(m, {0, 80, 20}), circ(m, {30, 40, 20}, 7.5)}, 12));
        diameter(s, "D", "T", circ(m, {90, 40, 20}, 7.5), 45);
        diameter(s, "d", "T", circ(m, {30, 40, 11}, 4.5), 135);
        // Глубина цековки на разрезе (x вида = x, y вида = z): верхняя грань и дно цековки.
        const auto top = planeFace(m, {60, 40, 20}, {0, 0, 1});
        const auto floor = planeFace(m, {36.5, 40, 11}, {0, 0, 1});
        s.dimensions.push_back(dimension("k", "S", DimensionType::Vertical,
                                         {onSection(m, ElementKind::Face, top, {50, 20}),
                                          onSection(m, ElementKind::Face, floor, {36.5, 11})},
                                         -40));
    };
    c.expected = {param("L", "L", true, true),  param("T", "T", true, false), param("W", "W", true, false),
                  param("p1", "p1", true, true), {"D", [](const Values& v) { return v.at("D"); }},
                  {"d", [](const Values& v) { return v.at("d"); }}, param("k", "k", true, false)};
    c.change = {{"L", 140}};
    c.changedIds = {"L"};
    return c;
}

// ---- №7 шкив: тело вращения вокруг Z (R, ri, w), канавка глубиной g шириной gw, скругления rf.
KitCase pulleyKit() {
    KitCase c;
    c.base = "pulley";
    c.part = kitparts::pulley();
    c.props = {"РД.10.007", "Шкив", "Сталь 45 ГОСТ 1050-2013", 7850.0};
    c.size = {100, 100, 30};
    c.sizeOf = [](const Values& v) { return Vec3{2 * v.at("R"), 2 * v.at("R"), v.at("w")}; };
    // Разрез А–А плоскостью y = 0 через ось (обозначение на виде сверху).
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "D", "T", circ(m, {0, 0, 30}, 50), 45);
        diameter(s, "di", "T", circ(m, {0, 0, 30}, 15), 135);
        // Ширина обода и канавки на главном виде (y вида = z): окружности рёбер, точка начала.
        s.dimensions.push_back(dimension("w", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 0}, 50, AnchorKind::Start), circ(m, {0, 0, 30}, 50, AnchorKind::Start)}, 14));
        s.dimensions.push_back(dimension("gw", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 10}, 50, AnchorKind::Start), circ(m, {0, 0, 20}, 50, AnchorKind::Start)}, 24));
        // Глубина канавки на разрезе: наружный цилиндр R и дно канавки R − g.
        const auto outer = cylinderFaceAt(m, 50, {50, 0, 5});
        const auto bottom = cylinderFaceAt(m, 42, {42, 0, 15});
        s.dimensions.push_back(dimension("g", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, bottom, {42, 15}),
                                          onSection(m, ElementKind::Face, outer, {50, 5})},
                                         -40));
    };
    c.expected = {{"D", [](const Values& v) { return 2 * v.at("R"); }}, {"di", [](const Values& v) { return 2 * v.at("ri"); }},
                  param("w", "w", true, false), param("gw", "gw", true, false), param("g", "g", true, true)};
    c.change = {{"R", 60}};
    c.changedIds = {"D"};
    return c;
}

// ---- №8 втулка: R, r, h, фаски c1 (наружная) и c2 (внутренняя) верхнего торца.
KitCase bushingKit() {
    KitCase c;
    c.base = "bushing";
    c.part = kitparts::bushing();
    c.props = {"РД.10.008", "Втулка", "БрО5Ц5С5 ГОСТ 613-79", 8800.0};
    c.size = {50, 50, 40};
    c.sizeOf = [](const Values& v) { return Vec3{2 * v.at("R"), 2 * v.at("R"), v.at("h")}; };
    c.section = KitCase::Section{{0, -1, 0}, {1, 0, 0}, {0, 0, 0}, "T"};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        diameter(s, "D", "T", circ(m, {0, 0, 38}, 25), 45);  // кромка фаски — видимый очерк
        diameter(s, "d", "T", circ(m, {0, 0, 38.5}, 15), 135);
        s.dimensions.push_back(dimension("h", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 0}, 25, AnchorKind::Start), circ(m, {0, 0, 40}, 23, AnchorKind::Start)}, 14));
        s.dimensions.push_back(dimension("c1", "F", DimensionType::Vertical,
                                         {circ(m, {0, 0, 38}, 25, AnchorKind::Start), circ(m, {0, 0, 40}, 23, AnchorKind::Start)}, -10));
        // Фаска отверстия на разрезе: ширина по радиусу между цилиндром r и кромкой r + c2 на торце.
        const auto bore = cylinderFace(m, 15, {0, 0, 0}, {0, 0, 1});
        const auto top = planeFace(m, {20, 0, 40}, {0, 0, 1});
        s.dimensions.push_back(dimension("c2", "S", DimensionType::Horizontal,
                                         {onSection(m, ElementKind::Face, bore, {15, 20}),
                                          onSection(m, ElementKind::Face, top, {16.5, 40})},
                                         12));
    };
    c.expected = {{"D", [](const Values& v) { return 2 * v.at("R"); }}, {"d", [](const Values& v) { return 2 * v.at("r"); }},
                  param("h", "h", true, false), param("c1", "c1", true, false), param("c2", "c2", true, true)};
    c.change = {{"h", 50}};
    c.changedIds = {"h"};
    return c;
}

// ---- №9 опора: плита L × W × T (x от −L/2), бобышки rb высотой hb на x = ±bx.
KitCase supportKit() {
    KitCase c;
    c.base = "support";
    c.part = kitparts::support();
    c.props = {"РД.10.009", "Опора", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {120, 40, 35};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T") + v.at("hb")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {-60, 0, 0}), vtx(m, {60, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {-60, 0, 0}), vtx(m, {-60, 0, 10})}, 10));
        s.dimensions.push_back(dimension("hb", "F", DimensionType::Vertical,
                                         {vtx(m, {60, 0, 10}), circ(m, {35, 20, 35}, 8, AnchorKind::Start)}, -12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {60, 0, 10}), vtx(m, {60, 40, 10})}, -12));
        s.dimensions.push_back(dimension("B", "T", DimensionType::Horizontal,
                                         {circ(m, {-35, 20, 35}, 8), circ(m, {35, 20, 35}, 8)}, 22));
        diameter(s, "db", "T", circ(m, {35, 20, 35}, 8), 45);
    };
    c.expected = {param("L", "L", true, true), param("T", "T", true, false), param("hb", "hb", true, false),
                  param("W", "W", true, false), {"B", [](const Values& v) { return 2 * v.at("bx"); }, true, true},
                  {"db", [](const Values& v) { return 2 * v.at("rb"); }}};
    c.change = {{"hb", 30}};
    c.changedIds = {"hb"};
    return c;
}

// ---- №10 решётка: плита L × W × T, пазы a × b от (x0, y0), шаги s1, s2, фаска c.
KitCase gridPlateKit() {
    KitCase c;
    c.base = "grid_plate";
    c.part = kitparts::gridPlate();
    c.props = {"РД.10.010", "Решётка", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {150, 100, 8};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("L"), v.at("W"), v.at("T")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {0, 100, 0}), vtx(m, {0, 100, 8})}, 10));
        s.dimensions.push_back(dimension("L", "T", DimensionType::Horizontal, {vtx(m, {0, 100, 8}), vtx(m, {150, 100, 8})}, 12));
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {150, 0, 8}), vtx(m, {150, 100, 8})}, -12));
        s.dimensions.push_back(dimension("x0", "T", DimensionType::Horizontal, {vtx(m, {0, 0, 8}), vtx(m, {20, 20, 8})}, -10));
        s.dimensions.push_back(dimension("a", "T", DimensionType::Horizontal, {vtx(m, {20, 20, 8}), vtx(m, {40, 20, 8})}, -10));
        s.dimensions.push_back(dimension("s1", "T", DimensionType::Horizontal, {vtx(m, {20, 70, 8}), vtx(m, {50, 70, 8})}, 30));
        s.dimensions.push_back(dimension("y0", "T", DimensionType::Vertical, {vtx(m, {0, 0, 8}), vtx(m, {20, 20, 8})}, 10));
        s.dimensions.push_back(dimension("b", "T", DimensionType::Vertical, {vtx(m, {110, 20, 8}), vtx(m, {110, 30, 8})}, -20));
        s.dimensions.push_back(dimension("s2", "T", DimensionType::Vertical, {vtx(m, {110, 20, 8}), vtx(m, {110, 45, 8})}, -30));
    };
    c.expected = {param("T", "T", true, false),  param("L", "L", true, true),   param("W", "W", true, false),
                  param("x0", "x0", true, true), param("a", "a", true, true),   param("s1", "s1", true, true),
                  param("y0", "y0", true, false), param("b", "b", true, false), param("s2", "s2", true, false)};
    c.change = {{"L", 170}};
    c.changedIds = {"L"};
    return c;
}

// ---- №11 литая бобышка: квадрат a, высота h, уклон α боковых граней от нижней грани.
double draftTop(const Values& v) { return v.at("a") - 2 * v.at("h") * std::tan(v.at("al") * kPiKit / 180); }

KitCase draftedBossKit() {
    KitCase c;
    c.base = "drafted_boss";
    c.part = kitparts::draftedBoss();
    c.props = {"РД.10.011", "Бобышка", "СЧ 20 ГОСТ 1412-85", 7100.0};
    c.size = {40, 40, 20};
    c.sizeOf = [](const Values& v) { return Vec3{v.at("a"), v.at("a"), v.at("h")}; };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        const double k = 20 * std::tan(5 * kPiKit / 180);  // смещение верхних кромок
        s.dimensions.push_back(dimension("a", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {40, 0, 0})}, -12));
        s.dimensions.push_back(dimension("h", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {k, k, 20}, 1e-5)}, 12));
        // Размер верхней грани a' = a − 2h·tg α (ГОСТ 2.307, п. 2.18 — размер по уклону задан моделью).
        s.dimensions.push_back(dimension("a2", "T", DimensionType::Horizontal,
                                         {vtx(m, {k, 40 - k, 20}, 1e-5), vtx(m, {40 - k, 40 - k, 20}, 1e-5)}, 10));
        s.dimensions.push_back(dimension("b", "T", DimensionType::Vertical, {vtx(m, {40, 0, 0}), vtx(m, {40, 40, 0})}, -12));
    };
    c.expected = {param("a", "a", true, true), param("h", "h", true, false), {"a2", draftTop, true, true},
                  param("b", "a", true, false)};
    c.change = {{"al", 8}};
    c.changedIds = {"a2"};
    return c;
}

// ---- №12 плита с ручкой: плита L × W × T, ручка-труба r (вверх Hg, четверть дуги Rb), M8.
KitCase sweptGripKit() {
    KitCase c;
    c.base = "swept_grip";
    c.part = kitparts::sweptGrip();
    c.props = {"РД.10.012", "Плита с ручкой", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {80, 40, 59};
    c.sizeOf = [](const Values& v) {
        return Vec3{v.at("L"), v.at("W"), v.at("T") + v.at("Hg") + v.at("Rb") + v.at("r")};
    };
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("L", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {80, 0, 0})}, -12));
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {80, 0, 0}), vtx(m, {80, 0, 10})}, -10));
        // Ось прямого участка ручки — ось цилиндрической грани (ГОСТ 2.307, привязка к оси).
        const auto grip = anchorOn(m, ElementKind::Face, cylinderFace(m, 4, {20, 20, 0}, {0, 0, 1}), AnchorKind::Center);
        s.dimensions.push_back(dimension("gx", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 10}), grip}, 8));
        // Вынос Rb: от оси прямого участка до торца ручки (на главном виде торец — отрезок x = gx + Rb,
        // любая точка окружности торца). Высота оси торца T + Hg + Rb — на виде слева, где торец —
        // окружность в натуральную величину.
        s.dimensions.push_back(dimension("Rb", "F", DimensionType::Horizontal,
                                         {grip, circ(m, {40, 20, 55}, 4, AnchorKind::Start)}, 10));
        s.dimensions.push_back(dimension("Hz", "L", DimensionType::Vertical, {vtx(m, {80, 40, 0}), circ(m, {40, 20, 55}, 4)}, 14));
        diameter(s, "dr", "L", circ(m, {40, 20, 55}, 4), 45);
        s.dimensions.push_back(dimension("W", "T", DimensionType::Vertical, {vtx(m, {80, 0, 10}), vtx(m, {80, 40, 10})}, -12));
        s.dimensions.push_back(dimension("hx", "T", DimensionType::Horizontal, {vtx(m, {0, 0, 10}), circ(m, {60, 20, 10}, 3.375)}, -12));
    };
    c.expected = {param("L", "L", true, true),
                  param("T", "T", true, false),
                  param("gx", "gx", true, true),
                  {"Hz", [](const Values& v) { return v.at("T") + v.at("Hg") + v.at("Rb"); }, true, false},
                  param("Rb", "Rb", true, true),
                  {"dr", [](const Values& v) { return 2 * v.at("r"); }},
                  param("W", "W", true, false),
                  param("hx", "hx", true, true)};
    c.change = {{"Hg", 35}};
    c.changedIds = {"Hz"};
    return c;
}

// ---- №13 уголок: основание 40 × 20 × T, стенка T × 20 × 40, ребро t до (Lr, Hr), бобышка a → b
// высотой hb на x = bx, M6.
KitCase ribbedBracketKit() {
    KitCase c;
    c.base = "ribbed_bracket";
    c.part = kitparts::ribbedBracket();
    c.props = {"РД.10.013", "Уголок", "Сталь 20 ГОСТ 1050-2013", 7850.0};
    c.size = {40, 20, 40};
    c.annotate = [](SheetDef& s, const ModelSnapshot& m) {
        s.dimensions.push_back(dimension("T", "F", DimensionType::Vertical, {vtx(m, {40, 0, 0}), vtx(m, {40, 0, 5})}, -10));
        s.dimensions.push_back(dimension("hb", "F", DimensionType::Vertical, {vtx(m, {40, 0, 5}), vtx(m, {35.5, 6.5, 13})}, -20));
        s.dimensions.push_back(dimension("Lr", "F", DimensionType::Horizontal, {vtx(m, {0, 0, 0}), vtx(m, {22, 9, 5})}, -12));
        s.dimensions.push_back(dimension("Hr", "F", DimensionType::Vertical, {vtx(m, {0, 0, 0}), vtx(m, {5, 9, 25})}, 12));
        s.dimensions.push_back(dimension("a", "T", DimensionType::Horizontal, {vtx(m, {27, 5, 5}), vtx(m, {37, 5, 5})}, -10));
        s.dimensions.push_back(dimension("b", "T", DimensionType::Horizontal, {vtx(m, {28.5, 13.5, 13}), vtx(m, {35.5, 13.5, 13})}, 12));
        s.dimensions.push_back(dimension("bx", "T", DimensionType::Horizontal, {vtx(m, {0, 20, 40}), circ(m, {32, 10, 13}, 2.5)}, 22));
        s.dimensions.push_back(dimension("t", "T", DimensionType::Vertical, {vtx(m, {22, 9, 5}), vtx(m, {22, 11, 5})}, 14));
    };
    c.expected = {param("T", "T", true, false), param("hb", "hb", true, false), param("Lr", "Lr", true, true),
                  param("Hr", "Hr", true, false), param("a", "a", true, true),  param("b", "b", true, true),
                  param("bx", "bx", true, true), param("t", "t", true, false)};
    c.change = {{"Lr", 26}};
    c.changedIds = {"Lr"};
    return c;
}

// Размер на листе = значение · масштаб: размерная линия этой длины или, когда стрелки вынесены
// наружу (ГОСТ 2.307, п. 2.10 — мало места), две выносные линии на этом расстоянии.
bool dimLength(const DxfContent& d, double length, bool horizontal) {
    if (hasDimLine(d, length, horizontal, 1e-4)) return true;
    std::vector<double> ext;  // координаты выносных линий, перпендикулярных размерной
    for (const auto& l : d.lines) {
        if (l.layer != "DIM") continue;
        const double dx = std::abs(l.x1 - l.x0), dy = std::abs(l.y1 - l.y0);
        if (horizontal && dx < 1e-9 && dy > 0) ext.push_back(l.x0);
        if (!horizontal && dy < 1e-9 && dx > 0) ext.push_back(l.y0);
    }
    for (std::size_t i = 0; i < ext.size(); ++i)
        for (std::size_t j = i + 1; j < ext.size(); ++j)
            if (std::abs(std::abs(ext[i] - ext[j]) - length) <= 1e-4) return true;
    return false;
}

std::string fmt(double v) { return annotations::formatNumber(v, 2); }

std::string dimText(const annotations::DimensionResult& r, double value) {
    std::string prefix;
    if (r.text.rfind("⌀", 0) == 0) prefix = "⌀";
    else if (r.text.rfind("R", 0) == 0) prefix = "R";
    return prefix + fmt(value);
}

void checkDimensions(const DrawingDocument& doc, const KitCase& c, const Values& v, const std::string& dxfPath, double scale,
                     std::vector<std::string>* texts) {
    const DxfContent dxf = readDxf(dxfPath);
    for (const Expected& e : c.expected) {
        const auto* r = dimensionResult(doc, "S1", e.id);
        ASSERT_NE(r, nullptr) << c.base << " " << e.id;
        ASSERT_EQ(r->state, annotations::DimensionState::Ok) << c.base << " " << e.id << ": " << r->reason;
        const double want = e.value(v);
        EXPECT_NEAR(r->value, want, 1e-6) << c.base << " " << e.id;
        EXPECT_EQ(r->text, dimText(*r, want)) << c.base << " " << e.id;
        EXPECT_TRUE(hasText(dxf, r->text)) << c.base << " " << e.id << " text '" << r->text << "' not in " << dxfPath;
        if (texts) texts->push_back(r->text);
        if (e.linear)  // размерная линия на листе = значение модели · масштаб листа
            EXPECT_TRUE(dimLength(dxf, want * scale, e.horizontal))
                << c.base << " " << e.id << ": no DIM line of " << want * scale;
    }
}

// Проверка DXF через ezdxf: тексты размеров и обозначение есть, у каждого вида (прямоугольник
// листа) есть элементы слоя VISIBLE. Пустая строка — успех или ezdxf не задан.
std::string ezdxfKit(const std::string& dxf, const std::vector<std::string>& texts, const std::vector<views::Box2>& boxes) {
    const char* py = std::getenv("BENDCORE_PYTHON_EZDXF");
    if (!py || !*py) return {};
    std::ostringstream spec;
    spec.precision(17);
    for (const views::Box2& b : boxes) spec << "box " << b.minX << " " << b.minY << " " << b.maxX << " " << b.maxY << "\n";
    for (const std::string& t : texts) spec << "text " << t << "\n";
    const std::string specPath = dxf.substr(0, dxf.rfind('/')) + ".ezdxf_spec", script = dv2test::outPath("reference_kits_ezdxf.py");
    if (!saveToFile(specPath, spec.str()).ok()) return "cannot write the spec";
    const std::string code =
        "import sys, ezdxf\n"
        "doc = ezdxf.readfile(sys.argv[1])\n"
        "audit = doc.audit()\n"
        "msp = doc.modelspace()\n"
        "texts = set(ezdxf.decode_dxf_unicode(e.dxf.text) for e in msp.query('TEXT'))\n"
        "pts = []\n"
        "for e in msp.query('*[layer==\"VISIBLE\"]'):\n"
        "    t = e.dxftype()\n"
        "    if t == 'LINE': pts.append(((e.dxf.start.x + e.dxf.end.x) / 2, (e.dxf.start.y + e.dxf.end.y) / 2))\n"
        "    elif t in ('ARC', 'CIRCLE'): pts.append((e.dxf.center.x, e.dxf.center.y))\n"
        "    elif t == 'LWPOLYLINE': pts.extend((p[0], p[1]) for p in e.get_points('xy'))\n"
        "    elif t == 'SPLINE': pts.extend((p[0], p[1]) for p in e.control_points)\n"
        "errors = []\n"
        "if doc.dxfversion != 'AC1015': errors.append('version ' + doc.dxfversion)\n"
        "if audit.errors: errors.append('audit errors %d' % len(audit.errors))\n"
        "if doc.header.get('$INSUNITS') != 4: errors.append('INSUNITS')\n"
        "for line in open(sys.argv[2], encoding='utf-8'):\n"
        "    kind, rest = line.rstrip('\\n').split(' ', 1)\n"
        "    if kind == 'text' and rest not in texts: errors.append('no text ' + rest)\n"
        "    if kind == 'box':\n"
        "        x0, y0, x1, y1 = map(float, rest.split())\n"
        "        n = sum(1 for x, y in pts if x0 - 0.5 <= x <= x1 + 0.5 and y0 - 0.5 <= y <= y1 + 0.5)\n"
        "        if n == 0: errors.append('empty view ' + rest)\n"
        "print('OK' if not errors else '; '.join(errors))\n";
    if (!saveToFile(script, code).ok()) return "cannot write the ezdxf script";
    int rc = 0;
    const std::string out = dv2test::runCommand(std::string(py) + " " + script + " '" + dxf + "' '" + specPath + "'", &rc);
    if (rc != 0) return "ezdxf failed: " + out;
    if (out != "OK\n") return "ezdxf: " + out;
    return {};
}

void checkViewSizes(const ComputedSheet& cs, const Vec3& size, const std::string& where) {
    // Габарит видов в мм модели: F — X × Z, T — X × Y, L — Y × Z (ГОСТ 2.305, п. 5.1).
    const std::map<std::string, std::pair<double, double>> want{
        {"F", {size.x, size.z}}, {"T", {size.x, size.y}}, {"L", {size.y, size.z}}};
    for (const ComputedView& v : cs.views) {
        const auto it = want.find(v.id);
        if (it == want.end()) continue;
        const views::Box2& b = v.sheetView.view.bounds;
        EXPECT_NEAR(b.maxX - b.minX, it->second.first, 0.02) << where << " view " << v.id << " width";
        EXPECT_NEAR(b.maxY - b.minY, it->second.second, 0.02) << where << " view " << v.id << " height";
    }
}

void runKit(KitCase c) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = kitparts::instantiate(c.part);
    const Values v0 = valuesOf(*part, c.part.base);
    auto snap = snapshotPart(*part, c.props);
    ASSERT_TRUE(snap.ok()) << snap.error().message;
    const double vol = std::abs(snap.value().shape.volumeProperties().value().volume);
    EXPECT_NEAR(vol, c.part.volume(v0), 1e-6 * vol) << c.base;  // та же деталь, что в тесте модели

    DrawingDocument doc;
    doc.model().kind = ModelKind::Part;
    doc.model().path = c.base + ".json";
    doc.model().properties = c.props;
    doc.setFont(font);
    SheetDef s;
    s.id = "S1";
    s.format = {GostFormat::A3, 1, Orientation::Landscape};
    s.title.organization = "bendcore";
    s.title.developer = {"Иванов", "12.26"};
    kitViews(s, c.section);
    c.annotate(s, snap.value());
    s.roughnessRemainder = annotations::RoughnessSpec{};
    s.roughnessRemainder->value = "6,3";
    s.technicalRequirements = {"Неуказанные предельные отклонения размеров: H14, h14, ±IT14/2.", "Острые кромки притупить."};
    doc.sheets().push_back(std::move(s));

    const std::size_t viewCount = c.section ? 5u : 4u;
    views::ViewCache cache(32, 4);
    auto rep = doc.update(snap.value(), cache);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    EXPECT_EQ(rep.value().viewsComputed, viewCount);
    EXPECT_TRUE(rep.value().dangling.empty()) << c.base << ": " << rep.value().dangling.front();
    const ComputedSheet cs = doc.computedSheets()[0];
    ASSERT_EQ(cs.views.size(), viewCount);
    const double scale = cs.scale.value();
    std::vector<views::Box2> boxes;
    for (const ComputedView& v : cs.views) {
        EXPECT_FALSE(v.sheetView.view.edges.empty()) << c.base << " view " << v.id << " is empty";
        std::size_t visible = 0;
        for (const views::ViewEdge& e : v.sheetView.view.edges) visible += e.visibility == views::Visibility::Visible;
        EXPECT_GT(visible, 0u) << c.base << " view " << v.id << " has no visible lines";
        const views::Box2 b = v.sheetView.sheetBounds();
        boxes.push_back(b);
        EXPECT_GT(b.minX, 20.0) << c.base << " " << v.id;  // в рамке листа (ГОСТ 2.104, поле подшивки 20 мм)
        EXPECT_LT(b.maxX, cs.sheet.widthMm - 5.0) << c.base << " " << v.id;
        EXPECT_GT(b.minY, 5.0) << c.base << " " << v.id;
        EXPECT_LT(b.maxY, cs.sheet.heightMm - 5.0) << c.base << " " << v.id;
    }
    checkViewSizes(cs, c.size, c.base);
    if (c.section) {
        EXPECT_EQ(cs.views[4].label.rfind("А–А", 0), 0u) << cs.views[4].label;
        ASSERT_TRUE(cs.views[4].section);
        EXPECT_GT(cs.views[4].section->sectionArea, 0.0);
    }
    EXPECT_EQ(cs.title.designation, c.props.designation);
    EXPECT_EQ(cs.title.name, c.props.name);
    EXPECT_EQ(cs.title.material, c.props.material);
    EXPECT_EQ(cs.title.scale, cs.scale.label());
    const double mass = vol * 1e-9 * c.props.density.value();
    EXPECT_EQ(cs.title.mass, annotations::formatNumber(mass, mass < 1 ? 3 : 2));

    const std::string dir = dv2test::outPath("kit_" + c.base);
    ExportKitOptions ko;
    ko.directory = dir;
    ko.baseName = c.base;
    ko.font = font;
    auto kit = exportKit(doc, nullptr, ko);
    ASSERT_TRUE(kit.ok()) << kit.error().message;
    EXPECT_EQ(kit.value().drawingPages, 1);
    ASSERT_EQ(kit.value().files.size(), 3u);  // PDF, DXF, SVG
    const std::string pdf = dir + "/" + c.base + ".pdf", dxf = dir + "/" + c.base + "_S1.dxf";
    std::vector<std::string> texts{c.props.designation};
    checkDimensions(doc, c, v0, dxf, scale, &texts);
    const DxfContent dc = readDxf(dxf);
    EXPECT_NEAR(dc.limMaxX, cs.sheet.widthMm, 1e-6);
    EXPECT_NEAR(dc.limMaxY, cs.sheet.heightMm, 1e-6);
    if (std::string err = ezdxfKit(dxf, texts, boxes); !err.empty()) ADD_FAILURE() << c.base << ": " << err;
#ifdef BENDCORE_PDFINFO
    {
        int code = 0;
        const std::string info = dv2test::runCommand(std::string(BENDCORE_PDFINFO) + " '" + pdf + "'", &code);
        EXPECT_EQ(code, 0) << info;
        EXPECT_NE(info.find("Pages:           1\n"), std::string::npos) << info;
        EXPECT_NE(info.find("1190.55 x 841.89 pts (A3)"), std::string::npos) << info;
    }
#endif
#ifdef BENDCORE_PDFTOTEXT
    {
        int code = 0;
        const std::string t = dv2test::runCommand(std::string(BENDCORE_PDFTOTEXT) + " -layout '" + pdf + "' -", &code);
        EXPECT_EQ(code, 0);
        for (const std::string& want : {c.props.designation, c.props.name, cs.title.mass})
            EXPECT_NE(t.find(want), std::string::npos) << c.base << " pdftotext: '" << want << "' missing";
    }
#endif

    // Изменение параметра модели → новые значения размеров, отчёт об устаревших.
    for (const auto& [k, x] : c.change) setVariable(*part, k, x);
    ASSERT_TRUE(part->rebuild().failed.empty()) << c.base;
    const Values v1 = valuesOf(*part, c.part.base);
    auto snap2 = snapshotPart(*part, c.props);
    ASSERT_TRUE(snap2.ok());
    auto rep2 = doc.update(snap2.value(), cache);
    ASSERT_TRUE(rep2.ok()) << rep2.error().message;
    EXPECT_TRUE(rep2.value().modelChanged);
    EXPECT_TRUE(rep2.value().dangling.empty()) << c.base << ": " << rep2.value().dangling.front();
    for (const std::string& id : c.changedIds) {  // «S1/L: 100 → 120»
        const auto& st = rep2.value().stale;
        EXPECT_TRUE(std::any_of(st.begin(), st.end(), [&](const std::string& x) { return x.rfind("S1/" + id + ":", 0) == 0; }))
            << c.base << ": dimension " << id << " not reported as changed";
    }
    if (c.sizeOf) checkViewSizes(doc.computedSheets()[0], c.sizeOf(v1), c.base + " after change");
    auto kit2 = exportKit(doc, nullptr, ko);
    ASSERT_TRUE(kit2.ok()) << kit2.error().message;
    checkDimensions(doc, c, v1, dxf, doc.computedSheets()[0].scale.value(), nullptr);
    std::printf("[reference kit] %-18s scale %s, %zu views, %zu dims, mass %s kg\n", c.base.c_str(), cs.scale.label().c_str(),
                cs.views.size(), doc.sheets()[0].dimensions.size(), cs.title.mass.c_str());
}

}  // namespace

TEST(DrawingReferenceKits, Cover) { runKit(coverKit()); }
TEST(DrawingReferenceKits, Housing) { runKit(housingKit()); }
TEST(DrawingReferenceKits, CounterboredPlate) { runKit(counterboredPlateKit()); }
TEST(DrawingReferenceKits, Pulley) { runKit(pulleyKit()); }
TEST(DrawingReferenceKits, Bushing) { runKit(bushingKit()); }
TEST(DrawingReferenceKits, Support) { runKit(supportKit()); }
TEST(DrawingReferenceKits, GridPlate) { runKit(gridPlateKit()); }
TEST(DrawingReferenceKits, DraftedBoss) { runKit(draftedBossKit()); }
TEST(DrawingReferenceKits, SweptGrip) { runKit(sweptGripKit()); }
TEST(DrawingReferenceKits, RibbedBracket) { runKit(ribbedBracketKit()); }
