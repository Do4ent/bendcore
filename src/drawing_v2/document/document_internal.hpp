// Internal declarations shared by the files that implement DrawingDocument::update, render and
// validate (src/drawing_v2/document/document_*.cpp). Not part of the public API.
#pragma once

#include <bendcore/drawing_v2/drawing_document.hpp>
#include <bendcore/drawing_v2/weld_marks.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <future>
#include <set>

namespace bendcore::drawing_v2::document {

using namespace views;
using annotations::Anchor;
using annotations::DimensionResult;
using annotations::DimensionState;
using annotations::ModelBinding;
using annotations::ModelRef;


inline Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

// Высота надписи над видом (renderViewLabel: отступ 5 + буквы 7) — запас при компоновке.
constexpr double kLabelRoom = kViewLabelRoom;

struct Rect2 {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    double w() const { return x1 - x0; }
    double h() const { return y1 - y0; }
    bool valid() const { return w() > 1.0 && h() > 1.0; }
};

inline std::uint64_t fnv(std::uint64_t h, const void* data, std::size_t n) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}
inline std::uint64_t fnvDouble(std::uint64_t h, double v) {
    const long long q = std::llround(v * 1e9);
    return fnv(h, &q, sizeof q);
}

inline bool isGroupView(const ViewDef& v) {
    return v.kind == ViewKind::Base || v.kind == ViewKind::Projected || (v.kind == ViewKind::Section && v.side);
}

// A1d: an overlaid section is drawn on its marking view (placed at the trace of the plane), it has no cell of its own.
inline bool isOverlay(const ViewDef& v) { return v.kind == ViewKind::Section && v.sectionOverlay; }

inline int rank(modeling::ResolveMethod m) {
    switch (m) {
        case modeling::ResolveMethod::Exact: return 0;
        case modeling::ResolveMethod::History: return 1;
        case modeling::ResolveMethod::Signature: return 2;
        case modeling::ResolveMethod::Broken: return 3;
    }
    return 3;
}

// Ряд масштабов ГОСТ 2.302 по убыванию, не больше maxScale.
inline std::vector<ScaleRatio> scalesUpTo(const ScaleRatio& maxScale) {
    std::vector<ScaleRatio> out;
    for (const ScaleRatio& s : gostScales())
        if (s.value() <= maxScale.value() * (1 + 1e-12)) out.push_back(s);
    return out;
}

inline std::string formatMass(double kg) {
    // ГОСТ 2.104: масса в килограммах без единицы; ЕСКД — десятичная запятая.
    const int decimals = kg < 1.0 ? 3 : (kg < 100.0 ? 2 : 1);
    return annotations::formatNumber(kg, decimals);
}

inline Box2 inflate(Box2 b, double top) {
    if (b.empty) return b;
    b.maxY += top;
    return b;
}

// Положение вида: точка привязки так, чтобы центр габарита (с местом под надпись сверху) был в c.
// The view on the sheet with the breaks and the crop contour of its definition.
inline SheetView sheetViewOf(const ViewDef& def, const ProjectedView& v, double scale, Point2 anchor) {
    return SheetView{v, scale, anchor, def.breaks, def.crop};
}

// The same for a view with breaks or a crop contour (what is drawn is centred at c).
inline Point2 anchorForCenter(const SheetView& v, Point2 c, double labelRoom) {
    SheetView at = v;
    at.anchor = {0, 0};
    const Box2 b = at.sheetBounds();
    return {c.x - 0.5 * (b.minX + b.maxX), c.y - labelRoom / 2.0 - 0.5 * (b.minY + b.maxY)};
}

inline Point2 anchorForCenter(const ProjectedView& v, double scale, Point2 c, double labelRoom) {
    const double cx = 0.5 * (v.bounds.minX + v.bounds.maxX);
    const double cy = 0.5 * (v.bounds.minY + v.bounds.maxY);
    return {c.x - scale * cx, c.y - labelRoom / 2.0 - scale * cy};
}

