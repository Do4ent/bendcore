// Sketch blocks: make, insert, explode; renumbering after removals
// (docs/modeling/SKETCH.md, "Блоки эскиза").

#include <bendcore/modeling/sketch_blocks.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::modeling {

namespace {

std::string num(double v) {
    if (std::abs(v) < 1e-13) return "0";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.12g", v);
    return buf;
}

template <typename T>
Result<T> fail(const std::string& message) {
    return Result<T>::failure(ErrorCode::InvalidInput, message);
}

// Point numbers a geometry definition refers to (fields start, end, center, focus, control, poles).
std::vector<int*> pointFields(SketchGeometryDef& g) {
    std::vector<int*> out{&g.start, &g.end, &g.center, &g.focus, &g.control};
    for (int& p : g.poles) out.push_back(&p);
    return out;
}

bool isGroup(const SketchGeometryDef& g) {
    return g.type == SketchGeometryType::BlockInstance || g.type == SketchGeometryType::Derived;
}

}  // namespace

ConstraintOperands sketchConstraintOperands(SketchConstraintType t) {
    using SC = SketchConstraintType;
    using O = OperandKind;
    switch (t) {
        case SC::Coincident:
        case SC::Horizontal:
        case SC::Vertical:
        case SC::Distance:
        case SC::DistanceX:
        case SC::DistanceY: return {O::Point, O::Point, O::None};
        case SC::Radius:
        case SC::Diameter:
        case SC::ArcLength:
        case SC::MajorRadius:
        case SC::MinorRadius:
        case SC::CurveLength: return {O::Entity, O::None, O::None};
        case SC::Parallel:
        case SC::Perpendicular:
        case SC::EqualLength:
        case SC::Angle:
        case SC::EqualRadius:
        case SC::Tangent:
        case SC::Equal:
        case SC::Concentric:
        case SC::EqualMinorRadius:
        case SC::Collinear:
        case SC::EqualCurvature:
        case SC::CurvatureContinuous: return {O::Entity, O::Entity, O::None};
        case SC::PointOnLine:
        case SC::PointOnCircle:
        case SC::Midpoint:
        case SC::PointOn:
        case SC::PointCurveDistance: return {O::Point, O::Entity, O::None};
        case SC::Symmetric: return {O::Point, O::Point, O::Entity};
        case SC::Fix: return {O::Point, O::None, O::None};
        case SC::SymmetricPoint:
        case SC::Rotation: return {O::Point, O::Point, O::Point};
        case SC::OffsetDistance: return {O::Entity, O::Entity, O::Constraint};
        case SC::AxisAngle: return {O::Entity, O::Number, O::None};
        case SC::QuadrantDistance: return {O::Point, O::Entity, O::Number};
    }
    return {};
}

