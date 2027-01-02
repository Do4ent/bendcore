// Комплекты чертежей эталонных деталей: общая часть (reference_kit_support.hpp).

#include "reference_kit_support.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace kittest {

using bendcore::modeling::refparts::phase1Parts;
using bendcore::modeling::refparts::phase2Parts;

ReferencePart referencePart(const std::string& name) {
    for (auto* make : {&phase1Parts, &phase2Parts})
        for (ReferencePart& p : (*make)())
            if (p.name == name) return std::move(p);
    return {};
}

Expected param(const std::string& id, const std::string& name, bool linear, bool horizontal) {
    return {id, [name](const Values& v) { return v.at(name); }, linear, horizontal};
}

// Документ детали с базовыми значениями параметров.
std::unique_ptr<PartDocument> instantiate(const ReferencePart& part) {
    auto doc = std::make_unique<PartDocument>(bendcore::modeling::partRegistry());
    for (const auto& [k, x] : part.base) bendcore::modeling::refparts::setVar(*doc, k, x);
    part.build(*doc);
    bendcore::modeling::refparts::built(*doc);
    return doc;
}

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

annotations::Anchor vtx(const ModelSnapshot& m, Vec3 p, double tol) {
    return anchorOn(m, ElementKind::Vertex, vertexAt(m, p, tol), AnchorKind::Point);
}
annotations::Anchor circ(const ModelSnapshot& m, Vec3 c, double r, AnchorKind k) {
    return anchorOn(m, ElementKind::Edge, circleEdge(m, c, r), k);
}
annotations::Anchor onSection(const ModelSnapshot& m, ElementKind kind, std::optional<std::uint32_t> face, Point2 at) {
    annotations::Anchor a = anchorOn(m, kind, face, AnchorKind::Section);
    a.at = at;
    return a;
}

