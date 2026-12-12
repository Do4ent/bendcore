// Изображение резьбы по ГОСТ 2.311-68 по условной резьбе модели (docs/drawing/ANNOTATIONS.md,
// раздел «Резьба»).

#include <bendcore/drawing_v2/threads.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <numbers>
#include <optional>
#include <cmath>
#include <set>

namespace bendcore::drawing_v2::annotations {

using views::Vec3;
using views::ViewEdge;
using views::Visibility;

namespace {

Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

Vec3 toVec(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
Vec3 toVec(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }
Point2 add(Point2 a, Point2 b) { return {a.x + b.x, a.y + b.y}; }
Point2 sub(Point2 a, Point2 b) { return {a.x - b.x, a.y - b.y}; }
Point2 mul(double k, Point2 a) { return {k * a.x, k * a.y}; }
double norm(Point2 a) { return std::hypot(a.x, a.y); }
double dot2(Point2 a, Point2 b) { return a.x * b.x + a.y * b.y; }

// Одна и та же резьба (грань, расщеплённая на части, несёт одинаковые атрибуты).
bool sameThread(const modeling::ThreadSpec& a, const modeling::ThreadSpec& b) {
    const double tol = 1e-6 * std::max(1.0, a.nominal);
    return std::abs(a.nominal - b.nominal) <= tol && std::abs(a.pitch - b.pitch) <= tol &&
           std::abs(a.length - b.length) <= tol && a.entry.Distance(b.entry) <= tol &&
           a.direction.IsEqual(b.direction, 1e-9) && a.hand == b.hand && a.internal == b.internal &&
           std::abs(a.taper - b.taper) <= 1e-9;
}

// Глубина профиля резьбы (d − d1)/2: по справочнику ядра, иначе (d − d1 = 1,0825·P, ГОСТ 24705).
double threadHalfDepth(const modeling::ThreadSpec& t) {
    if (t.minor > 0.0 && t.minor < t.nominal) return (t.nominal - t.minor) / 2.0;
    return 1.0825 * t.pitch / 2.0;
}

// Диаметры линий резьбы у входа: major — наружный диаметр d, minor — внутренний d1. Внутренняя
// цилиндрическая резьба: d = номинал, стенка — отверстие под резьбу; коническая — линия d
// отстоит от стенки на глубину профиля. Наружная: стенка — наружный диаметр, линия d1 внутри на
// глубину профиля.
struct ThreadDiameters {
    double major = 0.0;
    double minor = 0.0;
    double thin() const { return thinIsMajor ? major : minor; }
    bool thinIsMajor = true;
};

ThreadDiameters threadDiameters(const modeling::ThreadSpec& t) {
    ThreadDiameters d;
    const double wall = t.drill > 0.0 ? t.drill : t.nominal;
    const double depth2 = 2.0 * threadHalfDepth(t);
    if (!t.internal) {
        d.thinIsMajor = false;
        d.major = wall;
        d.minor = wall - depth2;
    } else if (t.taper != 0.0) {
        d.minor = wall;
        d.major = wall + depth2;
    } else {
        d.major = t.nominal;
        d.minor = t.drill > 0.0 ? t.drill : t.nominal - depth2;
    }
    return d;
}

struct Group {
    modeling::ThreadSpec thread;
    std::string name;
    std::vector<std::uint32_t> faces;
};

// Прямой участок ребра вида: отрезок или ломаная на прямой (концы).
std::optional<LineSeg> straight(const views::Curve2& c) {
    if (const auto* l = std::get_if<LineSeg>(&c)) return *l;
    if (const auto* p = std::get_if<Polyline>(&c); p && p->points.size() >= 2 && !p->closed) {
        const Point2 a = p->points.front(), b = p->points.back();
        const double len = norm(sub(b, a));
        if (len < 1e-12) return std::nullopt;
        for (const Point2& q : p->points) {
            const Point2 d = sub(q, a);
            if (std::abs(d.x * (b.y - a.y) - d.y * (b.x - a.x)) / len > 1e-6 * std::max(1.0, len)) return std::nullopt;
        }
        return LineSeg{a, b};
    }
    return std::nullopt;
}

}  // namespace

std::string threadDesignationText(const modeling::ThreadSpec& spec, const std::string& toleranceField) {
    // Трубные и конические резьбы (G, Rc, R, K, MK): обозначение даёт справочник ядра (thread.designation),
    // метрический ряд ISO 261 собирается ниже.
    if (spec.standard != "ISO 261" && !spec.designation.empty()) {
        return toleranceField.empty() ? spec.designation : spec.designation + "-" + toleranceField;
    }
    std::string s = "M" + formatNumber(spec.nominal, 3);
    // Крупный шаг в обозначении не пишется (ГОСТ 8724, ISO 261): шаг сравнивается с таблицей.
    auto coarse = modeling::metricCoarse(spec.nominal);
    const bool fine = !coarse || std::abs(coarse.value().pitch - spec.pitch) > 1e-9;
    if (fine) s += "×" + formatNumber(spec.pitch, 3);
    if (spec.hand == modeling::ThreadHand::Left) s += "LH";
    if (!toleranceField.empty()) s += "-" + toleranceField;
    return s;
}

Result<std::vector<ThreadImage>> threadImages(const std::vector<modeling::ThreadInfo>& threads,
                                              const kernel::TopologyIndex& topo, const views::ProjectedView& view,
                                              const ThreadImageOptions& opt) {
    using R = Result<std::vector<ThreadImage>>;
    std::vector<Group> groups;
    for (const modeling::ThreadInfo& t : threads) {
        if (t.face >= topo.faces().size()) {
            return invalid("thread image: face index " + std::to_string(t.face) + " is outside the shape");
        }
        if (!(t.thread.nominal > 0) || !(t.thread.length > 0)) {
            return invalid("thread image: thread on '" + t.name + "' has no diameter or length");
        }
        auto g = std::find_if(groups.begin(), groups.end(), [&](const Group& x) { return sameThread(x.thread, t.thread); });
        if (g == groups.end()) {
            groups.push_back({t.thread, t.name, {static_cast<std::uint32_t>(t.face)}});
        } else {
            g->faces.push_back(static_cast<std::uint32_t>(t.face));
        }
    }

    const views::ViewFrame& frame = view.frame;
    std::vector<ThreadImage> out;
    try {
        for (const Group& g : groups) {
            const Vec3 dir = toVec(g.thread.direction);
            const Vec3 entry3 = toVec(g.thread.entry);
            const double c = dot(dir, frame.toward);
            ThreadImage img;
            img.faces = g.faces;
            img.name = g.name;
            img.thread = g.thread;
            img.entry = frame.project(entry3);
            const ThreadDiameters dia = threadDiameters(g.thread);
            img.external = !g.thread.internal;
            img.majorDiameter = dia.major;
            img.minorDiameter = dia.minor;
            img.taper = g.thread.taper;
            const double R = dia.thin() / 2.0;
            const double tol = 1e-6 * std::max(1.0, g.thread.nominal);
            // Диаметр линии (основной или тонкой) на расстоянии z от входа.
            auto radiusAt = [&](double r0, double z) { return std::max(0.0, r0 - g.thread.taper * z / 2.0); };

            // Рёбра граней резьбы и протяжённость стенки вдоль оси от входа.
            std::set<std::uint32_t> edges;
            double wallEnd = 0.0;
            struct EdgeCircle {
                std::uint32_t edge;
                double towardViewer;  // положение центра по направлению к наблюдателю
                double along;         // положение вдоль оси от входа
            };
            std::vector<EdgeCircle> circles;
            for (std::uint32_t f : g.faces) {
                const TopoDS_Face& face = topo.faces()[f].face;
                for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
                    auto e = topo.edgeIndex(ex.Current());
                    if (!e) continue;
                    edges.insert(*e);
                    const TopoDS_Edge& edge = TopoDS::Edge(ex.Current());
                    if (BRep_Tool::Degenerated(edge)) continue;
                    BRepAdaptor_Curve curve(edge);
                    if (curve.GetType() == GeomAbs_Circle) {
                        const Vec3 center = toVec(curve.Circle().Location());
                        circles.push_back({*e, dot(center, frame.toward), dot(center - entry3, dir)});
                    }
                }
                for (TopExp_Explorer ex(face, TopAbs_VERTEX); ex.More(); ex.Next()) {
                    const Vec3 p = toVec(BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())));
                    wallEnd = std::max(wallEnd, dot(p - entry3, dir));
                }
            }
            auto belongs = [&](const ViewEdge& e) {
                if (e.faceIndex && std::find(g.faces.begin(), g.faces.end(), *e.faceIndex) != g.faces.end()) return true;
                return e.edgeIndex && edges.count(*e.edgeIndex) > 0;
            };