Result<SketchData> eraseFromSketch(const SketchData& data, const std::set<int>& points, const std::set<int>& geometry,
                                   const std::set<int>& constraints, SketchRenumbering* out) {
    using R = Result<SketchData>;
    const int np = static_cast<int>(data.points.size()), ng = static_cast<int>(data.geometry.size()),
              nc = static_cast<int>(data.constraints.size());
    SketchRenumbering map;
    map.point.assign(static_cast<std::size_t>(np), -1);
    map.entity.assign(static_cast<std::size_t>(ng) + 1, 0);
    map.constraint.assign(static_cast<std::size_t>(nc) + 1, 0);
    int k = 0;
    for (int i = 0; i < np; ++i) map.point[static_cast<std::size_t>(i)] = points.count(i) ? -1 : k++;
    k = 0;
    for (int i = 0; i < ng; ++i) map.entity[static_cast<std::size_t>(i) + 1] = geometry.count(i) ? 0 : ++k;
    k = 0;
    for (int i = 0; i < nc; ++i) map.constraint[static_cast<std::size_t>(i) + 1] = constraints.count(i) ? 0 : ++k;

    auto pointOf = [&](int p, std::string& why) -> int {
        if (p < 0) return p;
        if (p >= np) {
            why = "point " + std::to_string(p) + " does not exist";
            return -1;
        }
        if (map.point[static_cast<std::size_t>(p)] < 0) {
            why = "point " + std::to_string(p) + " was removed";
            return -1;
        }
        return map.point[static_cast<std::size_t>(p)];
    };
    auto entityOf = [&](int e, std::string& why) -> int {
        if (e < 1) return e;
        if (e >= kSketchGroupBase) {
            const int g = e / kSketchGroupBase - 1;
            if (g >= ng || map.entity[static_cast<std::size_t>(g) + 1] == 0) {
                why = "a curve of a removed group";
                return -1;
            }
            return map.entity[static_cast<std::size_t>(g) + 1] * kSketchGroupBase + e % kSketchGroupBase;
        }
        if (e > ng) {
            why = "entity " + std::to_string(e) + " does not exist";
            return -1;
        }
        if (map.entity[static_cast<std::size_t>(e)] == 0) {
            why = "entity " + std::to_string(e) + " was removed";
            return -1;
        }
        return map.entity[static_cast<std::size_t>(e)];
    };
    // Points of a group: the group entity number shifts, the point number inside does not.
    auto groupPoint = [&](int p, std::string& why) -> int {
        const int g = p / kSketchGroupBase - 1;
        if (g >= ng || map.entity[static_cast<std::size_t>(g) + 1] == 0) {
            why = "a point of a removed group";
            return -1;
        }
        return map.entity[static_cast<std::size_t>(g) + 1] * kSketchGroupBase + p % kSketchGroupBase;
    };

    SketchData out2;
    out2.blocks = data.blocks;
    for (int i = 0; i < np; ++i) {
        if (!points.count(i)) out2.points.push_back(data.points[static_cast<std::size_t>(i)]);
    }
    for (int i = 0; i < ng; ++i) {
        if (geometry.count(i)) continue;
        SketchGeometryDef g = data.geometry[static_cast<std::size_t>(i)];
        for (int* f : pointFields(g)) {
            if (*f < 0) continue;
            if (*f >= np || map.point[static_cast<std::size_t>(*f)] < 0) {
                return R::failure(ErrorCode::InvalidInput, "sketch entity " + std::to_string(i + 1) + " uses " +
                                                               (*f >= np ? "the missing" : "the removed") + " point " + std::to_string(*f));
            }
            *f = map.point[static_cast<std::size_t>(*f)];
        }
        out2.geometry.push_back(std::move(g));
    }
    for (int i = 0; i < nc; ++i) {
        if (constraints.count(i)) continue;
        SketchConstraintDef c = data.constraints[static_cast<std::size_t>(i)];
        const ConstraintOperands ops = sketchConstraintOperands(c.type);
        int* slot[3] = {&c.a, &c.b, &c.c};
        const OperandKind kinds[3] = {ops.a, ops.b, ops.c};
        for (int j = 0; j < 3; ++j) {
            std::string why;
            int v = *slot[j];
            if (kinds[j] == OperandKind::Point) {
                v = v >= kSketchGroupBase ? groupPoint(v, why) : pointOf(v, why);
            } else if (kinds[j] == OperandKind::Entity) {
                v = entityOf(v, why);
            } else if (kinds[j] == OperandKind::Constraint) {
                if (v >= 1) {
                    if (v > nc || map.constraint[static_cast<std::size_t>(v)] == 0) why = "constraint " + std::to_string(v) + " was removed";
                    else v = map.constraint[static_cast<std::size_t>(v)];
                }
            }
            if (!why.empty()) {
                return R::failure(ErrorCode::InvalidInput,
                                  "sketch constraint " + std::to_string(i + 1) + " (" + toString(c.type) + ") references " + why);
            }
            *slot[j] = v;
        }
        out2.constraints.push_back(std::move(c));
    }
    for (SketchEntityId r : data.regions) {
        if (r >= 1 && r <= static_cast<SketchEntityId>(ng) && map.entity[r] > 0) {
            out2.regions.push_back(static_cast<SketchEntityId>(map.entity[r]));
        }
    }
    if (out) *out = std::move(map);
    return out2;
}

