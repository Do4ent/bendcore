// Frames: members along straight segments, joints (miter, butt, overlap), trimming and extending,
// cut list (docs/modeling/FRAMES.md).

#include <bendcore/modeling/frame.hpp>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepClass3d.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepTools.hxx>
#include <BRepOffsetAPI_MakeOffset.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Solid.hxx>
#include <BRep_Builder.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Lin.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <set>

namespace bendcore::modeling {

namespace {

constexpr double kDeg = 180.0 / std::numbers::pi;

std::string num(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

double volumeOf(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

std::vector<TopoDS_Solid> solidsOf(const TopoDS_Shape& s) {
    std::vector<TopoDS_Solid> out;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) out.push_back(TopoDS::Solid(ex.Current()));
    return out;
}

// The solid of a boolean result; several pieces are an error for the caller to word.
Result<TopoDS_Shape> oneSolid(const TopoDS_Shape& s, const std::string& what) {
    auto solids = solidsOf(s);
    if (solids.empty()) return Error{ErrorCode::OperationFailed, what + ": nothing is left of the member"};
    // Slivers left by the rounded corners of two profiles are dropped; a real split is an error.
    std::size_t big = 0;
    double total = 0.0, best = -1.0;
    for (std::size_t i = 0; i < solids.size(); ++i) {
        const double v = std::abs(volumeOf(solids[i]));
        total += v;
        if (v > best) {
            best = v;
            big = i;
        }
    }
    if (total - best > 0.01 * total) return Error{ErrorCode::OperationFailed, what + ": the member splits into " + std::to_string(solids.size()) + " pieces"};
    return TopoDS_Shape(solids[big]);
}

Result<TopoDS_Shape> cut(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    BRepAlgoAPI_Cut op(a, b);
    if (!op.IsDone() || op.HasErrors()) return Error{ErrorCode::OperationFailed, "boolean cut of a member failed"};
    return op.Shape();
}

// Removes the region (x - p) . n > 0 from a shape. `big` is larger than the model.
Result<TopoDS_Shape> removeSide(const TopoDS_Shape& s, const gp_Pnt& p, const gp_Dir& n, double big) {
    const gp_Ax2 ax(p, n);
    const gp_Pnt corner = p.Translated(gp_Vec(ax.XDirection()) * (-big)).Translated(gp_Vec(ax.YDirection()) * (-big));
    BRepPrimAPI_MakeBox box(gp_Ax2(corner, n, ax.XDirection()), 2 * big, 2 * big, big);
    return cut(s, box.Shape());
}

// Section frame of a member: the local system has the origin at the segment start, z along the segment.
gp_Trsf localToGlobal(const FrameMember& m) {
    gp_Trsf t;
    t.SetTransformation(gp_Ax3(m.origin, m.direction, m.xdir), gp_Ax3());
    return t;
}

TopoDS_Shape transformed(const TopoDS_Shape& s, const gp_Trsf& t) { return BRepBuilderAPI_Transform(s, t, true).Shape(); }

// Extent of a shape along the axis of a member, measured from the segment start.
std::pair<double, double> axialExtent(const FrameMember& m, const TopoDS_Shape& s) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(transformed(s, localToGlobal(m).Inverted()), box, false, false);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return {z0, z1};
}

gp_Dir unit(const gp_Vec& v) { return gp_Dir(v); }

struct Plane {
    gp_Pnt p;
    gp_Dir n;  // the member keeps the side where (x - p) . n >= 0
};

struct EndPlan {
    std::string kind = "square";
    double angle = 0.0;
    double ext = 0.0;
    std::vector<Plane> cuts;
    std::vector<int> subtract;  // members whose body is removed from this one
    double gap = 0.0;
};

struct Work {
    FrameMember m;
    TopoDS_Face localSection;  // in the local system, z = 0
    double diag = 0.0;
    EndPlan end[2];
    TopoDS_Shape raw, grown;
};

gp_Pnt endPoint(const Work& w, int e) { return e == 0 ? w.m.origin : w.m.origin.Translated(gp_Vec(w.m.direction) * w.m.axisLength); }
gp_Dir outward(const Work& w, int e) { return e == 0 ? w.m.direction : w.m.direction.Reversed(); }

// The solid of a member's section; `filled` drops the holes (the envelope that a butting member is cut to).
TopoDS_Shape prism(const Work& w, double ext0, double ext1, double offset, bool filled) {
    TopoDS_Face section = w.localSection;
    if (filled || offset > 0) {
        BRepBuilderAPI_MakeFace outer(BRepTools::OuterWire(section), true);
        if (outer.IsDone()) section = outer.Face();
    }
    if (offset > 0) {
        BRepOffsetAPI_MakeOffset off(section, GeomAbs_Intersection);
        off.Perform(offset);
        if (off.IsDone()) {
            TopExp_Explorer ex(off.Shape(), TopAbs_WIRE);
            if (ex.More()) {
                // The offset of a face: the outer wire of the grown outline (holes are not needed to cut).
                BRepBuilderAPI_MakeFace f(TopoDS::Wire(ex.Current()), true);
                if (f.IsDone()) section = f.Face();
            }
        }
    }
    gp_Trsf lift;
    lift.SetTranslation(gp_Vec(0, 0, -ext0));
    TopoDS_Shape base = transformed(section, lift);
    TopoDS_Shape solid = BRepPrimAPI_MakePrism(base, gp_Vec(0, 0, w.m.axisLength + ext0 + ext1)).Shape();
    if (volumeOf(solid) < 0) solid.Reverse();
    return transformed(solid, localToGlobal(w.m));
}

struct Incidence {
    int member;
    int end;
};

double lateral(const TopoDS_Face& f) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(f, box, false, false);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
}

// Section of a profile choice in the local system of a member: anchor on the axis, mirrored, turned.
Result<TopoDS_Face> localSectionOf(const FrameProfileChoice& c, double* tableMass) {
    auto st = findProfileStandard(c.standard);
    if (!st) return st.error();
    auto size = findProfileSize(c.standard, c.designation);
    if (!size) return size.error();
    auto sec = profileSection(*st.value(), size.value());
    if (!sec) return sec.error();
    auto anchor = profileAnchor(sec.value(), c.anchor);
    if (!anchor) return anchor.error();
    gp_Trsf shift;
    shift.SetTranslation(gp_Vec(-anchor.value().first, -anchor.value().second, 0));
    TopoDS_Shape face = transformed(sec.value(), shift);
    if (c.mirror) {
        gp_Trsf mir;
        mir.SetMirror(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)));
        face = transformed(face, mir);
    }
    if (c.rotation != 0.0) {
        gp_Trsf rot;
        rot.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), c.rotation);
        face = transformed(face, rot);
    }
    if (tableMass) *tableMass = size.value().mass;
    return TopoDS::Face(face);
}

}  // namespace

