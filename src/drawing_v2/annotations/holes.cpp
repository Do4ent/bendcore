// Таблица отверстий: распознавание отверстий по геометрии граней, описание, типоразмеры,
// метки на виде (docs/drawing/SHEET_METAL_VIEWS.md, «Таблица отверстий»).

#include <bendcore/drawing_v2/holes.hpp>

#include <bendcore/drawing_v2/annotation_style.hpp>
#include <bendcore/drawing_v2/threads.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Ax1.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <numbers>
#include <set>

namespace bendcore::drawing_v2::annotations {

using views::Vec3;

const char* toString(HoleMarking m) noexcept { return m == HoleMarking::ByType ? "byType" : "perHole"; }

namespace {

Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

Vec3 toVec(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
Vec3 toVec(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }

struct Seg {
    enum Kind { Cylinder, Cone, Plane } kind = Cylinder;
    std::uint32_t face = 0;
    double z0 = 0.0, z1 = 0.0;    // глубина вдоль оси от входа
    double r0 = 0.0, r1 = 0.0;    // радиусы на z0 и z1 (плоскость — внешний радиус в r1, внутренний в r0)
};

struct Axis {
    gp_Pnt origin;  // центр входной окружности
    gp_Dir dir;     // в материал
};

double radialOf(const Axis& a, const gp_Pnt& p) {
    const gp_Vec v(a.origin, p);
    const double along = v.Dot(gp_Vec(a.dir));
    return (v - gp_Vec(a.dir) * along).Magnitude();
}
double depthOf(const Axis& a, const gp_Pnt& p) { return gp_Vec(a.origin, p).Dot(gp_Vec(a.dir)); }

// Нормаль грани наружу от материала (с учётом ориентации) в середине параметрической области.
std::optional<std::pair<gp_Dir, gp_Pnt>> faceNormal(const TopoDS_Face& face) {
    BRepAdaptor_Surface s(face, false);
    double u0, u1, v0, v1;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    BRepLProp_SLProps props(s, 0.5 * (u0 + u1), 0.5 * (v0 + v1), 1, 1e-9);
    if (!props.IsNormalDefined()) return std::nullopt;
    gp_Dir n = props.Normal();
    if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
    return std::pair{n, props.Value()};
}

std::string num(double v, int decimals) { return formatNumber(v, decimals); }

struct Tracer {
    const kernel::TopologyIndex& topo;
    std::vector<std::vector<std::uint32_t>> edgeFaces;
    double tol;
    explicit Tracer(const kernel::TopologyIndex& t, double angTol) : topo(t), edgeFaces(t.edges().size()), tol(angTol) {
        for (std::uint32_t f = 0; f < topo.faces().size(); ++f)
            for (TopExp_Explorer ex(topo.faces()[f].face, TopAbs_EDGE); ex.More(); ex.Next())
                if (auto e = topo.edgeIndex(ex.Current())) {
                    auto& v = edgeFaces[*e];
                    if (std::find(v.begin(), v.end(), f) == v.end()) v.push_back(f);
                }
    }

    bool onAxis(const Axis& a, const gp_Pnt& p, double scale) const { return radialOf(a, p) <= 1e-6 * std::max(1.0, scale); }

    // Участок стенки отверстия, если грань соосна оси и вогнутая (материал снаружи отверстия).
    std::optional<Seg> segmentOf(const Axis& ax, std::uint32_t fi) const {
        const TopoDS_Face& face = topo.faces()[fi].face;
        BRepAdaptor_Surface s(face, false);
        Seg seg;
        seg.face = fi;
        const GeomAbs_SurfaceType type = s.GetType();
        auto nrm = faceNormal(face);
        if (!nrm) return std::nullopt;
        if (type == GeomAbs_Cylinder || type == GeomAbs_Cone) {
            const gp_Ax1 axis = type == GeomAbs_Cylinder ? s.Cylinder().Axis() : s.Cone().Axis();
            if (std::abs(axis.Direction().Dot(ax.dir)) < 1.0 - 1e-9) return std::nullopt;
            if (!onAxis(ax, axis.Location(), 1.0)) return std::nullopt;
            seg.kind = type == GeomAbs_Cylinder ? Seg::Cylinder : Seg::Cone;
            // Вогнутая стенка: нормаль наружу от материала направлена к оси.
            const gp_Vec radial = gp_Vec(ax.origin, nrm->second) - gp_Vec(ax.dir) * depthOf(ax, nrm->second);
            if (gp_Vec(nrm->first).Dot(radial) >= 0.0) return std::nullopt;
            double zLo = 1e300, zHi = -1e300, rLo = 0.0, rHi = 0.0;
            for (TopExp_Explorer vx(face, TopAbs_VERTEX); vx.More(); vx.Next()) {
                const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(vx.Current()));
                const double z = depthOf(ax, p), r = radialOf(ax, p);
                if (z < zLo) { zLo = z; rLo = r; }
                if (z > zHi) { zHi = z; rHi = r; }
            }
            if (!(zHi - zLo > 1e-9)) return std::nullopt;
            seg.z0 = zLo; seg.z1 = zHi; seg.r0 = rLo; seg.r1 = rHi;
            return seg;
        }
        if (type == GeomAbs_Plane) {
            if (std::abs(s.Plane().Axis().Direction().Dot(ax.dir)) < 1.0 - 1e-9) return std::nullopt;
            // Дно или ступень смотрит в сторону входа: нормаль наружу — против оси.
            if (nrm->first.Dot(ax.dir) >= 0.0) return std::nullopt;
            double rMin = 1e300, rMax = 0.0;
            int circles = 0;
            for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
                const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
                if (BRep_Tool::Degenerated(e)) continue;
                BRepAdaptor_Curve c(e);
                if (c.GetType() != GeomAbs_Circle) return std::nullopt;
                const gp_Circ ci = c.Circle();
                if (std::abs(ci.Axis().Direction().Dot(ax.dir)) < 1.0 - 1e-9 || !onAxis(ax, ci.Location(), ci.Radius())) return std::nullopt;
                rMin = std::min(rMin, ci.Radius());
                rMax = std::max(rMax, ci.Radius());
                ++circles;
            }
            if (circles == 0) return std::nullopt;
            seg.kind = Seg::Plane;
            seg.z0 = seg.z1 = depthOf(ax, BRep_Tool::Pnt(TopoDS::Vertex(TopExp_Explorer(face, TopAbs_VERTEX).Current())));
            seg.r0 = rMax - rMin < 1e-9 ? 0.0 : rMin;  // диск (одна окружность) — внутренний радиус 0
            seg.r1 = rMax;
            return seg;
        }
        return std::nullopt;
    }
};

std::string describe(const HoleInfo& h, const HoleRecognitionOptions& o) {
    const int dec = o.decimals;
    std::string s;
    if (h.thread) {
        const modeling::ThreadSpec& t = *h.thread;
        // Поле допуска — только у внутренней метрической резьбы (ГОСТ 16093); прочие — без поля.
        const std::string tol = t.standard == "ISO 261" && t.internal ? o.threadTolerance : "";
        s = threadDesignationText(t, tol);
        const bool full = h.through && t.length >= h.depth - 1e-6;
        if (full) {
            s += " сквозное";
        } else {
            s += ", резьба " + num(t.length, dec);
            s += h.through ? ", сквозное" : ", глуб. " + num(h.depth, dec);
        }
    } else if (h.conical) {
        const HoleSegment& g = h.steps.front();
        s = "конич. ⌀" + num(g.d0, dec) + "→⌀" + num(g.d1, dec);
        s += h.through ? " сквозное" : " глуб. " + num(h.depth, dec);
    } else if (h.steps.size() > 1) {
        s = "ступ.";
        for (std::size_t i = 0; i < h.steps.size(); ++i)
            s += std::string(i ? ", " : " ") + "⌀" + num(h.steps[i].d0, dec) + "×" + num(h.steps[i].z1 - h.steps[i].z0, dec);
        if (h.through) s += " сквозное";
    } else {
        s = "⌀" + num(h.diameter, dec);
        s += h.through ? " сквозное" : " глуб. " + num(h.depth, dec);
    }
    if (h.head == HoleHead::Counterbore) s += ", цековка ⌀" + num(h.headDiameter, dec) + " глуб. " + num(h.headDepth, dec);
    if (h.head == HoleHead::Countersink) s += ", зенковка ⌀" + num(h.headDiameter, dec) + "×" + num(h.headAngleDeg, 0) + "°";
    return s;
}

}  // namespace