// Точка и направление 2D-линии вида с параметром t.
struct LinePick {
    Point2 a, b;
    double length = 0;
};
inline std::optional<LinePick> straightPiece(const Curve2& c) {
    if (const auto* l = std::get_if<LineSeg>(&c)) {
        return LinePick{l->a, l->b, std::hypot(l->b.x - l->a.x, l->b.y - l->a.y)};
    }
    if (const auto* p = std::get_if<Polyline>(&c)) {
        if (p->points.size() < 2) return std::nullopt;
        LinePick best;
        for (std::size_t i = 0; i + 1 < p->points.size(); ++i) {
            const double len = std::hypot(p->points[i + 1].x - p->points[i].x, p->points[i + 1].y - p->points[i].y);
            if (len > best.length) best = {p->points[i], p->points[i + 1], len};
        }
        if (best.length > 0) return best;
    }
    return std::nullopt;
}

// Точка на кривой для выноски позиции и её «вес» (длина).
inline std::optional<std::pair<Point2, double>> pickPoint(const Curve2& c) {
    if (auto s = straightPiece(c)) return std::make_pair(Point2{0.5 * (s->a.x + s->b.x), 0.5 * (s->a.y + s->b.y)}, s->length);
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    if (const auto* a = std::get_if<Arc>(&c)) {
        double sweep = a->endDeg - a->startDeg;
        while (sweep <= 0) sweep += 360.0;
        const double mid = (a->startDeg + sweep / 2.0) * kDeg;
        return std::make_pair(Point2{a->center.x + a->radius * std::cos(mid), a->center.y + a->radius * std::sin(mid)},
                              a->radius * sweep * kDeg);
    }
    if (const auto* ci = std::get_if<Circle>(&c)) {
        const double ang = 45.0 * kDeg;
        return std::make_pair(Point2{ci->center.x + ci->radius * std::cos(ang), ci->center.y + ci->radius * std::sin(ang)},
                              2 * 3.14159265358979323846 * ci->radius);
    }
    return std::nullopt;
}

// Деталь сборки (дочерняя форма), которой принадлежит ребро вида: по ребру или грани модели; у
// контура фигуры сечения без ссылок — по области сечения, на контуре которой лежит ребро.
inline std::optional<std::size_t> edgeChild(const ModelSnapshot& model, const ViewEdge& e, const SectionView* section) {
    if (e.edgeIndex && *e.edgeIndex < model.edgeChild.size() && model.edgeChild[*e.edgeIndex] != UINT32_MAX)
        return model.edgeChild[*e.edgeIndex];
    if (e.faceIndex && *e.faceIndex < model.faceChild.size() && model.faceChild[*e.faceIndex] != UINT32_MAX)
        return model.faceChild[*e.faceIndex];
    if (section && section->regionOwner.size() == section->regions.size() && e.cls == EdgeClass::SectionCut && !model.childOwner.empty())
        if (auto o = annotations::sectionEdgeOwner(*section, e, 0.05); o && *o >= 0) return std::size_t(*o);
    return std::nullopt;
}

// Определение с позицией для детали child: первое определение цепочки вхождений в спецификации.
inline std::optional<assembly_v2::DefinitionId> childPosition(const ModelSnapshot& model, std::size_t child,
                                                       const annotations::Specification& spec) {
    if (child < model.childChain.size()) {
        for (assembly_v2::DefinitionId d : model.childChain[child])
            if (spec.positionOf(d)) return d;
        return std::nullopt;
    }
    if (child < model.childOwner.size() && spec.positionOf(model.childOwner[child])) return model.childOwner[child];
    return std::nullopt;
}

// A point of a callout on a visible line of a broken or cropped view: the usual one, or, when it is not drawn, another point of the
// same straight piece; nullopt when nothing of the line is drawn.
inline std::optional<std::pair<Point2, double>> pickShown(const SheetView& sv, const Curve2& c) {
    auto p = pickPoint(c);
    if (!p || !sv.cut() || !sv.hidden(p->first)) return p;
    if (auto sp = straightPiece(c))
        for (const double f : {0.25, 0.75, 0.1, 0.9, 0.02, 0.98}) {
            const Point2 q{sp->a.x + f * (sp->b.x - sp->a.x), sp->a.y + f * (sp->b.y - sp->a.y)};
            if (!sv.hidden(q)) return std::pair<Point2, double>{q, p->second};
        }
    return std::nullopt;
}