void measureMember(FrameMember& m) {
    if (m.solid.IsNull()) return;
    const auto ext = axialExtent(m, m.solid);
    m.length = ext.second - ext.first;
    m.mass = volumeOf(m.solid) * kFrameSteelDensity * 1e-9;
}

Result<FrameResult> buildFrame(const std::vector<FrameSegment>& segments, const FrameSettings& settings) {
    using R = Result<FrameResult>;
    try {
        if (segments.empty()) return R::failure(ErrorCode::InvalidInput, "the frame has no segments");
        const int n = static_cast<int>(segments.size());
        // Groups.
        std::vector<int> groupOf(static_cast<std::size_t>(n), -1);
        for (std::size_t g = 0; g < settings.groups.size(); ++g)
            for (int s : settings.groups[g].segments) {
                if (s < 1 || s > n)
                    return R::failure(ErrorCode::InvalidInput, "group '" + settings.groups[g].name + "' names segment " + std::to_string(s) +
                                                                 " but the frame has " + std::to_string(n));
                if (groupOf[static_cast<std::size_t>(s - 1)] >= 0)
                    return R::failure(ErrorCode::InvalidInput, "segment " + std::to_string(s) + " is in two groups");
                groupOf[static_cast<std::size_t>(s - 1)] = static_cast<int>(g);
            }
        double scale = 1.0;
        for (const auto& s : segments) scale = std::max({scale, s.p0.Distance(gp_Pnt(0, 0, 0)), s.p1.Distance(gp_Pnt(0, 0, 0))});
        const double tol = 1e-6 * scale;

        std::vector<Work> work(static_cast<std::size_t>(n));
        FrameResult result;
        for (int i = 0; i < n; ++i) {
            Work& w = work[static_cast<std::size_t>(i)];
            FrameMember& m = w.m;
            m.segment = i + 1;
            const auto& seg = segments[static_cast<std::size_t>(i)];
            const gp_Vec v(seg.p0, seg.p1);
            m.axisLength = v.Magnitude();
            if (m.axisLength < tol) return R::failure(ErrorCode::InvalidInput, "segment " + std::to_string(i + 1) + " has zero length");
            m.origin = seg.p0;
            m.direction = unit(v);
            m.profile = groupOf[static_cast<std::size_t>(i)] >= 0 ? settings.groups[static_cast<std::size_t>(groupOf[static_cast<std::size_t>(i)])].profile
                                                                  : settings.profile;
            const gp_Dir ref = std::abs(m.direction.Z()) > 0.9999 ? gp_Dir(0, 1, 0) : gp_Dir(0, 0, 1);
            gp_Vec y = gp_Vec(ref) - gp_Vec(m.direction) * gp_Vec(ref).Dot(gp_Vec(m.direction));
            const gp_Dir ydir = unit(y);
            m.xdir = unit(gp_Vec(ydir).Crossed(gp_Vec(m.direction)));

            auto sec = localSectionOf(m.profile, &m.tableMassPerMeter);
            if (!sec) return R::failure(sec.error().code, "segment " + std::to_string(i + 1) + ": " + sec.error().message);
            w.localSection = sec.value();
            // The section must face +z so that the prism along +z is a solid with positive volume.
            w.diag = lateral(w.localSection);
            m.area = profileArea(w.localSection);
            m.massPerMeter = m.area * kFrameSteelDensity * 1e-6;
        }

        // Vertices: clusters of segment ends.
        struct Vertex {
            gp_Pnt p;
            std::vector<Incidence> inc;
        };
        std::vector<Vertex> vertices;
        for (int i = 0; i < n; ++i)
            for (int e = 0; e < 2; ++e) {
                const gp_Pnt p = endPoint(work[static_cast<std::size_t>(i)], e);
                Vertex* found = nullptr;
                for (auto& v : vertices)
                    if (v.p.Distance(p) <= tol) found = &v;
                if (!found) {
                    vertices.push_back({p, {}});
                    found = &vertices.back();
                }
                found->inc.push_back({i, e});
            }

        auto lookupJoint = [&](int a, int b) -> const FrameJoint* {
            for (const auto& j : settings.joints)
                if ((j.a == a && j.b == b) || (j.a == b && j.b == a)) return &j;
            return nullptr;
        };
        for (const auto& j : settings.joints) {
            if (j.a < 1 || j.a > n || j.b < 1 || j.b > n || j.a == j.b)
                return R::failure(ErrorCode::InvalidInput, "joint of segments " + std::to_string(j.a) + " and " + std::to_string(j.b) + " is not valid");
            if (j.type != "miter" && j.type != "butt" && j.type != "overlap")
                return R::failure(ErrorCode::InvalidInput, "joint type '" + j.type + "' is unknown: use miter, butt or overlap");
        }
        if (settings.joint != "miter" && settings.joint != "butt" && settings.joint != "overlap")
            return R::failure(ErrorCode::InvalidInput, "joint type '" + settings.joint + "' is unknown: use miter, butt or overlap");
        if (!(settings.gap >= 0.0)) return R::failure(ErrorCode::InvalidInput, "the joint gap must not be negative");

        int multiMiter = 0;
        for (const auto& v : vertices) {
            const int k = static_cast<int>(v.inc.size());
            if (k < 2) continue;
            std::string type = settings.joint;
            int continues = 0;
            std::vector<int> segs;
            for (const auto& in : v.inc) segs.push_back(work[static_cast<std::size_t>(in.member)].m.segment);
            // Overrides of the pairs that meet here.
            for (std::size_t x = 0; x < segs.size(); ++x)
                for (std::size_t y = x + 1; y < segs.size(); ++y)
                    if (const FrameJoint* j = lookupJoint(segs[x], segs[y])) {
                        type = j->type;
                        if (j->continues != 0) {
                            if (j->continues != j->a && j->continues != j->b)
                                return R::failure(ErrorCode::InvalidInput, "joint of segments " + std::to_string(j->a) + " and " + std::to_string(j->b) +
                                                                             ": the continuing segment must be one of them");
                            continues = j->continues;
                        }
                    }
            auto uOf = [&](const Incidence& in) { return outward(work[static_cast<std::size_t>(in.member)], in.end); };
            if (k == 2 && type == "miter") {
                const Incidence a = v.inc[0], b = v.inc[1];
                const gp_Dir ua = uOf(a), ub = uOf(b);
                if (ua.Angle(ub) < 1e-6)
                    return R::failure(ErrorCode::InvalidInput, "segments " + std::to_string(segs[0]) + " and " + std::to_string(segs[1]) + " run along each other");
                const gp_Dir nrm = unit(gp_Vec(ua) - gp_Vec(ub));
                for (int s = 0; s < 2; ++s) {
                    const Incidence& in = v.inc[static_cast<std::size_t>(s)];
                    Work& w = work[static_cast<std::size_t>(in.member)];
                    const double sign = s == 0 ? 1.0 : -1.0;
                    const gp_Dir nn = s == 0 ? nrm : nrm.Reversed();
                    const double c = std::abs(gp_Vec(nrm).Dot(gp_Vec(uOf(in))));
                    EndPlan& ep = w.end[in.end];
                    ep.kind = c > 1.0 - 1e-9 ? "square" : "miter";
                    ep.angle = std::acos(std::min(1.0, c)) * kDeg;
                    ep.cuts.push_back({v.p.Translated(gp_Vec(nrm) * (sign * settings.gap / 2.0)), nn});
                    ep.ext = w.diag * (std::sqrt(std::max(0.0, 1.0 - c * c)) / std::max(c, 0.05) + 1.0) + settings.gap;
                }
                continue;
            }
            // Butt and overlap, and any vertex of three or more members: a priority order, the first runs through.
            if (type == "miter") {
                type = "butt";
                ++multiMiter;
            }
            std::vector<Incidence> order = v.inc;
            std::stable_sort(order.begin(), order.end(), [&](const Incidence& x, const Incidence& y) {
                const int sx = work[static_cast<std::size_t>(x.member)].m.segment, sy = work[static_cast<std::size_t>(y.member)].m.segment;
                const bool cx = sx == continues, cy = sy == continues;
                if (cx != cy) return cx;
                return sx < sy;
            });
            for (std::size_t q = 0; q < order.size(); ++q) {
                Work& w = work[static_cast<std::size_t>(order[q].member)];
                EndPlan& ep = w.end[order[q].end];
                ep.gap = settings.gap;
                if (q == 0) {
                    ep.kind = "square";
                    continue;
                }
                // Angle between the member and the one it butts on: the cut is square when they are perpendicular.
                const gp_Dir u0 = uOf(order[0]), uq = uOf(order[q]);
                double phi = u0.Angle(uq) * kDeg;
                if (phi > 90.0) phi = 180.0 - phi;
                if (phi < 1e-6) return R::failure(ErrorCode::InvalidInput, "segments " + std::to_string(work[static_cast<std::size_t>(order[0].member)].m.segment) +
                                                                             " and " + std::to_string(w.m.segment) + " run along each other");
                ep.kind = type;
                ep.angle = type == "overlap" ? 0.0 : std::abs(90.0 - phi);
                if (type == "butt")
                    for (std::size_t p = 0; p < q; ++p) ep.subtract.push_back(order[p].member);
            }
            // The members that run through are extended to cover the outer faces of the ones that join them.
            for (std::size_t p = 0; p + 1 < order.size(); ++p) {
                Work& wp = work[static_cast<std::size_t>(order[p].member)];
                const gp_Dir up = uOf(order[p]);
                gp_Trsf toLocal;
                toLocal.SetTransformation(gp_Ax3(v.p, up.Reversed()), gp_Ax3());
                toLocal.Invert();
                double m = 0.0;
                for (std::size_t q = p + 1; q < order.size(); ++q) {
                    Work& wq = work[static_cast<std::size_t>(order[q].member)];
                    gp_Trsf place = localToGlobal(wq.m);
                    TopoDS_Shape sec = transformed(wq.localSection, place);
                    gp_Trsf move;
                    move.SetTranslation(gp_Vec(wq.m.origin, endPoint(wq, order[q].end)));
                    sec = transformed(sec, move);
                    Bnd_Box box;
                    BRepBndLib::AddOptimal(transformed(sec, toLocal), box, false, false);
                    double x0, y0, z0, x1, y1, z1;
                    box.Get(x0, y0, z0, x1, y1, z1);
                    m = std::max(m, z1);
                }
                wp.end[order[p].end].ext = std::max(wp.end[order[p].end].ext, m);
            }
        }
        if (multiMiter > 0)
            result.warnings.push_back(std::to_string(multiMiter) + " joint(s) of three or more members cannot be mitered: they are butt joints");

        // Raw prisms, then the cuts.
        double big = 0.0;
        for (const auto& w : work) big = std::max(big, w.m.axisLength + 4 * w.diag);
        big = 10.0 * big + 10.0 * scale;
        for (auto& w : work) {
            w.raw = prism(w, w.end[0].ext, w.end[1].ext, 0.0, false);
            w.grown = prism(w, w.end[0].ext, w.end[1].ext, settings.gap, true);
        }
        for (auto& w : work) {
            TopoDS_Shape s = w.raw;
            for (int e = 0; e < 2; ++e) {
                for (const auto& pl : w.end[e].cuts) {
                    auto r = removeSide(s, pl.p, pl.n.Reversed(), big);
                    if (!r) return R::failure(r.error().code, "segment " + std::to_string(w.m.segment) + ": " + r.error().message);
                    s = r.value();
                }
                for (int j : w.end[e].subtract) {
                    const Work& other = work[static_cast<std::size_t>(j)];
                    auto r = cut(s, other.grown);
                    if (!r) return R::failure(r.error().code, "segment " + std::to_string(w.m.segment) + ": " + r.error().message);
                    s = r.value();
                }
            }
            auto one = oneSolid(s, "segment " + std::to_string(w.m.segment));
            if (!one) return R::failure(one.error().code, one.error().message);
            w.m.solid = one.value();
            for (int e = 0; e < 2; ++e) {
                w.m.angle[e] = w.end[e].angle;
                w.m.endKind[e] = w.end[e].kind;
            }
            measureMember(w.m);
            if (!(w.m.mass > 0)) return R::failure(ErrorCode::OperationFailed, "segment " + std::to_string(w.m.segment) + ": the member has no volume");
            result.members.push_back(w.m);
        }
        groupCutList(result.members, result.rows);
        return result;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, std::string("frame: ") + f.GetMessageString());
    }
}

