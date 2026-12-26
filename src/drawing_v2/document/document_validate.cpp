// DrawingDocument::validate: checks of the definitions.

#include "document_internal.hpp"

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
            if (!v.localSections.empty()) {
                if (v.kind != ViewKind::Base && v.kind != ViewKind::Projected)
                    return invalid("drawing: " + where + ": local sections are made on the base or a projected view");
                for (const LocalSection& c : v.localSections) {
                    if (c.boundary.points.size() < 3) return invalid("drawing: " + where + ": a local section boundary needs at least 3 points");
                    for (const Point2& p : c.boundary.points)
                        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return invalid("drawing: " + where + ": non-finite local section point");
                    if (!(c.depth > 0) || !std::isfinite(c.depth)) return invalid("drawing: " + where + ": local section depth must be positive");
                }
            }
            if (!v.stepPoints.empty()) {
                if (v.kind != ViewKind::Section) return invalid("drawing: " + where + ": step points belong to a section");
                for (const Vec3& p : v.stepPoints)
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                        return invalid("drawing: " + where + ": non-finite step point");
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
        for (const DimensionItem& d : s.dimensions) {
            if (d.id.empty() || !annIds.insert(d.id).second) return invalid("drawing: empty or duplicate annotation id '" + d.id + "'");
            if (!seen.count(d.view)) return invalid("drawing: dimension '" + d.id + "' refers to unknown view '" + d.view + "'");
            if (seen[d.view]->kind == ViewKind::Flat)
                return invalid("drawing: dimension '" + d.id + "': dimensions are not placed on a flat pattern view (its size is in the title and the bend table)");
        }
        if (s.bendTable) {
            auto it = seen.find(s.bendTable->view);
            if (it == seen.end()) return invalid("drawing: the bend table refers to unknown view '" + s.bendTable->view + "'");
            if (it->second->kind != ViewKind::Flat) return invalid("drawing: the bend table refers to view '" + s.bendTable->view + "' that is not a flat pattern");
        }
        for (const annotations::HoleTableDef& h : s.holeTables) {
            if (h.id.empty() || !annIds.insert(h.id).second) return invalid("drawing: empty or duplicate annotation id '" + h.id + "'");
            auto it = seen.find(h.view);
            if (it == seen.end()) return invalid("drawing: hole table '" + h.id + "' refers to unknown view '" + h.view + "'");
            if (it->second->kind == ViewKind::Axonometric || it->second->kind == ViewKind::Detail || it->second->kind == ViewKind::Section)
                return invalid("drawing: hole table '" + h.id + "': the view '" + h.view + "' must be an orthogonal view or a flat pattern");
            if (h.decimals < 0 || h.decimals > 4) return invalid("drawing: hole table '" + h.id + "': decimals must be 0..4");
            if (!std::isfinite(h.originShift.x) || !std::isfinite(h.originShift.y))
                return invalid("drawing: hole table '" + h.id + "' has a non-finite origin shift");
            if (h.face && h.face->kind != modeling::ElementKind::Face) return invalid("drawing: hole table '" + h.id + "' must reference a face");
            for (char c : h.threadTolerance)
                if (!std::isalnum(static_cast<unsigned char>(c)))
                    return invalid("drawing: hole table '" + h.id + "': thread tolerance field must be letters and digits (6H)");
            if (it->second->kind == ViewKind::Flat && (h.face || h.origin))
                return invalid("drawing: hole table '" + h.id + "': a flat pattern view takes neither a face nor an origin point of the model (use originShift)");
        }
        for (const RoughnessItem& r : s.roughness) {
            if (r.id.empty() || !annIds.insert(r.id).second) return invalid("drawing: empty or duplicate annotation id '" + r.id + "'");
            if (!seen.count(r.view)) return invalid("drawing: roughness '" + r.id + "' refers to unknown view '" + r.view + "'");
            if (r.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: roughness '" + r.id + "' must reference an edge");
        }
        for (const ToleranceItem& t : s.tolerances) {
            if (t.id.empty() || !annIds.insert(t.id).second) return invalid("drawing: empty or duplicate annotation id '" + t.id + "'");
            if (!seen.count(t.view)) return invalid("drawing: tolerance '" + t.id + "' refers to unknown view '" + t.view + "'");
            if (t.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: tolerance '" + t.id + "' must reference an edge");
            if (t.frame.tolerance.empty()) return invalid("drawing: tolerance '" + t.id + "' has no value");
            // Базы допуска проверяет featureControlFrame при обновлении (ISO 1101, табл. 2).
        }
        for (const DatumItem& d : s.datums) {
            if (d.id.empty() || !annIds.insert(d.id).second) return invalid("drawing: empty or duplicate annotation id '" + d.id + "'");
            if (!seen.count(d.view)) return invalid("drawing: datum '" + d.id + "' refers to unknown view '" + d.view + "'");
            if (d.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: datum '" + d.id + "' must reference an edge");
            if (d.letter.empty()) return invalid("drawing: datum '" + d.id + "' has no letter");
        }
        for (const ThreadNoteItem& t : s.threadNotes) {
            if (t.id.empty() || !annIds.insert(t.id).second) return invalid("drawing: empty or duplicate annotation id '" + t.id + "'");
            if (!seen.count(t.view)) return invalid("drawing: thread '" + t.id + "' refers to unknown view '" + t.view + "'");
            if (t.face.kind != modeling::ElementKind::Face) return invalid("drawing: thread '" + t.id + "' must reference a face");
            if (!std::isfinite(t.def.offset) || !std::isfinite(t.def.leaderAngleDeg) || !std::isfinite(t.def.textShift))
                return invalid("drawing: thread '" + t.id + "' has a non-finite placement");
            for (char c : t.def.toleranceField) {
                if (!std::isalnum(static_cast<unsigned char>(c)))
                    return invalid("drawing: thread '" + t.id + "': tolerance field '" + t.def.toleranceField + "' must be letters and digits (6H, 6g)");
            }
        }
        for (const BalloonItem& b : s.balloons) {
            if (b.id.empty() || !annIds.insert(b.id).second) return invalid("drawing: empty or duplicate annotation id '" + b.id + "'");
            if (!seen.count(b.view)) return invalid("drawing: position '" + b.id + "' refers to unknown view '" + b.view + "'");
            if (b.edge.kind != modeling::ElementKind::Edge) return invalid("drawing: position '" + b.id + "' must reference an edge");
            if (b.at && (!std::isfinite(b.at->x) || !std::isfinite(b.at->y)))
                return invalid("drawing: position '" + b.id + "' has a non-finite shelf point");
        }
        std::set<std::string> underlayIds;
        for (const UnderlayItem& u : s.underlays) {
            if (u.id.empty() || !underlayIds.insert(u.id).second) return invalid("drawing: empty or duplicate underlay id '" + u.id + "'");
            if (!(std::isfinite(u.scale) && u.scale > 0)) return invalid("drawing: underlay '" + u.id + "': scale must be positive");
            if (!std::isfinite(u.position.x) || !std::isfinite(u.position.y))
                return invalid("drawing: underlay '" + u.id + "' has a non-finite position");
            if (u.entities.empty()) return invalid("drawing: underlay '" + u.id + "' has no entities");
        }
    }
    return okStatus();
}


}  // namespace bendcore::drawing_v2::document
