// Outline and conventional images of fasteners (GOST 2.315-68, GOST 2.311-68): see
// include/bendcore/drawing_v2/drawing_fasteners.hpp and docs/drawing/ANNOTATIONS.md.

#include <bendcore/drawing_v2/drawing_fasteners.hpp>

#include <bendcore/modeling/part_document.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::drawing_v2::annotations {

namespace {

constexpr double kPi = 3.14159265358979323846;

Point2 add(Point2 a, Point2 b) { return {a.x + b.x, a.y + b.y}; }
Point2 mul(double k, Point2 a) { return {k * a.x, k * a.y}; }

// Local frame of an image on the sheet: s along the axis, t across it; all in mm of the model, scaled.
struct Frame {
    Point2 c, u, w;
    double k;
    Point2 at(double s, double t) const { return add(c, add(mul(s * k, u), mul(t * k, w))); }
};

struct Builder {
    std::vector<SymbolLine> out;
    const views::RenderOptions& o;
    void seg(Point2 a, Point2 b, LineType lt, const std::string& layer) { out.push_back({LineSeg{a, b}, lt, layer}); }
    void thick(Point2 a, Point2 b) { seg(a, b, LineType::SolidThick, o.visibleLayer); }
    void thin(Point2 a, Point2 b) { seg(a, b, LineType::SolidThin, o.thinLayer); }
    void circle(Point2 c, double r, bool thickLine) {
        out.push_back({Circle{c, r}, thickLine ? LineType::SolidThick : LineType::SolidThin,
                       thickLine ? o.visibleLayer : o.thinLayer});
    }
    void thinArc(Point2 c, double r, double a0, double a1) {
        out.push_back({Arc{c, r, a0, a1}, LineType::SolidThin, o.thinLayer});
    }
};

bool hasThread(const FastenerInfo& f) {
    return (f.shape == FastenerShape::HexBolt || f.shape == FastenerShape::SocketHeadScrew) && f.threadLength > 0 &&
           f.minorDiameter > 0 && f.minorDiameter < f.d;
}

void sideSimplified(Builder& b, const Frame& F, const FastenerInfo& f) {
    const double e = fastenerAcrossCorners(f);
    auto rect = [&](double s0, double s1, double half) {
        const Point2 p00 = F.at(s0, -half), p10 = F.at(s1, -half), p11 = F.at(s1, half), p01 = F.at(s0, half);
        b.thick(p00, p10);
        b.thick(p10, p11);
        b.thick(p11, p01);
        b.thick(p01, p00);
    };
    switch (f.shape) {
    case FastenerShape::HexBolt:
    case FastenerShape::HexNut: {
        rect(0, f.headHeight, e / 2);
        // The two edges between the three visible faces of a hexagon seen along a corner: x = +-e/4.
        b.thick(F.at(0, e / 4), F.at(f.headHeight, e / 4));
        b.thick(F.at(0, -e / 4), F.at(f.headHeight, -e / 4));
        break;
    }
    case FastenerShape::SocketHeadScrew: rect(0, f.headHeight, f.headDiameter / 2); break;
    case FastenerShape::PlainWasher:
    case FastenerShape::SpringWasher: rect(0, f.headHeight, f.outerDiameter / 2); break;
    case FastenerShape::ParallelPin: {
        const double h = f.d / 2, c = std::min(f.chamfer, h), L = f.length;
        const Point2 p[8] = {F.at(c, -h), F.at(L - c, -h), F.at(L, -h + c), F.at(L, h - c),
                             F.at(L - c, h), F.at(c, h),   F.at(0, h - c),  F.at(0, -h + c)};
        for (int i = 0; i < 8; ++i) b.thick(p[i], p[(i + 1) % 8]);
        if (c > 0) {  // chamfer edges
            b.thick(F.at(c, -h), F.at(c, h));
            b.thick(F.at(L - c, -h), F.at(L - c, h));
        }
        return;
    }
    }
    if (f.shape == FastenerShape::HexBolt || f.shape == FastenerShape::SocketHeadScrew) {
        const double s0 = f.headHeight, s1 = f.headHeight + f.length, h = f.d / 2;
        b.thick(F.at(s0, -h), F.at(s1, -h));
        b.thick(F.at(s0, h), F.at(s1, h));
        b.thick(F.at(s1, -h), F.at(s1, h));
        if (hasThread(f)) {
            const double st = std::max(s0, s1 - f.threadLength), m = f.minorDiameter / 2;
            // Thread: thin lines at the minor diameter, the thread end line (thick) across the shank
            // (GOST 2.311-68, p. 1.2-1.4).
            b.thin(F.at(st, -m), F.at(s1, -m));
            b.thin(F.at(st, m), F.at(s1, m));
            b.thick(F.at(st, -h), F.at(st, h));
        }
    }
}

void endSimplified(Builder& b, const Frame& F, const FastenerInfo& f, FastenerView v) {
    const Point2 c = F.c;
    const double k = F.k;
    auto hexagon = [&](double across, bool thickLine) {
        const double R = across / std::sqrt(3.0);  // circumradius of a hexagon of the given width across flats
        for (int i = 0; i < 6; ++i) {
            const double a0 = kPi / 3 * i, a1 = kPi / 3 * (i + 1);
            const Point2 p{c.x + k * R * std::cos(a0), c.y + k * R * std::sin(a0)};
            const Point2 q{c.x + k * R * std::cos(a1), c.y + k * R * std::sin(a1)};
            if (thickLine) b.thick(p, q); else b.thin(p, q);
        }
    };
    switch (f.shape) {
    case FastenerShape::HexBolt:
        if (v == FastenerView::EndHead) {
            hexagon(f.acrossFlats, true);
            b.circle(c, k * f.acrossFlats / 2, false);  // chamfer circle of the head
        } else {
            b.circle(c, k * f.d / 2, true);
            if (hasThread(f)) b.thinArc(c, k * f.minorDiameter / 2, 0, 270);
        }
        break;
    case FastenerShape::SocketHeadScrew:
        if (v == FastenerView::EndHead) {
            b.circle(c, k * f.headDiameter / 2, true);
            hexagon(f.acrossFlats, true);  // socket
        } else {
            b.circle(c, k * f.d / 2, true);
            if (hasThread(f)) b.thinArc(c, k * f.minorDiameter / 2, 0, 270);
        }
        break;
    case FastenerShape::HexNut:
        hexagon(f.acrossFlats, true);
        b.circle(c, k * f.minorDiameter / 2, true);          // hole of the internal thread (D1)
        b.thinArc(c, k * f.d / 2, 0, 270);                    // thread line at the major diameter
        break;
    case FastenerShape::PlainWasher:
    case FastenerShape::SpringWasher:
        b.circle(c, k * f.outerDiameter / 2, true);
        b.circle(c, k * f.innerDiameter / 2, true);
        break;
    case FastenerShape::ParallelPin: b.circle(c, k * f.d / 2, true); break;
    }
}

void sideConventional(Builder& b, const Frame& F, const FastenerInfo& f) {
    const double L = fastenerTotalLength(f);
    b.seg(F.at(0, 0), F.at(L, 0), LineType::DashDotThin, b.o.centerLayer);
    if (f.shape == FastenerShape::HexBolt || f.shape == FastenerShape::SocketHeadScrew) {
        const double w = f.shape == FastenerShape::HexBolt ? fastenerAcrossCorners(f) : f.headDiameter;
        b.thick(F.at(0, -w / 2), F.at(0, w / 2));  // the head as a short thick line
        b.thick(F.at(f.headHeight, -w / 2), F.at(f.headHeight, w / 2));
    }
}

void endConventional(Builder& b, const Frame& F, const FastenerInfo& f) {
    const double h = std::max({f.d, f.outerDiameter, f.acrossFlats}) / 2 * F.k;  // half length of the cross arms
    b.seg({F.c.x - h, F.c.y}, {F.c.x + h, F.c.y}, LineType::DashDotThin, b.o.centerLayer);
    b.seg({F.c.x, F.c.y - h}, {F.c.x, F.c.y + h}, LineType::DashDotThin, b.o.centerLayer);
}

std::optional<Point2> projectedAxis(const views::ViewFrame& frame, views::Vec3 axis) {
    const Point2 a = frame.project(axis);
    const double n = std::hypot(a.x, a.y);
    if (!(n > 0)) return std::nullopt;
    return Point2{a.x / n, a.y / n};
}

// Named face "Fastener:<role>" of the map.
std::optional<TopoDS_Face> faceOf(const modeling::NamedShape& map, const std::string& role) {
    const auto i = map.find(modeling::ElementKind::Face, "Fastener:" + role);
    if (!i) return std::nullopt;
    return TopoDS::Face(map.element(modeling::ElementKind::Face, *i));
}

struct PlaneFace {
    gp_Pnt location;
    gp_Dir normal;
};

std::optional<PlaneFace> planeOf(const modeling::NamedShape& map, const std::string& role) {
    const auto f = faceOf(map, role);
    if (!f) return std::nullopt;
    BRepAdaptor_Surface s(*f);
    if (s.GetType() != GeomAbs_Plane) return std::nullopt;
    return PlaneFace{s.Plane().Location(), s.Plane().Axis().Direction()};
}

std::optional<double> radiusOf(const modeling::NamedShape& map, const std::string& role) {
    const auto f = faceOf(map, role);
    if (!f) return std::nullopt;
    BRepAdaptor_Surface s(*f);
    if (s.GetType() != GeomAbs_Cylinder) return std::nullopt;
    return s.Cylinder().Radius();
}

// Distance of a lateral plane (hexagon flat, socket side) from the axis Z.
std::optional<double> apothemOf(const modeling::NamedShape& map, const std::string& role) {
    const auto p = planeOf(map, role);
    if (!p) return std::nullopt;
    return std::abs(p->normal.X() * p->location.X() + p->normal.Y() * p->location.Y());
}

}  // namespace