void groupCutList(std::vector<FrameMember>& members, std::vector<CutListRow>& rows) {
    rows.clear();
    std::map<std::string, std::size_t> byKey;
    for (auto& m : members) {
        // Two ends are an unordered pair: a member turned round is the same part.
        std::string e0 = m.endKind[0] + ":" + num(std::round(m.angle[0] * 100) / 100), e1 = m.endKind[1] + ":" + num(std::round(m.angle[1] * 100) / 100);
        if (e1 < e0) std::swap(e0, e1);
        const std::string key = m.profile.standard + "|" + m.profile.designation + "|" + num(std::round(m.length * 100) / 100) + "|" + e0 + "|" + e1;
        auto it = byKey.find(key);
        if (it == byKey.end()) {
            CutListRow row;
            row.position = static_cast<int>(rows.size()) + 1;
            row.standard = m.profile.standard;
            row.designation = m.profile.designation;
            row.length = m.length;
            const bool flip = m.angle[1] < m.angle[0];
            row.angle[0] = m.angle[flip ? 1 : 0];
            row.angle[1] = m.angle[flip ? 0 : 1];
            row.endKind[0] = m.endKind[flip ? 1 : 0];
            row.endKind[1] = m.endKind[flip ? 0 : 1];
            row.massEach = m.mass;
            rows.push_back(row);
            it = byKey.emplace(key, rows.size() - 1).first;
        }
        CutListRow& row = rows[it->second];
        ++row.quantity;
        row.massTotal += m.mass;
        row.segments.push_back(m.segment);
        m.position = row.position;
        m.index = row.quantity;
        m.bodyName = "Pos" + std::to_string(m.position) + "." + std::to_string(m.index);
        row.bodies.push_back(m.bodyName);
    }
}