// Плоская грань с нормалью ±n, содержащая точку p (единственная).
std::optional<std::uint32_t> planeFace(const ModelSnapshot& m, Vec3 p, Vec3 n, double tol) {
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
std::optional<std::uint32_t> cylinderFaceAt(const ModelSnapshot& m, double r, Vec3 p, double tol) {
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
        if (e.linear) {  // размерная линия на листе = значение модели · масштаб вида размера
            // Проекционные виды — масштаб листа; разрез вне проекционной связи может быть крупнее/мельче.
            double viewScale = scale;
            const auto& items = doc.sheets()[0].dimensions;
            const auto item = std::find_if(items.begin(), items.end(), [&](const DimensionItem& d) { return d.id == e.id; });
            if (item != items.end())
                for (const ComputedView& cv : doc.computedSheets()[0].views)
                    if (cv.id == item->view) viewScale = cv.sheetView.scale;
            EXPECT_TRUE(dimLength(dxf, want * viewScale, e.horizontal))
                << c.base << " " << e.id << ": no DIM line of " << want * viewScale;
        }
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

std::string addRoughness(SheetDef& s, const ModelSnapshot& m, const std::vector<Rough>& rough, std::vector<std::uint32_t>& edges) {
    for (const Rough& r : rough) {
        const auto idx = r.edge(m);
        if (!idx) return "edge of roughness '" + r.id + "' not found in the model";
        auto ref = elementReference(m, ElementKind::Edge, *idx);
        if (!ref.ok()) return ref.error().message;
        RoughnessItem ri;
        ri.id = r.id;
        ri.view = r.view;
        ri.edge = ref.value();
        ri.at = r.at;
        ri.spec.value = r.value;
        s.roughness.push_back(ri);
        edges.push_back(*idx);
    }
    return {};
}

// Расстояние от точки до отрезка.
double distToSegment(Point2 p, Point2 a, Point2 b) {
    const double dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
    const double t = len2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0) : 0.0;
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

// Шероховатость комплекта: каждый знак построен; его вершина (или конец линии-выноски) лежит на
// изображении ребра модели — видимой линии вида (проверка по геометрии листа, независимо от
// кода размещения); линии и тексты знаков и знака «остальное» есть в DXF листа.
void checkRoughnessSigns(const std::string& base, const ComputedSheet& cs, const std::vector<Rough>& rough,
                         const std::vector<std::uint32_t>& edges, const DxfContent& dxf) {
    ASSERT_EQ(cs.roughness.size(), rough.size()) << base;
    ASSERT_EQ(edges.size(), rough.size()) << base;
    for (std::size_t i = 0; i < rough.size(); ++i) {
        const std::string where = base + " roughness '" + rough[i].id + "'";
        ASSERT_TRUE(cs.roughness[i].has_value()) << where << " is dangling";
        const annotations::SymbolGeometry& g = *cs.roughness[i];
        const auto cv = std::find_if(cs.views.begin(), cs.views.end(), [&](const ComputedView& v) { return v.id == rough[i].view; });
        ASSERT_NE(cv, cs.views.end()) << where;
        bool onEdge = false;
        for (const views::ViewEdge& e : cv->sheetView.view.edges) {
            if (e.visibility != views::Visibility::Visible || !e.edgeIndex || *e.edgeIndex != edges[i]) continue;
            std::vector<Point2> pts;
            if (const auto* l = std::get_if<LineSeg>(&e.curve)) pts = {l->a, l->b};
            else if (const auto* pl = std::get_if<Polyline>(&e.curve)) pts = pl->points;
            for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
                const Point2 a = cv->sheetView.toSheet(pts[k]), b = cv->sheetView.toSheet(pts[k + 1]);
                for (const LineSeg& sl : g.lines)
                    for (const Point2& p : {sl.a, sl.b})
                        if (distToSegment(p, a, b) < 1e-6) onEdge = true;
            }
        }
        EXPECT_TRUE(onEdge) << where << ": the sign does not touch the image of the edge in view " << rough[i].view;
        EXPECT_FALSE(g.lines.empty()) << where;
        std::size_t exported = 0;
        for (const LineSeg& sl : g.lines) {
            for (const auto& dl : dxf.lines) {
                const bool same = (std::abs(dl.x0 - sl.a.x) < 1e-3 && std::abs(dl.y0 - sl.a.y) < 1e-3 && std::abs(dl.x1 - sl.b.x) < 1e-3 &&
                                   std::abs(dl.y1 - sl.b.y) < 1e-3) ||
                                  (std::abs(dl.x0 - sl.b.x) < 1e-3 && std::abs(dl.y0 - sl.b.y) < 1e-3 && std::abs(dl.x1 - sl.a.x) < 1e-3 &&
                                   std::abs(dl.y1 - sl.a.y) < 1e-3);
                if (same) {
                    ++exported;
                    break;
                }
            }
        }
        EXPECT_EQ(exported, g.lines.size()) << where << ": sign lines in DXF";
        EXPECT_TRUE(hasText(dxf, "Ra " + rough[i].value)) << where << ": text 'Ra " << rough[i].value << "' not in DXF";
        for (const auto& lb : g.labels) EXPECT_TRUE(hasText(dxf, lb.text)) << where << ": label '" << lb.text << "'";
    }
    EXPECT_TRUE(hasText(dxf, "Ra 6,3")) << base << ": remainder sign text";
}

void runKit(KitCase c) {
    const TrueTypeFont* font = dv2test::systemFont();
    if (!font) GTEST_SKIP() << "no system TrueType font";
    auto part = instantiate(c.part);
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
    std::vector<std::uint32_t> roughEdges;  // ребро модели каждого знака
    {
        const std::string err = addRoughness(s, snap.value(), c.rough, roughEdges);
        ASSERT_TRUE(err.empty()) << c.base << ": " << err;
    }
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
    EXPECT_GE(doc.sheets()[0].dimensions.size(), 4u) << c.base;  // 4–9 размеров комплекта
    EXPECT_LE(doc.sheets()[0].dimensions.size(), 9u) << c.base;
    EXPECT_FALSE(c.rough.empty()) << c.base << ": no roughness signs";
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
    checkRoughnessSigns(c.base, cs, c.rough, roughEdges, dc);
    if (c.extra) c.extra(cs, dc);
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
        for (const std::string& want : {c.props.designation, c.props.name, cs.title.mass, "Ra " + c.rough.front().value, std::string("Ra 6,3")})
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
    ASSERT_EQ(doc.computedSheets()[0].roughness.size(), c.rough.size());
    for (std::size_t i = 0; i < c.rough.size(); ++i)
        EXPECT_TRUE(doc.computedSheets()[0].roughness[i].has_value()) << c.base << ": roughness '" << c.rough[i].id << "' lost after the change";
    auto kit2 = exportKit(doc, nullptr, ko);
    ASSERT_TRUE(kit2.ok()) << kit2.error().message;
    checkDimensions(doc, c, v1, dxf, doc.computedSheets()[0].scale.value(), nullptr);
    std::printf("[reference kit] %-18s scale %s, %zu views, %zu dims, mass %s kg\n", c.base.c_str(), cs.scale.label().c_str(),
                cs.views.size(), doc.sheets()[0].dimensions.size(), cs.title.mass.c_str());
}

}  // namespace kittest
