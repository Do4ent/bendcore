// Component patterns of level 2: along a curve, chain, by sketch points, by table, skipped
// instances and splitting a pattern into independent components
// (docs/assembly/ASSEMBLY_DOCUMENT.md, sections 5.1-5.4).

#include "curve_path.hpp"
#include "patterns_internal.hpp"

#include <BRep_Tool.hxx>
#include <TopoDS.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status ok() { return std::monostate{}; }

Status bad(std::string message) { return Status::failure(ErrorCode::InvalidInput, std::move(message)); }

bool finite(const Vec3& v) { return v.allFinite(); }

Status checkCurve(const PatternCurve& curve) {
    if (curve.edge) {
        if (curve.edge->path.empty()) return bad("pattern curve edge has an empty occurrence path");
        if (curve.edge->element.kind != ElementKind::Edge) return bad("pattern curve reference must be an edge");
    } else if (curve.segments.empty()) {
        return bad("pattern curve needs segments or an edge");
    }
    for (const CurveSegment& s : curve.segments)
        if (!finite(s.p0) || !finite(s.p1) || !finite(s.center) || !finite(s.axis) || !std::isfinite(s.sweep))
            return bad("pattern curve segment is not finite");
    if (curve.normal && !finite(*curve.normal)) return bad("pattern curve normal must be finite");
    return ok();
}

Transform rotationOnly(const Mat3& R) {
    Transform t;
    t.rotation = Quat(R);
    t.rotation.normalize();
    return t;
}

}  // namespace

const std::vector<std::string>& patternSkipKeys(const PatternSpec& spec) { return skipOf(spec); }

Status checkLevel2(const PatternSpec& spec) {
    if (const auto* c = std::get_if<CurvePatternSpec>(&spec)) {
        if (auto s = checkCurve(c->curve); !s) return s;
        if (c->count < 2) return bad("curve pattern needs count >= 2");
        if (!std::isfinite(c->step) || c->step < 0.0) return bad("curve pattern step must be finite and non-negative (0 = even spacing)");
        if (!std::isfinite(c->offset) || c->offset < 0.0) return bad("curve pattern offset must be finite and non-negative");
    } else if (const auto* ch = std::get_if<ChainPatternSpec>(&spec)) {
        if (auto s = checkCurve(ch->curve); !s) return s;
        if (ch->count < 0) return bad("chain pattern count must not be negative");
        if (!std::isfinite(ch->pitch) || ch->pitch < 0.0) return bad("chain pattern pitch must be finite and non-negative");
        if (ch->count == 0 && ch->pitch == 0.0) return bad("chain pattern needs a pitch or a count of links");
        if (!std::isfinite(ch->offset) || ch->offset < 0.0) return bad("chain pattern offset must be finite and non-negative");
        if (!std::isfinite(ch->alternateAngle)) return bad("chain pattern alternate angle must be finite");
    } else if (const auto* p = std::get_if<PointsPatternSpec>(&spec)) {
        if (p->points.empty()) return bad("points pattern needs at least one point");
        for (const PatternPoint& pt : p->points) {
            if (!finite(pt.position)) return bad("pattern point must be finite");
            if (pt.vertex && (pt.vertex->path.empty() || pt.vertex->element.kind != ElementKind::Vertex))
                return bad("pattern point reference must be a vertex");
        }
        if (p->anchor && !finite(*p->anchor)) return bad("pattern anchor must be finite");
    } else if (const auto* t = std::get_if<TablePatternSpec>(&spec)) {
        if (t->rows.empty()) return bad("table pattern needs at least one row");
        std::set<std::string> keys;
        for (std::size_t i = 0; i < t->rows.size(); ++i) {
            const TableRow& r = t->rows[i];
            if (!finite(r.position) || !finite(r.rotationDegrees)) return bad("table row " + std::to_string(i + 1) + " is not finite");
            const std::string key = r.key.empty() ? "r" + std::to_string(i) : r.key;
            if (!keys.insert(key).second) return bad("table pattern key '" + key + "' is repeated");
        }
        if (t->anchor && !finite(*t->anchor)) return bad("pattern anchor must be finite");
    }
    return ok();
}