void appendPartRows(FrameResult& frame) {
    frame.rows.erase(std::remove_if(frame.rows.begin(), frame.rows.end(), [](const CutListRow& r) { return r.kind != "member"; }), frame.rows.end());
    std::map<std::string, std::size_t> byKey;
    for (const auto& p : frame.parts) {
        const std::string key = p.kind + "|" + p.size + "|" + num(std::round(p.mass * 1e6) / 1e6);
        auto it = byKey.find(key);
        if (it == byKey.end()) {
            CutListRow row;
            row.kind = p.kind;
            row.position = static_cast<int>(frame.rows.size()) + 1;
            row.standard = p.kind;
            row.designation = p.size;
            row.massEach = p.mass;
            row.endKind[0] = row.endKind[1] = "square";
            frame.rows.push_back(row);
            it = byKey.emplace(key, frame.rows.size() - 1).first;
        }
        CutListRow& row = frame.rows[it->second];
        ++row.quantity;
        row.massTotal += p.mass;
        row.bodies.push_back(p.bodyName);
    }
}

std::string cutListCsv(const std::vector<CutListRow>& rows) {
    auto quote = [](const std::string& s) {
        if (s.find_first_of(",\"\n") == std::string::npos) return s;
        std::string o = "\"";
        for (char c : s) o += c == '"' ? std::string("\"\"") : std::string(1, c);
        return o + "\"";
    };
    auto fix = [](double v, int digits) {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "%.*f", digits, v);
        return std::string(buf);
    };
    std::string out = "Position,Standard,Designation,Length mm,Angle 1 deg,Angle 2 deg,Quantity,Mass each kg,Mass total kg,Bodies\n";
    for (const auto& r : rows) {
        std::string bodies;
        for (const auto& b : r.bodies) bodies += (bodies.empty() ? "" : " ") + b;
        out += std::to_string(r.position) + "," + quote(r.standard) + "," + quote(r.designation) + "," + fix(r.length, 2) + "," +
               fix(r.angle[0], 2) + "," + fix(r.angle[1], 2) + "," + std::to_string(r.quantity) + "," + fix(r.massEach, 3) + "," +
               fix(r.massTotal, 3) + "," + quote(bodies) + "\n";
    }
    return out;
}