            if (std::abs(c) <= opt.angularTolerance) {
                // Ось параллельна плоскости проекции.
                img.aspect = ThreadAspect::Side;
                const Point2 a2 = frame.project(dir);
                const double la = norm(a2);
                img.axis = {a2.x / la, a2.y / la};
                bool any = false, visible = false;
                for (const ViewEdge& e : view.edges) {
                    if (!belongs(e)) continue;
                    auto s = straight(e.curve);
                    if (!s) continue;
                    const Point2 d = sub(s->b, s->a);
                    const double len = norm(d);
                    if (len < tol) continue;
                    // Не вдоль оси (у конуса — не вдоль образующей: угол не больше полуугла конуса).
                    const double slope = std::abs(g.thread.taper) / 2.0;
                    if (std::abs(d.x * img.axis.y - d.y * img.axis.x) / len > slope / std::sqrt(1.0 + slope * slope) + 1e-6) continue;
                    any = true;
                    if (e.visibility == Visibility::Visible) visible = true;
                }
                if (!any) continue;  // стенка на виде не изображена
                img.visibility = visible ? Visibility::Visible : Visibility::Hidden;
                const Point2 n{-img.axis.y, img.axis.x};
                const Point2 end = add(img.entry, mul(g.thread.length, img.axis));
                const double R1 = radiusAt(R, g.thread.length);
                img.majorLines[0] = {add(img.entry, mul(R, n)), add(end, mul(R1, n))};
                img.majorLines[1] = {sub(img.entry, mul(R, n)), sub(end, mul(R1, n))};
                // Граница резьбы — если резьба кончается раньше стенки: внутренняя — до тонких
                // линий, наружная — до основных линий стенки (ГОСТ 2.311, пп. 2.2, 2.3).
                if (g.thread.length < wallEnd - tol) {
                    const double Rb = img.external ? radiusAt(dia.major / 2.0, g.thread.length) : R1;
                    img.boundary = LineSeg{add(end, mul(Rb, n)), sub(end, mul(Rb, n))};
                }
                out.push_back(std::move(img));
            } else if (std::abs(std::abs(c) - 1.0) <= opt.angularTolerance) {
                // Вид вдоль оси.
                img.aspect = ThreadAspect::End;
                if (circles.empty()) continue;
                const auto near = std::max_element(circles.begin(), circles.end(), [](const EdgeCircle& x, const EdgeCircle& y) {
                    return x.towardViewer < y.towardViewer;
                });
                // Окружности краёв стенки проецируются в одну; совпадающие участки HLR удаляет
                // (removeOverlaps), поэтому видимость — по любому изображению окружностей стенки.
                bool any = false, visible = false;
                for (const ViewEdge& e : view.edges) {
                    if (!e.edgeIndex) continue;
                    if (std::none_of(circles.begin(), circles.end(), [&](const EdgeCircle& x) { return x.edge == *e.edgeIndex; }))
                        continue;
                    any = true;
                    if (e.visibility == Visibility::Visible) visible = true;
                }
                if (!any) continue;
                // Резьба видна с ближнего к наблюдателю края стенки, только если доходит до него
                // (вход — всегда); глухое отверстие со стороны дна — край не виден вовсе.
                const bool reaches = near->along <= tol || g.thread.length >= near->along - tol;
                img.visibility = visible && reaches ? Visibility::Visible : Visibility::Hidden;
                img.majorArc = Arc{img.entry, R, opt.arcStartDeg, std::fmod(opt.arcStartDeg + opt.arcSweepDeg, 360.0)};
                out.push_back(std::move(img));
            } else {
                // Косой вид (аксонометрия ГОСТ 2.317): эллипс наружного диаметра у входа.
                img.aspect = ThreadAspect::Oblique;
                if (circles.empty()) continue;
                const auto entryEdge = std::min_element(circles.begin(), circles.end(), [](const EdgeCircle& x, const EdgeCircle& y) {
                    return std::abs(x.along) < std::abs(y.along);
                });
                const double along0 = entryEdge->along;
                bool any = false, visible = false;
                for (const ViewEdge& e : view.edges) {
                    if (!e.edgeIndex) continue;
                    const bool atEntry = std::any_of(circles.begin(), circles.end(), [&](const EdgeCircle& x) {
                        return x.edge == *e.edgeIndex && std::abs(x.along - along0) <= tol;
                    });
                    if (!atEntry) continue;
                    any = true;
                    if (e.visibility == Visibility::Visible) visible = true;
                }
                if (!any) continue;
                img.visibility = visible ? Visibility::Visible : Visibility::Hidden;
                // Ортонормированный базис плоскости окружности резьбы: u ⟂ dir, v = dir × u.
                const Vec3 seed = std::abs(dir.x) < 0.9 ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
                Vec3 u = seed - dot(seed, dir) * dir;
                u = (1.0 / std::sqrt(dot(u, u))) * u;
                const Vec3 v = cross(dir, u);
                // Проекция направления: разность проекций точек (project — проекция точки).
                const Point2 o0 = frame.project(Vec3{0, 0, 0});
                img.ellipseU = sub(frame.project(u), o0);
                img.ellipseV = sub(frame.project(v), o0);
                out.push_back(std::move(img));
            }
        }
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, std::string("thread image: OCCT: ") + f.what());
    }
    return out;
}