Result<HoleRecognition> recognizeHoles(const kernel::TopologyIndex& topo, const std::vector<modeling::ThreadInfo>& threads,
                                       const views::ViewFrame& frame, const HoleRecognitionOptions& opt) {
    using R = Result<HoleRecognition>;
    HoleRecognition out;
    try {
        const Tracer tr(topo, opt.angularTolerance);
        std::vector<std::uint32_t> entries;
        auto planar = [&](std::uint32_t f) -> std::optional<gp_Dir> {
            const TopoDS_Face& face = topo.faces()[f].face;
            BRepAdaptor_Surface s(face, false);
            if (s.GetType() != GeomAbs_Plane) return std::nullopt;
            gp_Dir n = s.Plane().Axis().Direction();
            if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
            return n;
        };
        if (opt.face) {
            if (*opt.face >= topo.faces().size()) return invalid("hole table: face index " + std::to_string(*opt.face) + " is outside the shape");
            if (!planar(*opt.face)) return invalid("hole table: the face is not planar");
            entries.push_back(*opt.face);
        } else {
            for (std::uint32_t f = 0; f < topo.faces().size(); ++f) {
                auto n = planar(f);
                if (!n) continue;
                if (views::dot(toVec(*n), frame.toward) >= 1.0 - 1e-9) entries.push_back(f);
            }
        }
        for (std::uint32_t fi : entries) {
            const TopoDS_Face& face = topo.faces()[fi].face;
            const gp_Dir n = *planar(fi);
            const TopoDS_Wire outer = BRepTools::OuterWire(face);
            bool any = false;
            for (TopExp_Explorer wx(face, TopAbs_WIRE); wx.More(); wx.Next()) {
                const TopoDS_Wire& w = TopoDS::Wire(wx.Current());
                if (w.IsSame(outer)) continue;
                // Контур — одна окружность (возможно, из нескольких дуг) с осью по нормали грани.
                bool circle = true;
                gp_Pnt center;
                double radius = 0.0, sweep = 0.0;
                bool first = true;
                std::vector<std::uint32_t> wireEdges;
                for (TopExp_Explorer ex(w, TopAbs_EDGE); ex.More(); ex.Next()) {
                    const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
                    BRepAdaptor_Curve c(e);
                    if (c.GetType() != GeomAbs_Circle) { circle = false; break; }
                    const gp_Circ ci = c.Circle();
                    if (std::abs(ci.Axis().Direction().Dot(n)) < 1.0 - 1e-9) { circle = false; break; }
                    if (first) { center = ci.Location(); radius = ci.Radius(); first = false; }
                    else if (center.Distance(ci.Location()) > 1e-7 * std::max(1.0, radius) || std::abs(radius - ci.Radius()) > 1e-7 * std::max(1.0, radius)) { circle = false; break; }
                    sweep += std::abs(c.LastParameter() - c.FirstParameter());
                    if (auto ei = topo.edgeIndex(e)) wireEdges.push_back(*ei);
                }
                if (!circle || first || std::abs(sweep - 2.0 * std::numbers::pi) > 1e-6) { ++out.skipped; continue; }

                const Axis ax{center, gp_Dir(-n.X(), -n.Y(), -n.Z())};
                // Поиск стенок: от граней, смежных с окружностью, по соосным вогнутым граням.
                std::set<std::uint32_t> seen{fi};
                std::deque<std::uint32_t> queue;
                std::vector<Seg> segs;
                auto push = [&](std::uint32_t g) {
                    if (seen.count(g)) return;
                    seen.insert(g);
                    if (auto s = tr.segmentOf(ax, g)) {
                        segs.push_back(*s);
                        queue.push_back(g);
                    }
                };
                for (std::uint32_t e : wireEdges)
                    for (std::uint32_t g : tr.edgeFaces[e]) push(g);
                while (!queue.empty()) {
                    const std::uint32_t g = queue.front();
                    queue.pop_front();
                    for (TopExp_Explorer ex(topo.faces()[g].face, TopAbs_EDGE); ex.More(); ex.Next())
                        if (auto e = topo.edgeIndex(ex.Current()))
                            for (std::uint32_t h : tr.edgeFaces[*e]) push(h);
                }
                if (segs.empty()) { ++out.skipped; continue; }

                HoleInfo h;
                h.entryFace = fi;
                h.center = toVec(center);
                h.axis = toVec(ax.dir);
                h.position = frame.project(h.center);
                std::vector<Seg> walls, planes;
                for (const Seg& s : segs) (s.kind == Seg::Plane ? planes : walls).push_back(s);
                for (const Seg& s : segs) h.faces.push_back(s.face);
                std::sort(h.faces.begin(), h.faces.end());
                std::sort(walls.begin(), walls.end(), [](const Seg& a, const Seg& b) { return a.z0 < b.z0 || (a.z0 == b.z0 && a.z1 < b.z1); });
                if (walls.empty()) { ++out.skipped; continue; }
                // Дно: конус сверла до вершины или плоский диск.
                bool blind = false;
                if (walls.back().kind == Seg::Cone && walls.back().r1 < 1e-6 && walls.back().r0 > 1e-6) {
                    const Seg& tip = walls.back();
                    h.drillPoint = true;
                    h.drillAngleDeg = 2.0 * std::atan2(tip.r0, tip.z1 - tip.z0) * 180.0 / std::numbers::pi;
                    walls.pop_back();
                    blind = true;
                }
                for (const Seg& p : planes)
                    if (p.r0 == 0.0) blind = true;
                h.through = !blind;
                if (walls.empty()) { ++out.skipped; continue; }
                std::size_t idx = 0;
                if (walls.size() >= 2 && walls[0].kind == Seg::Cone && walls[0].z0 <= 1e-6 && walls[0].r0 > walls[0].r1 + 1e-9 &&
                    walls[1].kind == Seg::Cylinder) {
                    h.head = HoleHead::Countersink;
                    h.headDiameter = 2.0 * walls[0].r0;
                    h.headDepth = walls[0].z1 - walls[0].z0;
                    h.headAngleDeg = 2.0 * std::atan2(walls[0].r0 - walls[0].r1, h.headDepth) * 180.0 / std::numbers::pi;
                    idx = 1;
                } else if (walls.size() >= 2 && walls[0].kind == Seg::Cylinder && walls[1].kind == Seg::Cylinder && walls[0].z0 <= 1e-6 &&
                           walls[0].r0 > walls[1].r0 + 1e-9 && std::abs(walls[0].z1 - walls[1].z0) <= 1e-6) {
                    h.head = HoleHead::Counterbore;
                    h.headDiameter = 2.0 * walls[0].r0;
                    h.headDepth = walls[0].z1;
                    idx = 1;
                }
                const std::vector<Seg> rest(walls.begin() + long(idx), walls.end());
                h.depth = rest.back().z1;
                if (rest.size() == 1 && rest[0].kind == Seg::Cylinder) {
                    h.diameter = 2.0 * rest[0].r0;
                } else if (rest.size() == 1) {
                    h.conical = true;
                    h.diameter = 2.0 * rest[0].r0;
                    h.steps.push_back({rest[0].z0, rest[0].z1, 2.0 * rest[0].r0, 2.0 * rest[0].r1});
                } else {
                    double dMin = 1e300;
                    for (const Seg& s : rest) {
                        h.steps.push_back({s.z0, s.z1, 2.0 * s.r0, 2.0 * s.r1});
                        dMin = std::min(dMin, 2.0 * std::min(s.r0, s.r1));
                    }
                    h.diameter = dMin;
                }
                for (const modeling::ThreadInfo& t : threads) {
                    if (std::find(h.faces.begin(), h.faces.end(), std::uint32_t(t.face)) != h.faces.end()) {
                        h.thread = t.thread;
                        break;
                    }
                }
                h.description = describe(h, opt);
                out.holes.push_back(std::move(h));
                any = true;
            }
            if (any) out.entryFaces.push_back(fi);
        }
        // Дно цековки и ступени — плоские грани, обращённые к наблюдателю, с круглым контуром: это
        // части другого отверстия, а не отдельные отверстия. Убираются отверстия, чья грань входа
        // входит в грани другого отверстия.
        if (!opt.face) {
            std::set<std::uint32_t> inner;
            for (const HoleInfo& h : out.holes) inner.insert(h.faces.begin(), h.faces.end());
            std::vector<HoleInfo> kept;
            for (HoleInfo& h : out.holes)
                if (!inner.count(h.entryFace)) kept.push_back(std::move(h));
            out.holes = std::move(kept);
            std::set<std::uint32_t> used;
            for (const HoleInfo& h : out.holes) used.insert(h.entryFace);
            std::vector<std::uint32_t> ef;
            for (std::uint32_t f : out.entryFaces)
                if (used.count(f)) ef.push_back(f);
            out.entryFaces = std::move(ef);
        }
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, std::string("hole table: OCCT: ") + f.what());
    }
    return out;
}

