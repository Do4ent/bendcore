// DrawingDocument::validate: checks of the definitions.

#include "document_internal.hpp"
#include "items/item_kind.hpp"

namespace bendcore::drawing_v2::document {

Status DrawingDocument::validate() const {
    // A drawing links exactly one model (format v4 stores a list, models[]); a view refers to it by index.
    if (models_.size() != 1)
        return invalid("drawing: exactly one linked model is supported, the document has " + std::to_string(models_.size()));
    if (sheets_.empty()) return invalid("drawing: no sheets");
    if (!(settings_.lineThickness >= 0.5 && settings_.lineThickness <= 1.4))
        return invalid("drawing: line thickness s must be 0.5..1.4 mm (GOST 2.303)");
    std::set<std::string> sheetIds;
    for (const SheetDef& s : sheets_) {
        if (s.id.empty() || !sheetIds.insert(s.id).second) return invalid("drawing: empty or duplicate sheet id '" + s.id + "'");
        std::map<std::string, const ViewDef*> seen;
        int bases = 0;
        for (const ViewDef& v : s.views) {
            const std::string where = "sheet '" + s.id + "', view '" + v.id + "'";
            if (v.id.empty() || seen.count(v.id)) return invalid("drawing: empty or duplicate view id in " + where);
            if (v.model >= models_.size())
                return invalid("drawing: " + where + ": model index " + std::to_string(v.model) + " is out of range (" +
                               std::to_string(models_.size()) + " model(s))");
            auto needParent = [&](bool required) -> Status {
                if (v.parent.empty()) {
                    if (required) return invalid("drawing: " + where + " needs a parent view");
                    return okStatus();
                }
                auto it = seen.find(v.parent);
                if (it == seen.end()) return invalid("drawing: " + where + ": parent '" + v.parent + "' is not declared before it");
                if (it->second->kind == ViewKind::Axonometric || it->second->kind == ViewKind::Detail || it->second->kind == ViewKind::Flat)
                    return invalid("drawing: " + where + ": parent must be an orthogonal view or a section");
                return okStatus();
            };
            switch (v.kind) {
                case ViewKind::Base:
                    ++bases;
                    if (!v.parent.empty() || v.side) return invalid("drawing: " + where + ": the base view has no parent");
                    break;
                case ViewKind::Projected:
                    if (!v.side) return invalid("drawing: " + where + ": a projected view needs a side");
                    if (auto st = needParent(true); !st) return st;
                    break;
                case ViewKind::Axonometric:
                    if (auto st = needParent(true); !st) return st;
                    break;
                case ViewKind::Section: {
                    if (auto st = needParent(bool(v.side)); !st) return st;
                    if (v.markView.empty() || !seen.count(v.markView))
                        return invalid("drawing: " + where + ": markView must name a view declared before the section");
                    const ViewKind mk = seen[v.markView]->kind;
                    if (mk == ViewKind::Axonometric || mk == ViewKind::Detail || mk == ViewKind::Flat)
                        return invalid("drawing: " + where + ": the cutting plane is marked on an orthogonal view");
                    break;
                }
                case ViewKind::Detail:
                    if (auto st = needParent(true); !st) return st;
                    if (!(v.detailRadius > 0)) return invalid("drawing: " + where + ": detail radius must be positive");
                    break;
                case ViewKind::Auxiliary:
                    if (auto st = needParent(true); !st) return st;
                    if (v.side) return invalid("drawing: " + where + ": an auxiliary view is placed outside the projection link (no side)");
                    break;
                case ViewKind::Flat:
                    if (!v.parent.empty() || v.side) return invalid("drawing: " + where + ": a flat pattern view has no parent and no side");
                    if (v.flatRotation % 90 != 0) return invalid("drawing: " + where + ": flat pattern rotation must be a multiple of 90 degrees");
                    break;
            }
            if (v.kind != ViewKind::Flat && (v.flatRotation != 0 || v.flatFlip))
                return invalid("drawing: " + where + ": rotation and flip belong to a flat pattern view");
            if (v.blackenBelow) {
                if (v.kind != ViewKind::Section) return invalid("drawing: " + where + ": the blackening of narrow sections belongs to a section view");
                if (!(*v.blackenBelow >= 0.5 && *v.blackenBelow <= 10.0))
                    return invalid("drawing: " + where + ": the blackening threshold must be 0.5...10 mm");
            }
            if ((v.ribsUnhatched || !v.ribFaces.empty()) && v.kind != ViewKind::Section)
                return invalid("drawing: " + where + ": ribs left unhatched belong to a section view");
            for (const modeling::TopoReference& r : v.ribFaces)
                if (r.kind != modeling::ElementKind::Face) return invalid("drawing: " + where + ": a rib reference must refer to a face");
            if (!v.localSections.empty()) {
                // A1f (format v9): also on an axonometric view and on a section by one plane (not stepped, not broken, not a slice).
                const bool onSection = v.kind == ViewKind::Section && v.stepPoints.empty() && v.sectionPath.empty() && v.sectionKind == SectionKind::Cut;
                if (v.kind != ViewKind::Base && v.kind != ViewKind::Projected && v.kind != ViewKind::Axonometric && !onSection)
                    return invalid("drawing: " + where + ": local sections are made on the base, a projected or an axonometric view or on a section by one plane");
                if (v.cutaway) return invalid("drawing: " + where + ": a cutaway excludes local sections on the same view");
                for (const LocalSection& c : v.localSections) {
                    if (c.boundary.points.size() < 3) return invalid("drawing: " + where + ": a local section boundary needs at least 3 points");
                    for (const Point2& p : c.boundary.points)
                        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return invalid("drawing: " + where + ": non-finite local section point");
                    if (!(c.depth > 0) || !std::isfinite(c.depth)) return invalid("drawing: " + where + ": local section depth must be positive");
                }
            }
            if (v.cutaway) {
                if (v.kind != ViewKind::Base && v.kind != ViewKind::Projected && v.kind != ViewKind::Axonometric)
                    return invalid("drawing: " + where + ": a cutaway is made on the base, a projected or an axonometric view");
                for (const Vec3& q : {v.cutaway->point, v.cutaway->a, v.cutaway->b})
                    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z))
                        return invalid("drawing: " + where + ": non-finite cutaway point or direction");
                if (!(length(v.cutaway->a) > 1e-9) || !(length(v.cutaway->b) > 1e-9))
                    return invalid("drawing: " + where + ": a cutaway direction has zero length");
                if (std::abs(dot(v.cutaway->a, v.cutaway->b)) > 1e-6 * length(v.cutaway->a) * length(v.cutaway->b))
                    return invalid("drawing: " + where + ": the two directions of a cutaway must be perpendicular");
                if (v.halfSection) return invalid("drawing: " + where + ": a cutaway excludes a half section on the same view");
            }
            if (v.halfSection) {
                if (v.kind != ViewKind::Base && v.kind != ViewKind::Projected)
                    return invalid("drawing: " + where + ": a half section is made on the base or a projected view");
                if (!std::isfinite(v.halfSection->point.x) || !std::isfinite(v.halfSection->point.y) || !std::isfinite(v.halfSection->point.z))
                    return invalid("drawing: " + where + ": non-finite half section point");
                if (!v.localSections.empty())
                    return invalid("drawing: " + where + ": a half section excludes local sections on the same view");
            }
            if (!v.sectionPath.empty() || v.sectionFlip) {
                if (v.kind != ViewKind::Section) return invalid("drawing: " + where + ": a section path belongs to a section view");
                if (v.sectionPath.size() < 2) return invalid("drawing: " + where + ": a section path needs at least two points");
                if (!v.stepPoints.empty()) return invalid("drawing: " + where + ": a section path excludes step points");
                if (v.side) return invalid("drawing: " + where + ": a section by a path stands outside the projection relation (no side)");
                for (const Point2& p : v.sectionPath)
                    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return invalid("drawing: " + where + ": non-finite section path point");
                for (std::size_t i = 0; i + 1 < v.sectionPath.size(); ++i)
                    if (std::hypot(v.sectionPath[i + 1].x - v.sectionPath[i].x, v.sectionPath[i + 1].y - v.sectionPath[i].y) < 1e-6)
                        return invalid("drawing: " + where + ": neighbouring section path points coincide");
            }
            if (v.sectionOverlay || v.sectionRotation != 0.0) {
                if (v.kind != ViewKind::Section) return invalid("drawing: " + where + ": an overlaid or turned section belongs to a section view");
                if (v.sectionKind != SectionKind::Slice) return invalid("drawing: " + where + ": an overlaid or turned section is a slice (section kind 'slice')");
                if (!std::isfinite(v.sectionRotation) || std::abs(v.sectionRotation) > 360.0)
                    return invalid("drawing: " + where + ": the section rotation must be within -360...360 degrees");
                if (!v.sectionPath.empty() || v.side)
                    return invalid("drawing: " + where + ": an overlaid or turned section is not made by a path and stands outside the projection relation");
                if (v.sectionOverlay) {
                    if (!v.stepPoints.empty()) return invalid("drawing: " + where + ": an overlaid section is made by one plane");
                    if (v.position || v.scale)
                        return invalid("drawing: " + where + ": an overlaid section is placed at the trace of the plane, at the scale of the marking view");
                    if (seen.count(v.markView) && seen[v.markView]->sectionOverlay)
                        return invalid("drawing: " + where + ": an overlaid section cannot lie on an overlaid section");
                }
            }
            if (!v.stepPoints.empty()) {
                if (v.kind != ViewKind::Section) return invalid("drawing: " + where + ": step points belong to a section");
                for (const Vec3& p : v.stepPoints)
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                        return invalid("drawing: " + where + ": non-finite step point");
            }
            if (!v.breaks.empty() || !v.crop.empty()) {
                const bool planeSection = v.kind == ViewKind::Section && v.sectionPath.empty() && v.stepPoints.empty() && !v.sectionOverlay;
                if (!v.breaks.empty()) {
                    if (v.kind != ViewKind::Base && v.kind != ViewKind::Projected && !planeSection)
                        return invalid("drawing: " + where + ": breaks are made on the base or a projected view or on a section by one plane");
                    if (v.halfSection || v.cutaway || !v.localSections.empty())
                        return invalid("drawing: " + where + ": breaks exclude a half section, a cutaway and local sections");
                    if (v.breaks.size() > views::kMaxViewBreaks) return invalid("drawing: " + where + ": a view has at most 4 breaks");
                    for (const views::ViewBreak& b : v.breaks) {
                        if (!std::isfinite(b.from) || !std::isfinite(b.to) || !(b.to > b.from))
                            return invalid("drawing: " + where + ": a break needs from less than to");
                        if (b.gap && !(std::isfinite(*b.gap) && *b.gap > 0)) return invalid("drawing: " + where + ": the gap of a break must be positive");
                    }
                }
                if (!v.crop.empty()) {
                    if (v.kind != ViewKind::Base && v.kind != ViewKind::Projected && v.kind != ViewKind::Auxiliary && v.kind != ViewKind::Section)
                        return invalid("drawing: " + where + ": a crop is made on the base, a projected, an auxiliary or a section view");
                    if (v.sectionOverlay) return invalid("drawing: " + where + ": an overlaid section cannot be cropped");
                    if (v.crop.size() < 3) return invalid("drawing: " + where + ": the crop contour needs at least 3 points");
                    for (const Point2& p : v.crop)
                        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return invalid("drawing: " + where + ": non-finite crop point");
                }
            }
            if (v.side && seen.count(v.parent) && !isGroupView(*seen[v.parent]))
                return invalid("drawing: " + where + ": a view in projection relation needs a parent in the group");
            seen[v.id] = &v;
        }
        // Лист без видов допустим (только рамка и основная надпись — новый чертёж до первого вида).
        // Лист только с развёртками (лист развёртки листовой детали) главного вида не имеет.
        const bool flatsOnly = bases == 0 && !s.views.empty() &&
                               std::all_of(s.views.begin(), s.views.end(), [](const ViewDef& v) { return v.kind == ViewKind::Flat; });
        if (bases != 1 && !(bases == 0 && s.views.empty()) && !flatsOnly)
            return invalid("drawing: sheet '" + s.id + "' must have exactly one base view");
        std::set<std::string> annIds;
        items::ValidateEnv env{seen, annIds};
        if (auto st = items::validateItems(s, env); !st) return st;
    }
    return okStatus();
}


}  // namespace bendcore::drawing_v2::document