Result<BlockEditResult> makeSketchBlock(const SketchData& data, const SketchSystem& sys,
                                        const std::vector<SketchEntityId>& entities, const std::string& name,
                                        const std::optional<Point2>& origin) {
    using R = Result<BlockEditResult>;
    const int np = static_cast<int>(data.points.size()), ng = static_cast<int>(data.geometry.size());
    if (entities.empty()) return fail<BlockEditResult>("block: no entities selected");
    if (name.empty()) return fail<BlockEditResult>("block: the name must not be empty");
    std::set<int> moved;
    for (SketchEntityId e : entities) {
        if (e < 1 || e > static_cast<SketchEntityId>(ng)) return fail<BlockEditResult>("block: no sketch entity " + std::to_string(e));
        const SketchGeometryDef& g = data.geometry[e - 1];
        const std::string where = "block: sketch entity " + std::to_string(e) + " (" + toString(g.type) + ")";
        switch (g.type) {
            case SketchGeometryType::Line:
            case SketchGeometryType::Circle:
            case SketchGeometryType::Arc:
            case SketchGeometryType::Ellipse:
            case SketchGeometryType::EllipticalArc:
            case SketchGeometryType::BSpline: break;
            default:
                return fail<BlockEditResult>(where + " cannot be put in a block (lines, circles, arcs, ellipses and B-splines can)");
        }
        if (g.projection >= 0) return fail<BlockEditResult>(where + " is a projection of the model and cannot be put in a block");
        moved.insert(static_cast<int>(e) - 1);
    }
    std::set<int> movedPoints;
    for (int gi : moved) {
        SketchGeometryDef g = data.geometry[static_cast<std::size_t>(gi)];
        for (int* f : pointFields(g)) {
            if (*f < 0) continue;
            if (*f >= np) return fail<BlockEditResult>("block: sketch entity " + std::to_string(gi + 1) + " uses a missing point");
            if (data.points[static_cast<std::size_t>(*f)].fixed || sys.pinned[static_cast<std::size_t>(*f)]) {
                return fail<BlockEditResult>("block: point " + std::to_string(*f) + " of entity " + std::to_string(gi + 1) +
                                             " is fixed; a block moves as a whole");
            }
            movedPoints.insert(*f);
        }
    }
    for (int gi = 0; gi < ng; ++gi) {
        if (moved.count(gi)) continue;
        SketchGeometryDef g = data.geometry[static_cast<std::size_t>(gi)];
        for (int* f : pointFields(g)) {
            if (*f >= 0 && movedPoints.count(*f)) {
                return fail<BlockEditResult>("block: point " + std::to_string(*f) + " is shared by entity " + std::to_string(gi + 1) +
                                             ", which is not selected");
            }
        }
    }
    // Constraints: inside the selection -> dropped; across the border -> error.
    std::set<int> dropped;
    for (std::size_t i = 0; i < data.constraints.size(); ++i) {
        const SketchConstraintDef& c = data.constraints[i];
        const ConstraintOperands ops = sketchConstraintOperands(c.type);
        const int v[3] = {c.a, c.b, c.c};
        const OperandKind kinds[3] = {ops.a, ops.b, ops.c};
        int inside = 0, outside = 0;
        for (int j = 0; j < 3; ++j) {
            if (kinds[j] == OperandKind::Point) {
                (movedPoints.count(v[j]) ? inside : outside)++;
            } else if (kinds[j] == OperandKind::Entity) {
                (v[j] >= 1 && moved.count(v[j] - 1) ? inside : outside)++;
            }
        }
        if (inside == 0) continue;
        if (outside > 0) {
            return fail<BlockEditResult>("block: constraint " + std::to_string(i + 1) + " (" + toString(c.type) +
                                         ") ties the selection to other entities; remove it or select the other entities too");
        }
        dropped.insert(static_cast<int>(i));
    }
    // OffsetDistance constraints elsewhere must not use a dropped master.
    for (std::size_t i = 0; i < data.constraints.size(); ++i) {
        const SketchConstraintDef& c = data.constraints[i];
        if (c.type == SketchConstraintType::OffsetDistance && c.c >= 1 && dropped.count(c.c - 1) && !dropped.count(static_cast<int>(i))) {
            return fail<BlockEditResult>("block: constraint " + std::to_string(i + 1) + " takes its value from a constraint inside the block");
        }
    }

    // Origin and local points.
    const auto& sk = sys.bs.sketch();
    Point2 o{0, 0};
    if (origin) {
        o = *origin;
    } else {
        const int first = *movedPoints.begin();
        const auto p = sk.point(sys.point(first));
        o = {p.x, p.y};
    }
    BlockEditResult out;
    SketchBlockDef block;
    block.name = name;
    std::map<int, int> local;
    for (int p : movedPoints) {
        const auto q = sk.point(sys.point(p));
        local[p] = static_cast<int>(block.points.size());
        block.points.push_back({num(q.x - o.x), num(q.y - o.y), false});
    }
    for (int gi : moved) {
        SketchGeometryDef g = data.geometry[static_cast<std::size_t>(gi)];
        for (int* f : pointFields(g)) {
            if (*f >= 0) *f = local.at(*f);
        }
        const auto& e = sys.entity(gi + 1);
        using K = BoundSketch::EntityKind;
        if (e.kind == K::Circle) g.radius = num(sk.circle(e.circle).radius);
        if (e.kind == K::Ellipse) g.radius = num(sk.ellipse(e.geo.id).minor_radius);
        if (e.kind == K::EllipticalArc) g.radius = num(sk.ellipse_arc(e.geo.id).minor_radius);
        if (e.kind == K::Arc) g.counterClockwise = e.counterClockwise;
        block.geometry.push_back(std::move(g));
    }
    auto erased = eraseFromSketch(data, movedPoints, moved, dropped);
    if (!erased) return erased.error();
    out.data = std::move(erased).value();
    out.data.blocks.push_back(std::move(block));
    out.block = static_cast<int>(out.data.blocks.size()) - 1;
    out.data.points.push_back({num(o.x), num(o.y), false});
    out.originPoint = static_cast<int>(out.data.points.size()) - 1;
    SketchGeometryDef inst;
    inst.type = SketchGeometryType::BlockInstance;
    inst.block = out.block;
    inst.center = out.originPoint;
    out.data.geometry.push_back(std::move(inst));
    out.entity = static_cast<SketchEntityId>(out.data.geometry.size());
    out.droppedConstraints = static_cast<int>(dropped.size());
    return out;
}