std::optional<FastenerInfo> recognizeFastener(const modeling::NamedShape& map) {
    if (map.isNull()) return std::nullopt;
    const bool hasFlat = map.find(modeling::ElementKind::Face, "Fastener:Flat1").has_value();
    const bool hasSocket = map.find(modeling::ElementKind::Face, "Fastener:Socket1").has_value();
    const bool hasShank = map.find(modeling::ElementKind::Face, "Fastener:Shank").has_value();
    const bool hasBore = map.find(modeling::ElementKind::Face, "Fastener:Bore").has_value();
    const bool hasEnd = map.find(modeling::ElementKind::Face, "Fastener:End1").has_value();
    FastenerInfo f;
    f.axis = {0, 0, -1};
    const auto top = planeOf(map, "Top");
    std::optional<modeling::ThreadSpec> thread;
    for (const modeling::ThreadInfo& t : modeling::threadsOf(map)) {
        thread = t.thread;
        break;
    }
    if (hasShank && !hasEnd) {  // bolt or screw: head z in [0, k], shank z in [-l, 0]
        const auto shank = radiusOf(map, "Shank");
        const auto tip = planeOf(map, "Tip");
        if (!shank || !top || !tip) return std::nullopt;
        f.d = 2.0 * *shank;
        f.headHeight = top->location.Z();
        f.length = -tip->location.Z();
        f.origin = {0, 0, f.headHeight};
        if (!(f.headHeight > 0 && f.length > 0)) return std::nullopt;
        if (hasSocket) {
            const auto outer = radiusOf(map, "Outer");
            const auto socket = apothemOf(map, "Socket1");
            if (!outer || !socket) return std::nullopt;
            f.shape = FastenerShape::SocketHeadScrew;
            f.headDiameter = 2.0 * *outer;
            f.acrossFlats = 2.0 * *socket;
        } else if (hasFlat) {
            const auto flat = apothemOf(map, "Flat1");
            if (!flat) return std::nullopt;
            f.shape = FastenerShape::HexBolt;
            f.acrossFlats = 2.0 * *flat;
        } else {
            return std::nullopt;
        }
        if (thread && !thread->internal && thread->minor > 0 && thread->length > 0) {
            f.minorDiameter = thread->minor;
            f.threadLength = thread->length;
        }
        return f;
    }
    if (hasBore && top) {  // nut, washers: z in [0, h]
        const auto bore = radiusOf(map, "Bore");
        if (!bore) return std::nullopt;
        f.headHeight = top->location.Z();
        f.origin = {0, 0, f.headHeight};
        if (!(f.headHeight > 0)) return std::nullopt;
        if (hasFlat) {
            const auto flat = apothemOf(map, "Flat1");
            if (!flat) return std::nullopt;
            f.shape = FastenerShape::HexNut;
            f.acrossFlats = 2.0 * *flat;
            f.minorDiameter = thread && thread->internal && thread->minor > 0 ? thread->minor : 2.0 * *bore;
            f.d = thread && thread->nominal > 0 ? thread->nominal : 2.0 * *bore;
            return f;
        }
        const auto outer = radiusOf(map, "Outer");
        if (!outer) return std::nullopt;
        f.shape = map.find(modeling::ElementKind::Face, "Fastener:Slot1") ? FastenerShape::SpringWasher : FastenerShape::PlainWasher;
        f.outerDiameter = 2.0 * *outer;
        f.innerDiameter = 2.0 * *bore;
        f.d = f.innerDiameter;
        return f;
    }
    if (hasEnd && hasShank) {  // parallel pin: z in [0, l]
        const auto shank = radiusOf(map, "Shank");
        const auto e1 = planeOf(map, "End1"), e2 = planeOf(map, "End2");
        const auto face = faceOf(map, "End1");
        if (!shank || !e1 || !e2 || !face) return std::nullopt;
        GProp_GProps g;
        BRepGProp::SurfaceProperties(*face, g);
        const double r1 = std::sqrt(g.Mass() / kPi);
        f.shape = FastenerShape::ParallelPin;
        f.d = 2.0 * *shank;
        f.length = e2->location.Z() - e1->location.Z();
        f.chamfer = std::max(0.0, *shank - r1);
        f.origin = {0, 0, e1->location.Z()};
        f.axis = {0, 0, 1};
        if (!(f.length > 0)) return std::nullopt;
        return f;
    }
    return std::nullopt;
}