// The point at parameter t of the drawn line a-b (sheet) of a broken or cropped view, moved to the nearest drawn parameter when it
// falls into a gap or outside the crop contour.
inline Point2 shownOnLine(const SheetView& sv, Point2 a, Point2 b, double t) {
    auto at = [&](double u) { return Point2{a.x + u * (b.x - a.x), a.y + u * (b.y - a.y)}; };
    if (!sv.cut()) return at(t);
    for (int k = 0; k <= 100; ++k)
        for (const double u : {t - 0.01 * k, t + 0.01 * k})
            if (u >= 0.0 && u <= 1.0 && !sv.hidden(sv.fromSheet(at(u)))) return at(u);
    return at(t);
}

// Составные части, видимые на виде, и точки выносок на их изображении (мм листа): середины самых
// длинных видимых прямых участков линий и точки на 1/4 и 3/4 длинных участков (до 12 на деталь), точки внутри фигур сечения деталей,
// точки внутри контура условного изображения подшипника (ГОСТ 2.420).
inline std::map<assembly_v2::DefinitionId, std::vector<Point2>> shownParts(const ModelSnapshot& model,
                                                                     const annotations::Specification& spec,
                                                                     const ComputedView& cv) {
    std::map<assembly_v2::DefinitionId, std::vector<Point2>> out;
    std::map<assembly_v2::DefinitionId, std::vector<std::pair<double, Point2>>> lines;
    for (const ViewEdge& e : cv.sheetView.view.edges) {
        if (e.visibility != Visibility::Visible) continue;
        const auto c = edgeChild(model, e, nullptr);
        if (!c) continue;
        const auto owner = childPosition(model, *c, spec);
        if (!owner) continue;
        if (auto p = pickShown(cv.sheetView, e.curve)) lines[*owner].push_back({p->second, cv.sheetView.toSheet(p->first)});
        // На длинном прямом участке (на листе > 16 мм) — ещё точки на 1/4 и 3/4 длины: выбор
        // точки выноски без пересечений (ГОСТ 2.109).
        if (auto sp = straightPiece(e.curve); sp && sp->length * cv.sheetView.scale > 16.0)
            for (double f : {0.25, 0.75}) {
                const Point2 q{sp->a.x + f * (sp->b.x - sp->a.x), sp->a.y + f * (sp->b.y - sp->a.y)};
                if (cv.sheetView.cut() && cv.sheetView.hidden(q)) continue;
                lines[*owner].push_back({0.99 * sp->length, cv.sheetView.toSheet(q)});
            }
    }
    if (cv.section && cv.section->regionOwner.size() == cv.section->regions.size() && !model.childOwner.empty()) {
        for (std::size_t i = 0; i < cv.section->regions.size(); ++i) {
            if (cv.section->regionOwner[i] < 0) continue;
            const auto owner = childPosition(model, std::size_t(cv.section->regionOwner[i]), spec);
            if (!owner) continue;
            if (auto p = annotations::regionInteriorPoint(cv.section->regions[i]); p && !(cv.sheetView.cut() && cv.sheetView.hidden(*p)))
                out[*owner].push_back(cv.sheetView.toSheet(*p));
        }
    }
    for (const annotations::BearingImage& b : cv.bearings) {
        const auto owner = childPosition(model, b.info.child, spec);
        if (!owner) continue;
        const Point2 u = b.axis, w{-b.axis.y, b.axis.x};
        for (double side : {1.0, -1.0}) {
            // Между диагоналями, ближе к внутреннему кольцу: s = B/2, t = d/2 + (D − d)/8.
            const double t = side * (b.info.d / 2.0 + (b.info.D - b.info.d) / 8.0);
            out[*owner].push_back(cv.sheetView.toSheet({b.origin.x + u.x * b.info.B / 2.0 + w.x * t,
                                                         b.origin.y + u.y * b.info.B / 2.0 + w.y * t}));
        }
    }
    for (auto& [owner, pts] : lines) {
        std::stable_sort(pts.begin(), pts.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (std::size_t k = 0; k < pts.size() && k < 12; ++k) out[owner].push_back(pts[k].second);
    }
    return out;
}

// Надпись над видом и обозначения, которые вид ставит на других видах: секущая плоскость разреза
// (штрихи, стрелки, буквы — ГОСТ 2.305, разд. 6), окружность и буква выносного элемента (разд. 8).
inline Status renderViewMarks(Drawing& d, const ComputedView& cv, const std::map<std::string, const ComputedView*>& byId,
                       const RenderOptions& ro, const TextMetrics* font) {
    if (cv.kind == ViewKind::Auxiliary) {
        // Дополнительный вид (ГОСТ 2.305, п. 5.4–5.6): надпись над видом (со знаком «повернуто») и
        // стрелка с буквой на родительском виде.
        auto lb = renderAuxiliaryLabel(d, cv.sheetView, cv.label, cv.rotationDeg, font, ro);
        if (!lb) return lb.error();
        if (cv.arrow)
            if (auto st = renderViewArrow(d, *cv.arrow, cv.letter, ro); !st) return st;
        return okStatus();
    }
    if (cv.kind == ViewKind::Flat) {
        // Надпись «Развёртка» со знаком «развёрнуто» (знак «повёрнуто» ГОСТ 2.305, п. 5.6).
        auto lb = renderAuxiliaryLabel(d, cv.sheetView, cv.label, 90.0, font, ro);
        if (!lb) return lb.error();
        return okStatus();
    }
    if (isOverlay(cv.def)) return okStatus();  // A1d: no label, no letter, no mark of the plane
    if (cv.kind == ViewKind::Section && cv.def.sectionRotation != 0.0 && !cv.label.empty()) {
        // A1d: a turned extracted section - the label with the sign "turned" (GOST 2.305, rotation sign; not verified).
        auto lb = renderAuxiliaryLabel(d, cv.sheetView, cv.label, cv.def.sectionRotation, font, ro);
        if (!lb) return lb.error();
    } else if (!cv.label.empty()) {
        if (auto st = renderViewLabel(d, cv.sheetView, cv.label, ro); !st) return st;
    }
    if (cv.kind == ViewKind::Section && byId.count(cv.def.markView)) {
        const SheetView& parent = byId.at(cv.def.markView)->sheetView;
        if (!cv.def.sectionPath.empty()) {
            auto segs = brokenSectionSegments(parent.view.frame, cv.def.sectionPath, cv.def.sectionFlip);
            if (!segs) return segs.error();
            auto mk = renderBrokenPlaneMark(d, parent, segs.value(), cv.letter, 12.0, ro);
            if (!mk) return mk.error();
        } else if (cv.def.stepPoints.empty()) {
            const CuttingPlane plane{cv.def.planePoint, -1.0 * cv.sheetView.view.frame.toward};
            auto mk = renderCuttingPlaneMark(d, parent, plane, cv.letter, 12.0, ro);
            if (!mk) return mk.error();
        } else {
            std::vector<CuttingPlane> planes{{cv.def.planePoint, -1.0 * cv.sheetView.view.frame.toward}};
            for (const Vec3& p : cv.def.stepPoints) planes.push_back({p, -1.0 * cv.sheetView.view.frame.toward});
            auto mk = renderSteppedPlaneMark(d, parent, planes, cv.letter, 12.0, ro);
            if (!mk) return mk.error();
        }
    }
    if (cv.kind == ViewKind::Detail && byId.count(cv.def.parent))
        if (auto st = renderDetailMark(d, byId.at(cv.def.parent)->sheetView, cv.def.detailCenter, cv.def.detailRadius, cv.letter, ro);
            !st)
            return st;
    return okStatus();
}

// Габарит строки текста (с поворотом — габарит повёрнутого прямоугольника) с запасом: наклон
// букв 75° (ГОСТ 2.304) выносит верх строки вправо на h · ctg 75°, и 0,5 мм со всех сторон.
inline Rect textBox(Point2 at, const std::string& utf8, double height, double rotationDeg, HAlign ha, VAlign va,
             const TextMetrics* font) {
    const double w = annotations::estimateTextWidth(utf8, height, font);
    const double x0 = ha == HAlign::Left ? 0.0 : ha == HAlign::Center ? -w / 2.0 : -w;
    const double y0 = va == VAlign::Baseline ? 0.0 : va == VAlign::Middle ? -height / 2.0 : -height;
    const double a = rotationDeg * 3.14159265358979323846 / 180.0, c = std::cos(a), s = std::sin(a);
    const double slant = height / std::tan(kGostTextSlantDeg * 3.14159265358979323846 / 180.0), pad = 0.5;
    Rect r{1e300, 1e300, -1e300, -1e300};
    for (double u : {x0 - pad, x0 + w + slant + pad})
        for (double v : {y0 - pad, y0 + height + pad}) {
            const double x = at.x + u * c - v * s, y = at.y + u * s + v * c;
            r = {std::min(r.x0, x), std::min(r.y0, y), std::max(r.x1, x), std::max(r.y1, y)};
        }
    return r;
}

inline void addPolylineObstacles(annotations::BalloonObstacles& obs, const std::vector<Point2>& pts, bool closed) {
    for (std::size_t k = 0; k + 1 < pts.size(); ++k) obs.lines.push_back({pts[k], pts[k + 1]});
    if (closed && pts.size() > 2) obs.lines.push_back({pts.back(), pts.front()});
}

// Дуга против часовой стрелки от startDeg до endDeg (endDeg ≤ startDeg — через 360°; полная
// окружность — sweep 360) хордами не длиннее 10°: хорда отстоит от дуги на r·(1 − cos 5°) ≈
// 0,004·r — меньше зазора, который оставляет раскладка полок.
inline void addArcObstacles(annotations::BalloonObstacles& obs, Point2 c, double r, double startDeg, double sweepDeg) {
    const int n = std::max(1, int(std::ceil(sweepDeg / 10.0 - 1e-9)));
    const double a0 = startDeg * 3.14159265358979323846 / 180.0, da = sweepDeg * 3.14159265358979323846 / 180.0 / n;
    Point2 prev{c.x + r * std::cos(a0), c.y + r * std::sin(a0)};
    for (int k = 1; k <= n; ++k) {
        const Point2 q{c.x + r * std::cos(a0 + k * da), c.y + r * std::sin(a0 + k * da)};
        obs.lines.push_back({prev, q});
        prev = q;
    }
}
inline double arcSweepDeg(const Arc& a) {
    double sweep = std::fmod(a.endDeg - a.startDeg, 360.0);
    if (sweep <= 1e-12) sweep += 360.0;
    return sweep;
}

// Примитив обозначения как препятствие полкам и выноскам позиций: текст — габарит, линии —
// отрезками, дуги и окружности — хордами через 10°, заливка (стрелка) — контуром.
inline void addEntityObstacles(annotations::BalloonObstacles& obs, const Entity& e, const TextMetrics* font) {
    if (const auto* t = std::get_if<Text>(&e.geometry)) {
        obs.boxes.push_back(textBox(t->position, t->utf8, t->height, t->rotationDeg, t->hAlign, t->vAlign, font));
    } else if (const auto* l = std::get_if<LineSeg>(&e.geometry)) {
        obs.lines.push_back(*l);
    } else if (const auto* p = std::get_if<Polyline>(&e.geometry)) {
        addPolylineObstacles(obs, p->points, p->closed);
    } else if (const auto* c = std::get_if<Circle>(&e.geometry)) {
        addArcObstacles(obs, c->center, c->radius, 0.0, 360.0);
    } else if (const auto* a = std::get_if<Arc>(&e.geometry)) {
        addArcObstacles(obs, a->center, a->radius, a->startDeg, arcSweepDeg(*a));
    } else if (const auto* f = std::get_if<SolidFill>(&e.geometry)) {
        addPolylineObstacles(obs, f->points, true);
    }
}

// Знаки шероховатости, допусков и баз (ГОСТ 2.309, 2.308) как препятствия.
inline void addSymbolObstacles(annotations::BalloonObstacles& obs, const annotations::SymbolGeometry& g, const TextMetrics* font) {
    for (const LineSeg& l : g.lines) obs.lines.push_back(l);
    for (const Polyline& p : g.polylines) addPolylineObstacles(obs, p.points, p.closed);
    for (const SolidFill& f : g.fills) addPolylineObstacles(obs, f.points, true);
    for (const Arc& a : g.arcs) addArcObstacles(obs, a.center, a.radius, a.startDeg, arcSweepDeg(a));
    for (const Circle& c : g.circles) addArcObstacles(obs, c.center, c.radius, 0.0, 360.0);
    for (const annotations::DimensionLabel& lb : g.labels)
        obs.boxes.push_back(textBox(lb.position, lb.text, lb.height, lb.rotationDeg, lb.hAlign, VAlign::Baseline, font));
}

struct SheetRegions {
    Rect2 frame;
    Rect2 title;
    Rect2 group;
    Rect2 secondary;
};

// Пункты технических требований листа: заданные пользователем и строка общих допусков (v5).
inline std::vector<std::string> effectiveRequirements(const SheetDef& def) {
    std::vector<std::string> out = def.technicalRequirements;
    if (def.generalTolerances) out.push_back(annotations::generalTolerancesLine(*def.generalTolerances));
    return out;
}

// Области листа: рамка ГОСТ 2.104 (поля 20/5), основная надпись 185×55 в правом нижнем углу (ISO:
// рамка ISO 5457 — поля 20/10, надпись ISO 7200 180×36), технические требования над ней, знак
// «остальное» в правом верхнем углу.
// Frame, title block and the lower bound of the free right column above the technical requirements.
struct FrameAndTitle {
    Rect2 frame;
    Rect2 title;
    double trTop = 0.0;
};

inline FrameAndTitle computeFrameAndTitleTop(const Sheet& sheet, const SheetDef& def, const DrawingSettings& st,
                                             const annotations::AnnotationStyle& style, double groupTable = 0.0) {
    FrameAndTitle r;
    if (st.sheetStyle == SheetStyle::Iso7200) {
        r.frame = {kIso5457LeftMargin, kIso5457Margin, sheet.widthMm - kIso5457Margin, sheet.heightMm - kIso5457Margin};
        r.title = {r.frame.x1 - kIso7200Width, r.frame.y0, r.frame.x1, r.frame.y0 + kIso7200Height};
    } else {
        r.frame = {20.0, 5.0, sheet.widthMm - 5.0, sheet.heightMm - 5.0};
        r.title = {r.frame.x1 - 185.0, r.frame.y0, r.frame.x1, r.frame.y0 + 55.0};
    }
    double trTop = r.title.y1;
    if (const auto requirements = effectiveRequirements(def); !requirements.empty()) {
        // Те же строки, что выведет addTechnicalRequirements (параметры по умолчанию).
        const annotations::TechnicalRequirementsOptions to;
        auto w = annotations::technicalRequirementsLines(requirements, to, style);
        const std::size_t lines = w ? w.value().size() : requirements.size();
        trTop += to.gapAboveTitle + double(lines) * to.lineSpacingFactor * to.textHeight + to.textHeight;
    }
    if (def.partsList) trTop += 8.0 * 9.0;  // перечень ISO 7573: заголовок + строки (оценка)
    trTop += groupTable;  // таблица исполнений группового чертежа ГОСТ 2.113
    r.trTop = trTop;
    return r;
}

// Minimum height of the views under a column of tables and minimum width of the views beside the columns (W2-6).
constexpr double kMinViewRoom = 60.0;
constexpr double kMinViewsWidth = 100.0;

// Height a column of tables may take: the right column above the title block, less the views' room.
inline double tableColumnCapacity(const FrameAndTitle& f, const DrawingSettings& st) {
    return (f.frame.y1 - st.margin) - (f.trTop + st.margin) - kMinViewRoom;
}

inline SheetRegions computeRegions(const Sheet& sheet, const SheetDef& def, const DrawingSettings& st,
                            bool hasSecondary, const annotations::AnnotationStyle& style, double groupTable = 0.0,
                            double tables = 0.0, double tablesBandHeight = 0.0) {
    SheetRegions r;
    const FrameAndTitle ft = computeFrameAndTitleTop(sheet, def, st, style, groupTable);
    r.frame = ft.frame;
    r.title = ft.title;
    const double trTop = ft.trTop;
    const double m = st.margin;
    double topReserve = def.roughnessRemainder ? 25.0 : 0.0;
    // Таблица параметров венца ГОСТ 2.403 в правом верхнем углу: строки по 8 мм (оценка — до 14).
    if (def.gearTable) topReserve = std::max(topReserve, 8.0 * 14.0 + 5.0);
    // Таблицы гибов и отверстий (высоты известны до компоновки) стоят ниже таблицы венца.
    topReserve += tables;
    if (r.title.x0 - r.frame.x0 >= 150.0) {
        r.group = {r.frame.x0 + m, r.frame.y0 + m, r.title.x0 - m / 2.0, r.frame.y1 - m};
        r.secondary = {r.title.x0 + m / 2.0, trTop + m, r.frame.x1 - m, r.frame.y1 - m - topReserve};
        if (!hasSecondary) {
            // Без видов вне связи вся высота над основной надписью доступна группе справа.
            r.group.y1 = r.frame.y1 - m - topReserve;
        }
    } else {
        const Rect2 b{r.frame.x0 + m, trTop + m, r.frame.x1 - m, r.frame.y1 - m - topReserve};
        r.group = b;
        if (hasSecondary) {
            r.group.x1 = b.x0 + 0.6 * b.w();
            r.secondary = {r.group.x1 + m / 2.0, b.y0, b.x1, b.y1};
        }
    }
    // Several columns of tables: a band of the height of the tallest one is kept free over both areas.
    if (tablesBandHeight > 0.0) {
        const double limit = r.frame.y1 - m - tablesBandHeight;
        r.group.y1 = std::min(r.group.y1, limit);
        if (r.secondary.x1 > r.secondary.x0) r.secondary.y1 = std::min(r.secondary.y1, limit);
    }
    return r;
}

inline annotations::GroupTableOptions groupTableOptions(const TextMetrics* font) {
    annotations::GroupTableOptions o;
    o.font = font;
    return o;
}

struct PlacedGroup {
    ScaleRatio scale;
    std::map<std::string, Point2> anchors;
};


// Texts of the title block that free tables may refer to (W2-6).
struct TitleValues {
    std::string designation, name, material, mass, organization, developer;
};

// Rows of a free table transferred to a later sheet.
struct TableCarry {
    std::string id;
    annotations::FreeTableDef def;  // as written in the document (before the properties)
    int nextRow = 0;
    bool continued = false;  // a part of it has been drawn already
};

// Use of the columns of the tables of a sheet while it is computed.
struct TableColumns {
    std::vector<double> used{0.0};
    std::vector<double> width{0.0};
};

// Model-wide state of one DrawingDocument::update call, shared by the phases.
struct UpdateCtx {
    const ModelSnapshot& model;
    ViewCache& cache;
    UpdateReport& report;
    annotations::AnnotationStyle& style;
    const ModelBinding& binding;
    const std::vector<modeling::ThreadInfo>& threadInfos;
    const annotations::Specification* spec;
    std::map<std::pair<std::size_t, std::string>, std::string>& letters;
    std::size_t& sectionsComputed;
    std::size_t& sectionsCached;
    int sheetCount;
    // What the sheet element kinds (items/) need from the document itself.
    const DrawingSettings& settings;
    std::function<std::string(const std::string& sheet, const std::string& id)> groupLetter;
    std::function<TitleValues(const SheetDef&)> titleValues;
    std::map<std::size_t, std::vector<TableCarry>> tableCarry{};  // by sheet index
};

// State of the sheet being computed: what one phase leaves for the next ones.
struct SheetCtx {
    SheetCtx(SheetDef& sheetDef, std::size_t sheetIndex) : sd(sheetDef), si(sheetIndex) {}
    SheetDef& sd;
    std::size_t si;
    ComputedSheet cs;
    std::map<std::string, ViewFrame> frames;
    std::map<std::string, std::size_t> indexOf;
    std::map<std::string, AuxiliaryOrientation> auxiliary;
    std::map<std::string, std::shared_future<ViewResultPtr>> pending;
    std::map<std::string, std::shared_ptr<const SectionView>> sections;
    std::map<std::string, bool> cachedFlag;
    std::map<std::string, ProjectedView> projected;
    double tablesHeight = 0.0;
    TableColumns tableColumns;
    double groupTableRoom = 0.0;  // the table of configurations of a group drawing (first sheet)
    bool anyGroup = false;
    bool hasSecondary = false;
    SheetRegions reg;
    std::vector<const ViewDef*> group;
    PlacedGroup pg;
    std::vector<const ViewDef*> secondary;
    std::map<std::string, std::pair<double, ScaleRatio>> secScale;
    std::map<std::string, Point2> secAnchor;
    std::set<assembly_v2::DefinitionId> manualDefinitions;
    std::vector<std::pair<std::size_t, std::string>> arrangedManual;
    std::vector<assembly_v2::DefinitionId> edgePosition;
};

}  // namespace bendcore::drawing_v2::document