Result<std::vector<AssemblyDocument::PatternMember>> AssemblyDocument::computeLevel2Members(
    const ComponentPattern& pattern) const {
    std::vector<PatternMember> out;
    const Occurrence* seed = findOccurrence(pattern.seed);
    if (!seed) return Error{ErrorCode::InvalidInput, "pattern seed no longer exists"};
    Transform ref = Transform::identity();
    if (pattern.reference) {
        const Occurrence* r = findOccurrence(*pattern.reference);
        if (!r) return Error{ErrorCode::InvalidInput, "pattern reference no longer exists"};
        ref = r->placement;
    }
    const Transform refInv = ref.inverse();

    const auto pathOf = [&](const PatternCurve& curve) -> Result<CurvePath> {
        if (curve.edge) {
            GeometryRef e = *curve.edge;
            auto shape = worldElementOf(e);
            if (!shape) return Error{shape.error().code, "pattern curve edge: " + shape.error().message};
            return CurvePath::fromEdge(shape.value(), refInv, curve.normal);
        }
        return CurvePath::fromSegments(curve.segments, curve.normal);
    };

    // Positions of the members along the curve: s_k = offset + k·step.
    const auto alongCurve = [&](const CurvePath& path, double offset, double step, int count, bool orient,
                                double alternate, bool chain) -> Status {
        const double L = path.length();
        const double eps = 1e-9 * std::max(1.0, L);
        if (offset > L + eps) return bad("pattern offset " + std::to_string(offset) + " mm exceeds the curve length " + std::to_string(L) + " mm");
        const Transform f0 = path.frame(offset);
        const Transform f0Inv = f0.inverse();
        for (int k = 1; k < count; ++k) {
            double s = offset + k * step;
            if (path.closed()) {
                s = std::fmod(s, L);
            } else if (s > L + eps) {
                return bad("the curve is too short: instance " + std::to_string(k) + " would be at " + std::to_string(s) +
                           " mm of " + std::to_string(L) + " mm");
            }
            Transform fk = path.frame(s);
            if (chain && (k % 2 == 1) && alternate != 0.0) {
                Transform extra;
                extra.rotation = Quat(Eigen::AngleAxisd(alternate, Vec3::UnitX()));
                fk = fk * extra;
            }
            Transform lk;
            if (orient) {
                lk = fk * f0Inv;
            } else {
                lk = Transform::fromTranslation(fk.position - f0.position);
            }
            out.push_back({std::to_string(k), lk});
        }
        return ok();
    };

    if (const auto* c = std::get_if<CurvePatternSpec>(&pattern.spec)) {
        auto path = pathOf(c->curve);
        if (!path) return path.error();
        const double L = path.value().length();
        double step = c->step;
        if (step == 0.0) {
            if (path.value().closed()) step = L / c->count;
            else step = (L - c->offset) / (c->count - 1);
            if (!(step > 0.0)) return Error{ErrorCode::InvalidInput, "pattern offset leaves no room on the curve"};
        } else if (path.value().closed() && c->count * step > L * (1.0 + 1e-9)) {
            return Error{ErrorCode::InvalidInput, "instances overlap: " + std::to_string(c->count) + " × " + std::to_string(step) +
                                                      " mm exceeds the closed curve length " + std::to_string(L) + " mm"};
        }
        if (auto s = alongCurve(path.value(), c->offset, step, c->count, c->orient, 0.0, false); !s) return s.error();
        return out;
    }
    if (const auto* ch = std::get_if<ChainPatternSpec>(&pattern.spec)) {
        auto path = pathOf(ch->curve);
        if (!path) return path.error();
        if (!path.value().closed()) return Error{ErrorCode::InvalidInput, "a chain needs a closed curve"};
        const double L = path.value().length();
        int n = ch->count;
        double step = 0.0;
        if (ch->pitch > 0.0) {
            const int byPitch = static_cast<int>(std::lround(L / ch->pitch));
            if (byPitch < 2 || std::abs(L - byPitch * ch->pitch) > 1e-6 * std::max(1.0, L))
                return Error{ErrorCode::InvalidInput, "the curve length " + std::to_string(L) + " mm is not a multiple of the pitch " +
                                                          std::to_string(ch->pitch) + " mm (nearest: " + std::to_string(byPitch) + " links)"};
            if (n > 0 && n != byPitch)
                return Error{ErrorCode::InvalidInput, "the pitch gives " + std::to_string(byPitch) + " links, not " + std::to_string(n)};
            n = byPitch;
            step = ch->pitch;
        } else {
            if (n < 2) return Error{ErrorCode::InvalidInput, "a chain needs at least two links"};
            step = L / n;
        }
        if (auto s = alongCurve(path.value(), ch->offset, step, n, true, ch->alternateAngle, true); !s) return s.error();
        return out;
    }

    // Points and table: the anchor of the seed is moved to the point (rotated about the anchor).
    const Vec3 anchorDefault = refInv.applyToPoint(seed->placement.position);
    if (const auto* p = std::get_if<PointsPatternSpec>(&pattern.spec)) {
        const Vec3 anchor = p->anchor.value_or(anchorDefault);
        for (std::size_t i = 0; i < p->points.size(); ++i) {
            Vec3 pos = p->points[i].position;
            if (p->points[i].vertex) {
                auto shape = worldElementOf(*p->points[i].vertex);
                if (!shape) return Error{shape.error().code, "pattern point " + std::to_string(i + 1) + ": " + shape.error().message};
                const gp_Pnt g = BRep_Tool::Pnt(TopoDS::Vertex(shape.value()));
                pos = refInv.applyToPoint(Vec3(g.X(), g.Y(), g.Z()));
            }
            const Vec3 delta = pos - anchor;
            if (delta.norm() < 1e-9) continue;  // the seed itself
            out.push_back({"p" + std::to_string(i), Transform::fromTranslation(delta)});
        }
        return out;
    }
    const auto& t = std::get<TablePatternSpec>(pattern.spec);
    const Vec3 anchor = t.anchor.value_or(anchorDefault);
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    for (std::size_t i = 0; i < t.rows.size(); ++i) {
        const TableRow& r = t.rows[i];
        const Mat3 R = (Eigen::AngleAxisd(r.rotationDegrees.z() * kDeg, Vec3::UnitZ()) *
                        Eigen::AngleAxisd(r.rotationDegrees.y() * kDeg, Vec3::UnitY()) *
                        Eigen::AngleAxisd(r.rotationDegrees.x() * kDeg, Vec3::UnitX()))
                           .toRotationMatrix();
        Transform l = rotationOnly(R);
        l.position = r.position - R * anchor;
        out.push_back({r.key.empty() ? "r" + std::to_string(i) : r.key, l});
    }
    return out;
}