// ---------------------------------------------------------------- trim and extend

// The tool without its inner cavities: a member is cut to the outer surface of a hollow profile.
TopoDS_Shape envelopeOf(const TopoDS_Shape& tool) {
    TopoDS_Compound c;
    BRep_Builder bb;
    bb.MakeCompound(c);
    bool any = false;
    for (const auto& so : solidsOf(tool)) {
        BRepBuilderAPI_MakeSolid ms(BRepClass3d::OuterShell(so));
        if (ms.IsDone() && volumeOf(ms.Solid()) > 0) {
            bb.Add(c, ms.Solid());
            any = true;
        }
    }
    return any ? TopoDS_Shape(c) : tool;
}

Result<TrimExtendResult> trimExtendMember(const FrameMember& m, const TopoDS_Shape& solid, const TrimExtendSpec& spec) {
    using R = Result<TrimExtendResult>;
    try {
        if (solid.IsNull()) return R::failure(ErrorCode::InvalidInput, "the member has no body");
        if (spec.end != "nearest" && spec.end != "start" && spec.end != "end")
            return R::failure(ErrorCode::InvalidInput, "end must be start, end or nearest");
        const gp_Pnt ends[2] = {m.origin, m.origin.Translated(gp_Vec(m.direction) * m.axisLength)};
        const auto ext = axialExtent(m, solid);
        const double big = 10.0 * (m.axisLength + std::abs(ext.first) + std::abs(ext.second)) + 1000.0;
        double sectionDiag = 0.0;
        {
            Bnd_Box box;
            BRepBndLib::AddOptimal(transformed(solid, localToGlobal(m).Inverted()), box, false, false);
            double x0, y0, z0, x1, y1, z1;
            box.Get(x0, y0, z0, x1, y1, z1);
            sectionDiag = std::hypot(x1 - x0, y1 - y0);
        }
        const gp_Lin axis(m.origin, m.direction);
        TopoDS_Shape tool;
        int end = 0;
        gp_Dir n;
        gp_Pnt through;
        double angle = 0.0;
        double hit = 0.0;  // axial coordinate where the axis meets the tool
        if (spec.usePlane) {
            n = spec.plane.Axis().Direction();
            through = spec.plane.Location();
            const double dn = gp_Vec(m.direction).Dot(gp_Vec(n));
            if (std::abs(dn) < 1e-9) return R::failure(ErrorCode::InvalidInput, "the axis of the member is parallel to the tool plane");
            hit = gp_Vec(m.origin, through).Dot(gp_Vec(n)) / dn;
            angle = std::acos(std::min(1.0, std::abs(dn))) * kDeg;
        } else {
            if (spec.tool.IsNull()) return R::failure(ErrorCode::InvalidInput, "the tool body is empty");
            tool = envelopeOf(spec.tool);
            IntCurvesFace_ShapeIntersector inter;
            inter.Load(tool, 1e-7);
            inter.Perform(axis, -big, big);
            if (inter.NbPnt() == 0) return R::failure(ErrorCode::InvalidInput, "the axis of the member does not meet the tool body");
            // The hit nearest to the chosen end.
            int pick = -1;
            double best = 1e300;
            const double target = spec.end == "start" ? 0.0 : spec.end == "end" ? m.axisLength : -1.0;
            for (int i = 1; i <= inter.NbPnt(); ++i) {
                const double w = inter.WParameter(i);
                const double d = target >= 0 ? std::abs(w - target) : std::min(std::abs(w), std::abs(w - m.axisLength));
                if (d < best) {
                    best = d;
                    pick = i;
                }
            }
            hit = inter.WParameter(pick);
            const TopoDS_Face face = inter.Face(pick);
            BRepAdaptor_Surface surf(face);
            if (surf.GetType() == GeomAbs_Plane) {
                const double dn = std::abs(gp_Vec(m.direction).Dot(gp_Vec(surf.Plane().Axis().Direction())));
                angle = std::acos(std::min(1.0, dn)) * kDeg;
            }
        }
        // Which end changes.
        if (spec.end == "start") end = 0;
        else if (spec.end == "end") end = 1;
        else end = std::abs(hit) <= std::abs(hit - m.axisLength) ? 0 : 1;
        const double endCoord = end == 0 ? 0.0 : m.axisLength;
        const bool beyond = end == 0 ? hit < endCoord : hit > endCoord;  // the tool lies past the end: extend
        TopoDS_Shape s = solid;
        TrimExtendResult out;
        out.end = end;
        out.angle = angle;
        out.extended = beyond;
        if (beyond) {
            // A section prism from inside the end to past the tool, fused to the member.
            const double depth = std::min(0.9 * m.axisLength, 4.0 * sectionDiag);
            auto sec = localSectionOf(m.profile, nullptr);
            if (!sec) return R::failure(sec.error().code, sec.error().message);
            const TopoDS_Shape face = sec.value();
            const double over = (spec.usePlane ? 0.0 : 2.0 * sectionDiag + 1.0) + sectionDiag * std::tan(std::min(80.0, angle) / kDeg) + 1.0;
            const double z0 = end == 0 ? hit - over : endCoord - depth;
            const double z1 = end == 0 ? depth : hit + over;
            gp_Trsf lift;
            lift.SetTranslation(gp_Vec(0, 0, z0));
            TopoDS_Shape ex = BRepPrimAPI_MakePrism(transformed(face, lift), gp_Vec(0, 0, z1 - z0)).Shape();
            if (volumeOf(ex) < 0) ex.Reverse();
            ex = transformed(ex, localToGlobal(m));
            BRepAlgoAPI_Fuse fuse(s, ex);
            if (!fuse.IsDone() || fuse.HasErrors()) return R::failure(ErrorCode::OperationFailed, "extending the member failed");
            ShapeUpgrade_UnifySameDomain unify(fuse.Shape(), true, true, true);
            unify.Build();
            s = unify.Shape();
        }
        if (spec.usePlane) {
            // Keep the side of the plane that holds the other end.
            const gp_Pnt far = ends[1 - end];
            const double side = gp_Vec(through, far).Dot(gp_Vec(n));
            if (std::abs(side) < 1e-9) return R::failure(ErrorCode::InvalidInput, "the other end of the member lies in the tool plane");
            const gp_Dir keep = side > 0 ? n : n.Reversed();
            const gp_Pnt at = through.Translated(gp_Vec(keep) * spec.gap);
            auto r = removeSide(s, at, keep.Reversed(), big);
            if (!r) return R::failure(r.error().code, r.error().message);
            s = r.value();
        } else {
            auto r = cut(s, tool);
            if (!r) return R::failure(r.error().code, r.error().message);
            s = r.value();
            // The piece that holds the far end of the member stays.
            auto pieces = solidsOf(s);
            if (pieces.empty()) return R::failure(ErrorCode::OperationFailed, "nothing is left of the member");
            double bestD = 1e300;
            TopoDS_Shape keep;
            const gp_Pnt far = ends[1 - end];
            for (const auto& p : pieces) {
                const auto e2 = axialExtent(m, p);
                const double target = end == 0 ? e2.second : e2.first;
                const double d = std::abs(target - (end == 0 ? ext.second : ext.first));
                if (d < bestD) {
                    bestD = d;
                    keep = p;
                }
            }
            (void)far;
            s = keep;
        }
        auto one = oneSolid(s, "trim or extend");
        if (!one) return R::failure(one.error().code, one.error().message);
        out.solid = one.value();
        return out;
    } catch (const Standard_Failure& f) {
        return R::failure(ErrorCode::OperationFailed, std::string("trim or extend: ") + f.GetMessageString());
    }
}

}  // namespace bendcore::modeling