Point2 defaultHoleOrigin(const HoleRecognition& rec, const kernel::TopologyIndex& topo, const views::ViewFrame& frame) {
    double x = 1e300, y = 1e300;
    for (std::uint32_t f : rec.entryFaces) {
        // Рёбра дискретизируются: у окружности единственная вершина лежит на шве, а не на габарите.
        for (TopExp_Explorer ex(topo.faces()[f].face, TopAbs_EDGE); ex.More(); ex.Next()) {
            BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
            const double a = c.FirstParameter(), b = c.LastParameter();
            constexpr int kSamples = 96;
            for (int i = 0; i <= kSamples; ++i) {
                const Point2 p = frame.project(toVec(c.Value(a + (b - a) * i / kSamples)));
                x = std::min(x, p.x);
                y = std::min(y, p.y);
            }
        }
    }
    if (x > 1e299) return {0.0, 0.0};
    return {x, y};
}

namespace {

// A…Z, AA…
std::string letterOf(std::size_t i) {
    std::string s;
    std::size_t n = i;
    for (;;) {
        s.insert(s.begin(), char('A' + n % 26));
        if (n < 26) break;
        n = n / 26 - 1;
    }
    return s;
}

}  // namespace

Result<HoleTable> buildHoleTable(const HoleRecognition& rec, HoleMarking marking, Point2 origin, int decimals) {
    using R = Result<HoleTable>;
    if (rec.holes.empty()) return R::failure(ErrorCode::InvalidInput, "hole table: no holes on the face");
    HoleTable t;
    t.origin = origin;
    t.marking = marking;
    // Порядок обхода: по x, затем по y от базы.
    std::vector<std::size_t> order(rec.holes.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    auto coord = [&](std::size_t i) { return Point2{rec.holes[i].position.x - origin.x, rec.holes[i].position.y - origin.y}; };
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const Point2 pa = coord(a), pb = coord(b);
        if (std::abs(pa.x - pb.x) > 1e-6) return pa.x < pb.x;
        return pa.y < pb.y - 1e-6;
    });
    // Типоразмеры по описанию в порядке первой встречи.
    std::map<std::string, std::size_t> typeIndex;
    std::vector<std::size_t> typeOfHole(rec.holes.size());
    for (std::size_t i : order) {
        auto it = typeIndex.find(rec.holes[i].description);
        if (it == typeIndex.end()) {
            it = typeIndex.emplace(rec.holes[i].description, t.typeMarks.size()).first;
            t.typeMarks.push_back(letterOf(t.typeMarks.size()));
            t.typeDescriptions.push_back(rec.holes[i].description);
            t.typeCounts.push_back(0);
        }
        typeOfHole[i] = it->second;
        ++t.typeCounts[it->second];
    }
    // Строки: по типоразмерам, внутри — по координатам.
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return typeOfHole[a] < typeOfHole[b]; });
    std::vector<std::size_t> within(t.typeMarks.size(), 0);
    for (std::size_t i : order) {
        const std::size_t ty = typeOfHole[i];
        t.holes.push_back(rec.holes[i]);
        t.typeOf.push_back(ty);
        t.marks.push_back(marking == HoleMarking::ByType ? t.typeMarks[ty] : t.typeMarks[ty] + std::to_string(++within[ty]));
    }
    TableSpec& s = t.spec;
    s.caption = "Таблица отверстий";
    if (marking == HoleMarking::PerHole) {
        s.header = {"Обозн.", "X, мм", "Y, мм", "Описание", "Кол."};
        s.align = {HAlign::Center, HAlign::Center, HAlign::Center, HAlign::Left, HAlign::Center};
        std::size_t prev = std::size_t(-1);
        for (std::size_t r = 0; r < t.holes.size(); ++r) {
            const std::size_t ty = t.typeOf[r];
            // Координаты центра от базы — по положению на виде (ЕСКД: десятичная запятая).
            const Point2 p{t.holes[r].position.x - origin.x, t.holes[r].position.y - origin.y};
            HoleTableRowData row;
            row.mark = t.marks[r];
            row.type = ty;
            row.hole = r;
            row.x = p.x;
            row.y = p.y;
            row.description = t.holes[r].description;
            row.count = t.typeCounts[ty];
            t.rows.push_back(row);
            const bool firstOfType = ty != prev;
            if (firstOfType && r > 0) s.groupStarts.push_back(r);
            s.rows.push_back({row.mark, formatNumber(p.x, decimals), formatNumber(p.y, decimals), row.description,
                              firstOfType ? std::to_string(row.count) : ""});
            prev = ty;
        }
    } else {
        s.header = {"Обозн.", "Описание", "Кол."};
        s.align = {HAlign::Center, HAlign::Left, HAlign::Center};
        for (std::size_t ty = 0; ty < t.typeMarks.size(); ++ty) {
            HoleTableRowData row;
            row.mark = t.typeMarks[ty];
            row.type = ty;
            row.description = t.typeDescriptions[ty];
            row.count = t.typeCounts[ty];
            const auto first = std::find(t.typeOf.begin(), t.typeOf.end(), ty);
            row.hole = std::size_t(first - t.typeOf.begin());
            t.rows.push_back(row);
            s.rows.push_back({row.mark, row.description, std::to_string(row.count)});
        }
    }
    return t;
}

