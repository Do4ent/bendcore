// Expansion of block inserts into plain primitives for the writers that have no block concept
// (PDF, SVG) and the layer filter shared by all print-like writers. The transform is exactly the one
// a CAD application applies to a DXF INSERT: p' = t + R(rotation) * diag(scaleX, scaleY) * p; a
// primitive on layer "0" inside a block takes the layer of the insert.

#include "render_util.hpp"

#include <cmath>
#include <numbers>

namespace bendcore::drawing_v2::detail {

namespace {

// x' = a x + b y + tx, y' = c x + d y + ty.
struct Affine {
    double a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
    Point2 apply(Point2 p) const { return {a * p.x + b * p.y + tx, c * p.x + d * p.y + ty}; }
    double det() const { return a * d - b * c; }
};

Affine fromInsert(const Insert& in) {
    const double r = in.rotationDeg * std::numbers::pi / 180.0;
    const double cs = std::cos(r), sn = std::sin(r);
    return {cs * in.scaleX, -sn * in.scaleY, sn * in.scaleX, cs * in.scaleY, in.position.x, in.position.y};
}

// outer after inner.
Affine compose(const Affine& outer, const Affine& inner) {
    return {outer.a * inner.a + outer.b * inner.c,
            outer.a * inner.b + outer.b * inner.d,
            outer.c * inner.a + outer.d * inner.c,
            outer.c * inner.b + outer.d * inner.d,
            outer.a * inner.tx + outer.b * inner.ty + outer.tx,
            outer.c * inner.tx + outer.d * inner.ty + outer.ty};
}

double deg(double rad) { return rad * 180.0 / std::numbers::pi; }

// Angle (degrees) of the image of the direction at angle phiDeg under the linear part of m.
double mapAngle(const Affine& m, double phiDeg) {
    const double p = phiDeg * std::numbers::pi / 180.0;
    return deg(std::atan2(m.c * std::cos(p) + m.d * std::sin(p), m.a * std::cos(p) + m.b * std::sin(p)));
}

// Hatch is expanded by the caller (its lines are computed in block coordinates).
Entity transformEntity(const Entity& e, const Affine& m, const std::string& insertLayer) {
    Entity out;
    out.layer = e.layer == "0" ? insertLayer : e.layer;
    out.lineType = e.lineType;
    const double scale = std::sqrt(std::fabs(m.det()));
    if (const auto* l = std::get_if<LineSeg>(&e.geometry)) {
        out.geometry = LineSeg{m.apply(l->a), m.apply(l->b)};
    } else if (const auto* c = std::get_if<Circle>(&e.geometry)) {
        out.geometry = Circle{m.apply(c->center), c->radius * scale};
    } else if (const auto* a = std::get_if<Arc>(&e.geometry)) {
        double s = mapAngle(m, a->startDeg), t = mapAngle(m, a->endDeg);
        if (m.det() < 0.0) std::swap(s, t);  // a mirror reverses the direction of travel
        out.geometry = Arc{m.apply(a->center), a->radius * scale, s, t};
    } else if (const auto* p = std::get_if<Polyline>(&e.geometry)) {
        Polyline q;
        q.closed = p->closed;
        for (const auto& pt : p->points) q.points.push_back(m.apply(pt));
        out.geometry = std::move(q);
    } else if (const auto* t = std::get_if<Text>(&e.geometry)) {
        Text q = *t;
        q.position = m.apply(t->position);
        q.height = t->height * scale;
        q.rotationDeg = t->rotationDeg + mapAngle(m, 0.0);
        out.geometry = std::move(q);
    } else if (const auto* f = std::get_if<SolidFill>(&e.geometry)) {
        SolidFill q;
        for (const auto& pt : f->points) q.points.push_back(m.apply(pt));
        out.geometry = std::move(q);
    }
    return out;
}

Status expandInto(const Drawing& d, const std::vector<Entity>& entities, const std::vector<Insert>& nested,
                  const Affine& m, const std::string& layer, int insertIndex, std::vector<Expanded>& out) {
    for (const Entity& e : entities) {
        if (const auto* h = std::get_if<Hatch>(&e.geometry)) {
            auto segs = hatchSegments(*h);
            if (!segs) return segs.error();
            for (const auto& s : segs.value()) {
                Entity le;
                le.layer = e.layer == "0" ? layer : e.layer;
                le.lineType = e.lineType;
                le.geometry = LineSeg{m.apply(s.a), m.apply(s.b)};
                out.push_back({std::move(le), insertIndex});
            }
            continue;
        }
        out.push_back({transformEntity(e, m, layer), insertIndex});
    }
    for (const Insert& in : nested) {
        const BlockDef* b = d.findBlock(in.blockName);
        if (!b) return Error{ErrorCode::InvalidInput, "insert of an unknown block: " + in.blockName};
        const std::string innerLayer = in.layer == "0" ? layer : in.layer;
        if (auto st = expandInto(d, b->entities, b->inserts, compose(m, fromInsert(in)), innerLayer, insertIndex, out); !st)
            return st;
    }
    return okStatus();
}

}  // namespace

bool layerPrinted(const Drawing& drawing, const std::string& name) {
    const Layer* l = drawing.findLayer(name);
    return !l || (l->visible && l->printable);
}

Result<std::vector<Expanded>> expandInserts(const Drawing& drawing) {
    std::vector<Expanded> out;
    for (std::size_t i = 0; i < drawing.inserts().size(); ++i) {
        const Insert& in = drawing.inserts()[i];
        const BlockDef* b = drawing.findBlock(in.blockName);
        if (!b) return Error{ErrorCode::InvalidInput, "insert of an unknown block: " + in.blockName};
        if (auto st = expandInto(drawing, b->entities, b->inserts, fromInsert(in), in.layer, int(i), out); !st)
            return st.error();
        for (const InsertAttribute& at : in.attributes) {
            if (at.value.empty()) continue;
            Text t;
            t.position = at.position;
            t.utf8 = at.value;
            t.height = at.height;
            t.rotationDeg = at.rotationDeg;
            Entity e;
            e.geometry = std::move(t);
            e.layer = in.layer;
            e.lineType = LineType::SolidThin;
            out.push_back({std::move(e), int(i)});
        }
    }
    return out;
}

}  // namespace bendcore::drawing_v2::detail