Result<BlockEditResult> insertSketchBlock(const SketchData& data, int block, Point2 at, double angle, double scale) {
    if (block < 0 || static_cast<std::size_t>(block) >= data.blocks.size()) {
        return fail<BlockEditResult>("insert block: block " + std::to_string(block) + " does not exist");
    }
    if (!(scale > 0) || !std::isfinite(scale) || !std::isfinite(angle) || !std::isfinite(at.x) || !std::isfinite(at.y)) {
        return fail<BlockEditResult>("insert block: the position, the angle and the scale (> 0) must be finite numbers");
    }
    BlockEditResult out;
    out.data = data;
    out.data.points.push_back({num(at.x), num(at.y), false});
    out.originPoint = static_cast<int>(out.data.points.size()) - 1;
    SketchGeometryDef inst;
    inst.type = SketchGeometryType::BlockInstance;
    inst.block = block;
    inst.center = out.originPoint;
    inst.angle = num(angle);
    inst.scale = num(scale);
    out.data.geometry.push_back(std::move(inst));
    out.entity = static_cast<SketchEntityId>(out.data.geometry.size());
    out.block = block;
    return out;
}

Result<BlockEditResult> explodeSketchBlock(const SketchData& data, const SketchSystem& sys, SketchEntityId instance) {
    using R = Result<BlockEditResult>;
    if (instance < 1 || instance > data.geometry.size()) return fail<BlockEditResult>("explode: no sketch entity " + std::to_string(instance));
    const SketchGeometryDef& def = data.geometry[instance - 1];
    if (def.type != SketchGeometryType::BlockInstance) {
        return fail<BlockEditResult>("explode: sketch entity " + std::to_string(instance) + " (" + toString(def.type) + ") is not a block instance");
    }
    if (def.block < 0 || static_cast<std::size_t>(def.block) >= data.blocks.size()) return fail<BlockEditResult>("explode: the block does not exist");
    const SketchBlockDef& blk = data.blocks[static_cast<std::size_t>(def.block)];
    const int base = static_cast<int>(instance) * kSketchGroupBase;
    const auto& sk = sys.bs.sketch();
    SketchData work = data;
    BlockEditResult out;
    std::map<int, int> newPoint;
    for (std::size_t j = 0; j < blk.points.size(); ++j) {
        const auto q = sk.point(sys.point(base + static_cast<int>(j)));
        work.points.push_back({num(q.x), num(q.y), false});
        newPoint[base + static_cast<int>(j)] = static_cast<int>(work.points.size()) - 1;
        out.points.push_back(static_cast<int>(work.points.size()) - 1);
    }
    std::map<int, int> newEntity;
    using K = BoundSketch::EntityKind;
    for (std::size_t k = 0; k < blk.geometry.size(); ++k) {
        SketchGeometryDef g = blk.geometry[k];
        for (int* f : pointFields(g)) {
            if (*f >= 0) *f = out.points.at(static_cast<std::size_t>(*f));
        }
        const auto& e = sys.entity(base + static_cast<int>(k) + 1);
        if (e.kind == K::Circle) g.radius = num(sk.circle(e.circle).radius);
        if (e.kind == K::Ellipse) g.radius = num(sk.ellipse(e.geo.id).minor_radius);
        if (e.kind == K::EllipticalArc) g.radius = num(sk.ellipse_arc(e.geo.id).minor_radius);
        g.construction = g.construction || def.construction;
        work.geometry.push_back(std::move(g));
        newEntity[base + static_cast<int>(k) + 1] = static_cast<int>(work.geometry.size());
        out.created.push_back(static_cast<SketchEntityId>(work.geometry.size()));
    }
    // Constraints that referenced the instance move to the new entities and points.
    for (std::size_t i = 0; i < work.constraints.size(); ++i) {
        SketchConstraintDef& c = work.constraints[i];
        const ConstraintOperands ops = sketchConstraintOperands(c.type);
        int* slot[3] = {&c.a, &c.b, &c.c};
        const OperandKind kinds[3] = {ops.a, ops.b, ops.c};
        for (int j = 0; j < 3; ++j) {
            const auto& table = kinds[j] == OperandKind::Point ? newPoint : newEntity;
            if (kinds[j] != OperandKind::Point && kinds[j] != OperandKind::Entity) continue;
            if (auto it = table.find(*slot[j]); it != table.end()) *slot[j] = it->second;
        }
    }
    auto erased = eraseFromSketch(work, {}, {static_cast<int>(instance) - 1}, {});
    if (!erased) return erased.error();
    out.data = std::move(erased).value();
    out.block = def.block;
    for (auto& e : out.created) e -= 1;  // the instance entity (a lower number) is gone
    out.entity = out.created.empty() ? 0 : out.created.front();
    return out;
}

}  // namespace bendcore::modeling