Result<std::vector<Point2>> renderHoleMarks(Drawing& drawing, const views::SheetView& view, const HoleTable& table,
                                            const views::RenderOptions& o, const TextMetrics* font) {
    using R = Result<std::vector<Point2>>;
    if (auto st = views::ensureViewLayers(drawing, o); !st) return st.error();
    if (!(view.scale > 0) || !std::isfinite(view.scale)) return R::failure(ErrorCode::InvalidInput, "hole marks: scale must be positive");
    constexpr double kHeight = 3.5, kLeader = 5.0;
    std::vector<Point2> out;
    const double c45 = std::cos(std::numbers::pi / 4);
    for (std::size_t i = 0; i < table.holes.size(); ++i) {
        const HoleInfo& h = table.holes[i];
        // A hole in a removed part of a broken or cropped view has no mark on the view (the table lists every hole of the model).
        if (view.cut() && view.hidden(h.position)) continue;
        const Point2 c = view.toSheet(h.position);
        const double r = std::max(h.head != HoleHead::None ? h.headDiameter : h.diameter, h.diameter) / 2.0 * view.scale;
        // Выноска от окружности под 45° вправо-вверх, надпись над горизонтальной полкой.
        const Point2 p{c.x + c45 * r, c.y + c45 * r};
        const Point2 q{p.x + c45 * kLeader, p.y + c45 * kLeader};
        const std::string& text = table.marks[i];
        const double w = estimateTextWidth(text, kHeight, font) + 2.0;
        const Point2 end{q.x + w, q.y};
        if (auto st = drawing.add(Entity{LineSeg{p, q}, o.thinLayer, LineType::SolidThin}); !st) return st.error();
        if (auto st = drawing.add(Entity{LineSeg{q, end}, o.thinLayer, LineType::SolidThin}); !st) return st.error();
        Text t;
        t.utf8 = text;
        t.height = kHeight;
        t.hAlign = HAlign::Center;
        t.vAlign = VAlign::Baseline;
        t.position = {q.x + w / 2.0, q.y + 1.0};
        if (auto st = drawing.add(Entity{t, o.symbolLayer, LineType::SolidThin}); !st) return st.error();
        out.push_back(t.position);
    }
    return out;
}

