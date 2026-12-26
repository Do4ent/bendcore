// Placement of a sign on the image of an edge.

#include "edge_placement.hpp"

namespace bendcore::drawing_v2::document::items {

// Самый длинный видимый прямолинейный участок изображения ребра edge на виде, концы
// упорядочены так, что левая сторона направления a→b — снаружи вида (от центра габарита).
std::optional<EdgePlacement> placeOnEdge(const ModelBinding& binding, const ComputedView& cv, modeling::TopoReference& edge,
                                         double at, std::string& reason) {
        ModelRef ref;
        ref.kind = annotations::RefKind::Edge;
        ref.persistent = edge;
        auto rb = annotations::rebindRef(ref, binding);
        if (!rb.ok) {
            reason = "reference is broken: " + rb.detail;
            return std::nullopt;
        }
        std::optional<LinePick> best;
        for (const ViewEdge& e : cv.sheetView.view.edges) {
            if (e.visibility != Visibility::Visible || !e.edgeIndex || *e.edgeIndex != ref.index) continue;
            if (auto p = straightPiece(e.curve); p && (!best || p->length > best->length)) best = p;
        }
        if (!best) {
            reason = "edge is not shown as a straight visible line in view '" + cv.id + "'";
            return std::nullopt;
        }
        edge = ref.persistent;
        EdgePlacement pl;
        pl.a = cv.sheetView.toSheet(best->a);
        pl.b = cv.sheetView.toSheet(best->b);
        const Box2 vb = cv.sheetView.sheetBounds();
        const Point2 c{0.5 * (vb.minX + vb.maxX), 0.5 * (vb.minY + vb.maxY)};
        const Point2 mid{0.5 * (pl.a.x + pl.b.x), 0.5 * (pl.a.y + pl.b.y)};
        if (-(pl.b.y - pl.a.y) * (mid.x - c.x) + (pl.b.x - pl.a.x) * (mid.y - c.y) < 0) std::swap(pl.a, pl.b);
        const double t = std::clamp(at, 0.0, 1.0);
        pl.tip = {pl.a.x + t * (pl.b.x - pl.a.x), pl.a.y + t * (pl.b.y - pl.a.y)};
        const double len = std::hypot(pl.b.x - pl.a.x, pl.b.y - pl.a.y);
        pl.outward = {-(pl.b.y - pl.a.y) / len, (pl.b.x - pl.a.x) / len};
        pl.angleDeg = std::atan2(pl.b.y - pl.a.y, pl.b.x - pl.a.x) * 180.0 / 3.14159265358979323846;
        return pl;
}

}  // namespace bendcore::drawing_v2::document::items