namespace {

// Участок отрезка a→b внутри окружности (c, R): параметры [t0, t1] ⊂ [0, 1].
std::optional<std::pair<double, double>> insideSpan(Point2 a, Point2 b, Point2 c, double R) {
    const Point2 d = sub(b, a), f = sub(a, c);
    const double A = d.x * d.x + d.y * d.y, B = 2 * (f.x * d.x + f.y * d.y), C = f.x * f.x + f.y * f.y - R * R;
    if (A < 1e-24) return std::nullopt;
    const double disc = B * B - 4 * A * C;
    if (disc <= 0) return std::nullopt;
    const double s = std::sqrt(disc);
    const double t0 = std::max(0.0, (-B - s) / (2 * A)), t1 = std::min(1.0, (-B + s) / (2 * A));
    if (t1 - t0 <= 1e-12) return std::nullopt;
    return std::pair{t0, t1};
}

// Ломаная, отсечённая окружностью: куски внутри (≥ 2 точек). Замкнутая ломаная (первая точка =
// последней), пересекающая окружность, даёт куски без разрыва в начальной точке.
std::vector<std::vector<Point2>> clipPolyline(const std::vector<Point2>& pts, Point2 c, double R) {
    std::vector<std::vector<Point2>> out;
    std::vector<Point2> cur;
    auto lerp = [](Point2 a, Point2 b, double t) { return Point2{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; };
    for (std::size_t i = 1; i < pts.size(); ++i) {
        auto span = insideSpan(pts[i - 1], pts[i], c, R);
        if (!span) {
            if (cur.size() >= 2) out.push_back(std::move(cur));
            cur.clear();
            continue;
        }
        const Point2 p0 = lerp(pts[i - 1], pts[i], span->first), p1 = lerp(pts[i - 1], pts[i], span->second);
        if (cur.empty() || span->first > 1e-12) {
            if (cur.size() >= 2) out.push_back(std::move(cur));
            cur = {p0};
        }
        cur.push_back(p1);
        if (span->second < 1.0 - 1e-12) {
            out.push_back(std::move(cur));
            cur.clear();
        }
    }
    if (cur.size() >= 2) out.push_back(std::move(cur));
    const bool closed = pts.size() > 2 && norm(sub(pts.front(), pts.back())) < 1e-12;
    if (closed && out.size() >= 2 && norm(sub(out.back().back(), out.front().front())) < 1e-12) {
        out.back().insert(out.back().end(), out.front().begin() + 1, out.front().end());
        out.erase(out.begin());
    }
    return out;
}

// Дуга (центр c, радиус r, от a0 на sweep градусов против ч. с.), отсечённая окружностью (cc, R):
// интервалы {начало, раствор} внутри окружности.
std::vector<std::pair<double, double>> clipArc(Point2 c, double r, double a0, double sweep, Point2 cc, double R) {
    const double dd = norm(sub(cc, c));
    if (dd + r <= R) return {{a0, sweep}};
    if (dd >= R + r || r >= dd + R) return {};
    // Точки окружности резьбы внутри — углы в пределах ±α от направления на центр ограничения.
    const double alpha =
        std::acos(std::clamp((dd * dd + r * r - R * R) / (2 * dd * r), -1.0, 1.0)) * 180.0 / std::numbers::pi;
    const double mid = std::atan2(cc.y - c.y, cc.x - c.x) * 180.0 / std::numbers::pi;
    std::vector<std::pair<double, double>> out;
    for (int k = -2; k <= 2; ++k) {
        const double lo = std::max(a0, mid - alpha + 360.0 * k), hi = std::min(a0 + sweep, mid + alpha + 360.0 * k);
        if (hi - lo > 1e-9) out.emplace_back(lo, hi - lo);
    }
    return out;
}

}  // namespace

double threadSheetRadius(const ThreadImage& image, double scale, double minThinGap) {
    const double major = image.majorDiameter > 0.0 ? image.majorDiameter : image.thread.nominal;
    const double minor = image.minorDiameter > 0.0 ? image.minorDiameter : image.thread.drill;
    if (image.external) {
        // Тонкая линия d1 внутри стенки: не ближе minThinGap к основной линии.
        return std::max(0.05, std::min(minor / 2.0 * scale, major / 2.0 * scale - minThinGap));
    }
    return std::max(major / 2.0 * scale, minor / 2.0 * scale + minThinGap);
}

Status renderThreads(Drawing& drawing, const views::SheetView& view, const std::vector<ThreadImage>& threads,
                     const views::RenderOptions& o, double minThinGap) {
    if (auto st = views::ensureViewLayers(drawing, o); !st) return st;
    if (!(view.scale > 0) || !std::isfinite(view.scale)) {
        return Status::failure(ErrorCode::InvalidInput, "render threads: scale must be positive");
    }
    if (!(minThinGap >= 0) || !std::isfinite(minThinGap)) {
        return Status::failure(ErrorCode::InvalidInput, "render threads: minThinGap must be >= 0");
    }
    for (const ThreadImage& t : threads) {
        const bool hidden = t.visibility == Visibility::Hidden;
        if (hidden && !o.hidden) continue;
        const LineType thin = hidden ? LineType::Dashed : LineType::SolidThin;
        const std::string& thinLayer = hidden ? o.hiddenLayer : o.thinLayer;
        const double r = threadSheetRadius(t, view.scale, minThinGap);
        const Point2 c = view.toSheet(t.entry);
        std::optional<std::pair<Point2, double>> clip;
        if (t.clip) clip = std::pair{view.toSheet(t.clip->center), t.clip->radius * view.scale};
        // Ломаная (closed — последняя точка совпадает с первой) с отсечением окружностью
        // выносного элемента.
        auto addPath = [&](const std::vector<Point2>& pts, bool closed, const std::string& layer, LineType lt) -> Status {
            if (!clip) {
                if (pts.size() == 2) return drawing.add(Entity{LineSeg{pts[0], pts[1]}, layer, lt});
                std::vector<Point2> p = pts;
                if (closed) p.pop_back();
                return drawing.add(Entity{Polyline{p, closed}, layer, lt});
            }
            for (const auto& piece : clipPolyline(pts, clip->first, clip->second)) {
                Status st = piece.size() == 2 ? drawing.add(Entity{LineSeg{piece[0], piece[1]}, layer, lt})
                                              : drawing.add(Entity{Polyline{piece, false}, layer, lt});
                if (!st) return st;
            }
            return okStatus();
        };
        if (t.aspect == ThreadAspect::Side) {
            const Point2 n{-t.axis.y, t.axis.x};
            const double len = t.thread.length * view.scale;
            const Point2 end = add(c, mul(len, t.axis));
            // Коническая резьба: линии параллельны образующей (радиус убывает на taper/2 на единицу длины).
            const double r1 = std::max(0.05, r - t.taper * len / 2.0);
            for (double side : {1.0, -1.0}) {
                if (auto st = addPath({add(c, mul(side * r, n)), add(end, mul(side * r1, n))}, false, thinLayer, thin); !st)
                    return st;
            }
            if (t.boundary) {
                // Граница: по ширине между концами, как в модели, в масштабе листа (внутренняя —
                // между тонкими линиями, наружная — между основными линиями стенки).
                const double rb = t.external ? std::max(0.05, (t.majorDiameter > 0.0 ? t.majorDiameter : t.thread.nominal) / 2.0 *
                                                                      view.scale - t.taper * len / 2.0)
                                             : r1;
                if (auto st = addPath({add(end, mul(rb, n)), sub(end, mul(rb, n))}, false, hidden ? o.hiddenLayer : o.visibleLayer,
                                      hidden ? LineType::Dashed : LineType::SolidThick);
                    !st)
                    return st;
            }
        } else if (t.aspect == ThreadAspect::End) {
            const Arc& a = t.majorArc;
            if (!clip) {
                if (auto st = drawing.add(Entity{Arc{c, r, a.startDeg, a.endDeg}, thinLayer, thin}); !st) return st;
            } else {
                double sweep = std::fmod(a.endDeg - a.startDeg, 360.0);
                if (sweep <= 0.0) sweep += 360.0;
                for (const auto& [s0, sw] : clipArc(c, r, a.startDeg, sweep, clip->first, clip->second)) {
                    if (auto st = drawing.add(Entity{Arc{c, r, s0, s0 + sw}, thinLayer, thin}); !st) return st;
                }
            }
        } else {
            constexpr int kSegments = 72;
            std::vector<Point2> pts;
            for (int i = 0; i <= kSegments; ++i) {
                const double a = 2.0 * std::numbers::pi * (i % kSegments) / kSegments;
                pts.push_back(add(c, mul(r, add(mul(std::cos(a), t.ellipseU), mul(std::sin(a), t.ellipseV)))));
            }
            if (auto st = addPath(pts, true, thinLayer, thin); !st) return st;
        }
    }
    return okStatus();
}

namespace {

// Обозначение выноской: наклонная линия со стрелкой на точке p линии резьбы (направление
// наружу — dir), полка с надписью. Полка уходит вправо при dir.x >= 0, иначе влево.
DimensionGeometry leaderGeometry(Point2 p, Point2 dir, double length, const std::string& text, const AnnotationStyle& style) {
    DimensionGeometry g;
    const double l = norm(dir);
    const Point2 u{dir.x / l, dir.y / l};
    const Point2 q = add(p, mul(length, u));
    const double w = estimateTextWidth(text, style.textHeight, style.font) + 2.0 * style.textGap;
    const double sx = u.x >= 0.0 ? 1.0 : -1.0;
    const Point2 shelfEnd{q.x + sx * w, q.y};
    g.dimensionLines.push_back(LineSeg{p, q});
    g.dimensionLines.push_back(LineSeg{q, shelfEnd});
    g.arrows.push_back(arrowHead(p, mul(-1.0, u), style.arrowLength, style.arrowAngleDeg));
    DimensionLabel lab;
    lab.text = text;
    lab.height = style.textHeight;
    lab.position = {sx > 0 ? q.x + style.textGap : q.x - style.textGap, q.y + style.textGap};
    lab.hAlign = sx > 0 ? HAlign::Left : HAlign::Right;
    g.labels.push_back(lab);
    return g;
}

}  // namespace

Result<DimensionResult> threadDimension(const ThreadImage& image, const views::SheetView& view,
                                        const ThreadDimensionDef& def, const AnnotationStyle& style) {
    if (!(view.scale > 0) || !std::isfinite(view.scale)) return invalid("thread dimension: view scale must be positive");
    if (image.aspect == ThreadAspect::Oblique)
        return Result<DimensionResult>::failure(ErrorCode::Unsupported,
                                                "thread dimension: not drawn on an axonometric view (GOST 2.317)");
    if (def.leader && !(def.leaderLength > 0.0 && std::isfinite(def.leaderLength)))
        return invalid("thread dimension: leader length must be positive");
    DimensionResult res;
    res.state = DimensionState::Ok;
    res.text = threadDesignationText(image.thread, def.toleranceField);
    const double major = image.majorDiameter > 0.0 ? image.majorDiameter : image.thread.nominal;
    res.value = major;
    if (image.aspect == ThreadAspect::Side) {
        const double r = threadSheetRadius(image, view.scale);
        const Point2 c = view.toSheet(image.entry), n{-image.axis.y, image.axis.x};
        if (def.leader) {
            // Выноска — от середины линии резьбы (тонкой, на длине резьбы), наружу от оси.
            const Point2 a = view.toSheet(image.majorLines[0].a), b = view.toSheet(image.majorLines[0].b);
            const Point2 mid{(a.x + b.x) / 2.0, (a.y + b.y) / 2.0};
            const Point2 side = dot2(sub(a, c), n) >= 0.0 ? n : mul(-1.0, n);
            const double ang = def.leaderAngleDeg * std::numbers::pi / 180.0;
            // Наклон от нормали к линии на leaderAngle: к оси резьбы по направлению от входа.
            const Point2 dir = add(mul(std::cos(ang), side), mul(std::sin(ang), image.axis));
            res.geometry = leaderGeometry(mid, dir, def.leaderLength, res.text, style);
            return res;
        }
        // Выносные линии — от линий d, как они выведены на лист (renderThreads, зазор 0,8 мм);
        // наружная резьба — от основных линий стенки (наружный диаметр d).
        const double rd = image.external ? major / 2.0 * view.scale : r;
        const Point2 a2 = add(c, mul(rd, n)), b2 = sub(c, mul(rd, n));
        // Размерная линия — со стороны входа, против направления резьбы (вне материала).
        const Point2 side = mul(-1.0, image.axis);
        res.geometry = labelledLinearGeometry(a2, b2, side, def.offset, res.text, def.textShift, style);
    } else {
        const Point2 c = view.toSheet(image.majorArc.center);
        if (def.leader) {
            const double ang = def.leaderAngleDeg * std::numbers::pi / 180.0;
            const Point2 dir{std::cos(ang), std::sin(ang)};
            const double r = threadSheetRadius(image, view.scale);
            res.geometry = leaderGeometry(add(c, mul(r, dir)), dir, def.leaderLength, res.text, style);
            return res;
        }
        // Размер диаметра через центр: стрелки на дуге 3/4 (наружная резьба — на дуге d1; значение — d).
        res.geometry = labelledDiameterGeometry(c, threadSheetRadius(image, view.scale), def.leaderAngleDeg, res.text, style);
    }
    return res;
}

}  // namespace bendcore::drawing_v2::annotations