std::vector<SimplifiedHoleNote> simplifiedHoleNotes(const HoleRecognition& rec) {
    std::vector<SimplifiedHoleNote> out;
    std::vector<std::string> keys;
    for (std::size_t i = 0; i < rec.holes.size(); ++i) {
        const std::string& d = rec.holes[i].description;
        std::size_t g = 0;
        while (g < keys.size() && keys[g] != d) ++g;
        if (g == keys.size()) {
            keys.push_back(d);
            out.emplace_back();
        }
        out[g].holes.push_back(i);
        out[g].count = out[g].holes.size();
    }
    for (std::size_t g = 0; g < out.size(); ++g) {
        // Сквозное отверстие в обозначении без слова: по ГОСТ 2.318 глубину указывают только у глухих.
        std::string d = keys[g];
        for (const char* tail : {", сквозное", " сквозное"}) {
            const std::string t = tail;
            if (d.size() > t.size() && d.compare(d.size() - t.size(), t.size(), t) == 0) {
                d.erase(d.size() - t.size());
                break;
            }
        }
        out[g].text = out[g].count > 1 ? std::to_string(out[g].count) + " отв. " + d : d;
    }
    return out;
}

Result<std::vector<Point2>> renderSimplifiedHoleNotes(Drawing& drawing, const views::SheetView& view,
                                                      const HoleRecognition& rec, const views::RenderOptions& o,
                                                      const TextMetrics* font) {
    using R = Result<std::vector<Point2>>;
    if (auto st = views::ensureViewLayers(drawing, o); !st) return st.error();
    if (!(view.scale > 0) || !std::isfinite(view.scale)) return R::failure(ErrorCode::InvalidInput, "hole notes: scale must be positive");
    constexpr double kHeight = 3.5, kLeader = 6.0;
    std::vector<Point2> out;
    const double c45 = std::cos(std::numbers::pi / 4);
    for (const SimplifiedHoleNote& note : simplifiedHoleNotes(rec)) {
        // The count is that of the model; the leader goes to a hole of the group that is drawn (no note when none is).
        const auto shown = std::find_if(note.holes.begin(), note.holes.end(), [&](std::size_t i) { return !view.cut() || !view.hidden(rec.holes[i].position); });
        if (shown == note.holes.end()) continue;
        const HoleInfo& h = rec.holes[*shown];
        const Point2 c = view.toSheet(h.position);
        const double r = std::max(h.head != HoleHead::None ? h.headDiameter : h.diameter, h.diameter) / 2.0 * view.scale;
        const Point2 p{c.x + c45 * r, c.y + c45 * r};
        const Point2 q{p.x + c45 * kLeader, p.y + c45 * kLeader};
        const double w = estimateTextWidth(note.text, kHeight, font) + 2.0;
        const Point2 end{q.x + w, q.y};
        if (auto st = drawing.add(Entity{LineSeg{p, q}, o.thinLayer, LineType::SolidThin}); !st) return st.error();
        if (auto st = drawing.add(Entity{LineSeg{q, end}, o.thinLayer, LineType::SolidThin}); !st) return st.error();
        Text t;
        t.utf8 = note.text;
        t.height = kHeight;
        t.hAlign = HAlign::Center;
        t.vAlign = VAlign::Baseline;
        t.position = {q.x + w / 2.0, q.y + 1.0};
        if (auto st = drawing.add(Entity{t, o.symbolLayer, LineType::SolidThin}); !st) return st.error();
        out.push_back(t.position);
    }
    return out;
}

}  // namespace bendcore::drawing_v2::annotations