double fastenerAcrossCorners(const FastenerInfo& f) { return f.acrossFlats * 2.0 / std::sqrt(3.0); }

double fastenerTotalLength(const FastenerInfo& f) {
    switch (f.shape) {
    case FastenerShape::HexBolt:
    case FastenerShape::SocketHeadScrew: return f.headHeight + f.length;
    case FastenerShape::ParallelPin: return f.length;
    default: return f.headHeight;
    }
}

std::vector<FastenerImage> fastenerImages(const std::vector<FastenerInfo>& fasteners, const views::ViewFrame& frame,
                                          double tol) {
    std::vector<FastenerImage> out;
    for (std::size_t i = 0; i < fasteners.size(); ++i) {
        const FastenerInfo& f = fasteners[i];
        const double along = views::dot(f.axis, frame.toward);
        FastenerImage img;
        img.fastener = i;
        img.info = f;
        img.origin = frame.project(f.origin);
        if (std::abs(along) <= tol) {
            const auto ax = projectedAxis(frame, f.axis);
            if (!ax) continue;
            img.view = FastenerView::Side;
            img.axis = *ax;
        } else if (std::abs(along) >= 1.0 - tol) {
            img.view = along < 0 ? FastenerView::EndHead : FastenerView::EndFree;
            // The projection is the head (outer face) centre for EndHead; for EndFree the item is seen
            // from the free end, the centre of the axis is the same point of the view.
        } else {
            continue;
        }
        out.push_back(img);
    }
    return out;
}