Result<PatternId> AssemblyDocument::addCurvePattern(const CurvePatternSpec& spec) {
    PatternSpec v = spec;
    if (auto s = checkLevel2(v); !s) return s.error();
    return addPattern(PatternKind::Curve, spec.seed, spec.reference, std::move(v));
}

Result<PatternId> AssemblyDocument::addChainPattern(const ChainPatternSpec& spec) {
    PatternSpec v = spec;
    if (auto s = checkLevel2(v); !s) return s.error();
    return addPattern(PatternKind::Chain, spec.seed, spec.reference, std::move(v));
}

Result<PatternId> AssemblyDocument::addPointsPattern(const PointsPatternSpec& spec) {
    PatternSpec v = spec;
    if (auto s = checkLevel2(v); !s) return s.error();
    return addPattern(PatternKind::Points, spec.seed, spec.reference, std::move(v));
}

Result<PatternId> AssemblyDocument::addTablePattern(const TablePatternSpec& spec) {
    PatternSpec v = spec;
    if (auto s = checkLevel2(v); !s) return s.error();
    return addPattern(PatternKind::Table, spec.seed, spec.reference, std::move(v));
}

Status AssemblyDocument::setPatternSkip(PatternId id, const std::vector<std::string>& skipKeys) {
    auto it = std::find_if(patterns_.begin(), patterns_.end(), [&](const ComponentPattern& p) { return p.id == id; });
    if (it == patterns_.end()) return bad("unknown pattern " + std::to_string(id));
    for (const std::string& k : skipKeys)
        if (std::find(it->memberKeys.begin(), it->memberKeys.end(), k) == it->memberKeys.end())
            return bad("pattern " + std::to_string(id) + " has no member '" + k + "'");
    PatternSpec next = it->spec;
    std::visit([&](auto& s) { s.skip = skipKeys; }, next);
    return editPattern(id, std::move(next));
}

Result<std::vector<OccurrenceId>> AssemblyDocument::explodePattern(PatternId id) {
    auto it = std::find_if(patterns_.begin(), patterns_.end(), [&](const ComponentPattern& p) { return p.id == id; });
    if (it == patterns_.end()) return Error{ErrorCode::InvalidInput, "unknown pattern " + std::to_string(id)};
    // Mate references through instances stay valid: they keep the occurrence in path[0] and lose
    // the pattern key (the occurrence is now an ordinary component).
    const std::vector<OccurrenceId> instances = it->instances;
    for (OccurrenceId occ : instances)
        if (Occurrence* o = findOccurrenceMutable(occ)) o->pattern.reset();
    for (DocumentMate& m : mates_)
        for (std::size_t k = 0; k < m.spec.sideCount(); ++k) {
            GeometryRef& r = m.spec.side(k);
            if (r.instance && r.instance->pattern == id) r.instance.reset();
        }
    patterns_.erase(it);
    refreshInstanceRefs();
    return instances;
}

}  // namespace bendcore::assembly_v2