std::vector<FastenerImage> fastenerImagesInSection(const std::vector<FastenerInfo>& fasteners,
                                                   const views::ViewFrame& frame, const views::CuttingPlane& plane,
                                                   double tol) {
    std::vector<FastenerImage> out;
    const double n = views::length(plane.sight);
    if (!(n > 0)) return out;
    for (std::size_t i = 0; i < fasteners.size(); ++i) {
        const FastenerInfo& f = fasteners[i];
        if (std::abs(views::dot(f.axis, frame.toward)) > tol) continue;
        if (std::abs(views::dot(f.origin - plane.point, plane.sight) / n) > 1e-6) continue;
        if (std::abs(views::dot(f.axis, plane.sight)) > tol * n) continue;
        const auto ax = projectedAxis(frame, f.axis);
        if (!ax) continue;
        FastenerImage img;
        img.fastener = i;
        img.info = f;
        img.view = FastenerView::Side;
        img.origin = frame.project(f.origin);
        img.axis = *ax;
        out.push_back(img);
    }
    return out;
}

std::vector<SymbolLine> fastenerLines(const FastenerImage& img, const views::SheetView& view,
                                      const views::RenderOptions& o, const FastenerOptions& style) {
    Builder b{{}, o};
    const FastenerInfo& f = img.info;
    const Frame F{view.toSheet(img.origin), img.axis, {-img.axis.y, img.axis.x}, view.scale};
    const bool conventional = style.style == FastenerStyle::Conventional ||
                              (style.style == FastenerStyle::Auto && f.d * view.scale <= style.conventionalMaxDiameter);
    if (img.view == FastenerView::Side) {
        if (conventional) sideConventional(b, F, f); else sideSimplified(b, F, f);
    } else {
        if (conventional) endConventional(b, F, f); else endSimplified(b, F, f, img.view);
    }
    return std::move(b.out);
}

Status renderFasteners(Drawing& drawing, const views::SheetView& view, const std::vector<FastenerImage>& images,
                       const views::RenderOptions& options, const FastenerOptions& style) {
    for (const FastenerImage& img : images)
        if (auto st = renderSymbolLines(drawing, fastenerLines(img, view, options, style), options); !st) return st;
    return okStatus();
}

views::SectionView withUnsectionedFasteners(const views::SectionView& section, const std::vector<FastenerImage>& images,
                                            const EdgeChildOf& childOf) {
    if (images.empty()) return section;
    std::vector<std::size_t> children;
    for (const FastenerImage& i : images) children.push_back(i.info.child);
    auto isFastener = [&](std::size_t c) { return std::find(children.begin(), children.end(), c) != children.end(); };
    views::SectionView out = section;
    out.regions.clear();
    out.regionOwner.clear();
    for (std::size_t i = 0; i < section.regions.size(); ++i) {
        const int owner = i < section.regionOwner.size() ? section.regionOwner[i] : 0;
        if (owner >= 0 && isFastener(std::size_t(owner))) continue;
        out.regions.push_back(section.regions[i]);
        out.regionOwner.push_back(owner);
    }
    std::erase_if(out.view.edges, [&](const views::ViewEdge& e) {
        const auto c = childOf(e);
        return c && isFastener(*c);
    });
    return out;
}

}  // namespace bendcore::drawing_v2::annotations
