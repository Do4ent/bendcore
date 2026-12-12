// Пружины и моделированная резьба (docs/modeling/CURVES_LEVEL2.md, этап B2a).
//
// Винтовое движение сечения: BRepOffsetAPI_MakePipeShell::SetMode(gp_Dir) — постоянная
// бинормаль вдоль оси винтовой линии. Идея «резьба как канавка основного профиля, заметённая по
// винтовой линии» взята из ThreadedFastener / Thread build123d (Apache-2.0,
// https://github.com/gumyr/build123d, build123d/thread.py), профиль и размеры — ГОСТ 9150 /
// ISO 68-1; код написан заново.

#include "feature_common.hpp"

#include <bendcore/modeling/modeled_thread.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <TopoDS_Compound.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Circ.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

constexpr double kSqrt3 = 1.7320508075688772;
constexpr double kTan30 = 0.5773502691896258;

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

}  // namespace

// ---------------------------------------------------------------- профиль метрической резьбы

Result<MetricProfile> metricProfile(double nominal, double pitch) {
    using R = Result<MetricProfile>;
    if (!std::isfinite(nominal) || !(nominal > 0.0)) return R::failure(ErrorCode::InvalidInput, "thread diameter must be greater than 0, got " + num(nominal));
    if (!std::isfinite(pitch) || !(pitch > 0.0)) return R::failure(ErrorCode::InvalidInput, "thread pitch must be greater than 0, got " + num(pitch));
    MetricProfile p;
    p.nominal = nominal;
    p.pitch = pitch;
    p.H = kSqrt3 / 2.0 * pitch;
    p.H1 = 5.0 / 8.0 * p.H;
    p.minor = nominal - 2.0 * p.H1;
    p.crestFlat = pitch / 8.0;
    p.rootFlat = pitch / 4.0;
    if (!(p.minor > 0.0))
        return R::failure(ErrorCode::InvalidInput, "thread pitch " + num(pitch) + " is too large for the diameter " + num(nominal) +
                                                       ": the minor diameter would be " + num(p.minor));
    return p;
}

GroovePolygon threadGroove(const MetricProfile& p, bool internal, double extension) {
    GroovePolygon g;
    const double P = p.pitch;
    // Ширины канавки на радиусах: у основания и в устье (по основному профилю).
    double rBase, wBase, rMouth, wMouth, dir;
    if (!internal) {
        rBase = p.minor / 2.0;
        wBase = P / 4.0;
        rMouth = p.nominal / 2.0;
        wMouth = 7.0 * P / 8.0;
        dir = 1.0;  // устье дальше от оси
    } else {
        rBase = p.nominal / 2.0;
        wBase = P / 8.0;
        rMouth = p.minor / 2.0;
        wMouth = 3.0 * P / 4.0;
        dir = -1.0;  // устье ближе к оси
    }
    const double rTop = rMouth + dir * extension;
    const double wTop = wMouth + 2.0 * extension * kTan30;
    g.points = {{rBase, -wBase / 2.0}, {rBase, wBase / 2.0}, {rTop, wTop / 2.0}, {rTop, -wTop / 2.0}};
    // Площадь и центр тяжести настоящей канавки (между основанием и устьем, без продолжения).
    const double h = std::abs(rMouth - rBase);
    g.area = 0.5 * (wBase + wMouth) * h;
    const double fromBase = h * (wBase + 2.0 * wMouth) / (3.0 * (wBase + wMouth));
    g.centroidRadius = rBase + dir * fromBase;
    return g;
}

// ---------------------------------------------------------------- винтовое движение сечения

Result<ScrewSweepResult> screwSweep(const TopoDS_Edge& helix, const TopoDS_Wire& profile, const gp_Dir& axisDirection,
                                    const std::vector<std::string>& roleNames) {
    using R = Result<ScrewSweepResult>;
    if (helix.IsNull()) return R::failure(ErrorCode::InvalidInput, "the helix is empty");
    if (profile.IsNull() || !profile.Closed()) {
        // Проволока из многоугольника замкнута, если у неё совпадают концы.
        TopoDS_Vertex a, b;
        if (!profile.IsNull()) TopExp::Vertices(profile, a, b);
        if (profile.IsNull() || a.IsNull() || b.IsNull() || !a.IsSame(b))
            return R::failure(ErrorCode::InvalidInput, "the section of the screw sweep must be a closed wire");
    }
    try {
        const TopoDS_Wire path = BRepBuilderAPI_MakeWire(helix).Wire();
        std::optional<BRepOffsetAPI_MakePipeShell> ps;
        for (BRepBuilderAPI_TransitionMode transition : {BRepBuilderAPI_RightCorner, BRepBuilderAPI_Transformed}) {
            ps.emplace(path);
            ps->SetMode(axisDirection);
            ps->SetTransitionMode(transition);
            ps->Add(profile, false, false);
            ps->Build();
            if (ps->IsDone() && ps->MakeSolid()) break;
            ps.reset();
        }
        if (!ps) return R::failure(ErrorCode::OperationFailed, "BRepOffsetAPI_MakePipeShell failed along the helix");
        ScrewSweepResult out;
        TopoDS_Shape solid = ps->Shape();
        if (solid.IsNull() || !TopExp_Explorer(solid, TopAbs_SOLID).More())
            return R::failure(ErrorCode::OperationFailed, "the screw sweep is not a solid");
        // Тело с отрицательным объёмом — вывернутая оболочка.
        GProp_GProps props;
        BRepGProp::VolumeProperties(solid, props);
        if (props.Mass() < 0.0) solid.Reverse();
        out.solid = solid;
        std::size_t k = 0;
        ShapeMap lateral;
        for (BRepTools_WireExplorer ex(profile); ex.More(); ex.Next()) {
            ++k;
            const std::string base = k - 1 < roleNames.size() ? roleNames[k - 1] : "Side" + std::to_string(k);
            std::size_t j = 0;
            std::vector<TopoDS_Shape> faces;
            for (const TopoDS_Shape& g : ps->Generated(ex.Current())) {
                if (g.IsNull() || g.ShapeType() != TopAbs_FACE) continue;
                faces.push_back(g);
            }
            for (const TopoDS_Shape& g : faces) {
                lateral.Add(g);
                out.roles.push_back({g, faces.size() == 1 ? base : base + "." + std::to_string(++j)});
            }
        }
        const TopoDS_Shape first = ps->FirstShape(), last = ps->LastShape();
        if (!first.IsNull() && first.ShapeType() == TopAbs_FACE) out.roles.push_back({first, "Start"});
        if (!last.IsNull() && last.ShapeType() == TopAbs_FACE) out.roles.push_back({last, "End"});
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("screw sweep", e.what()));
    }
}

namespace {

constexpr double kSegmentTurns = 1.0;

// Многоугольник сечения в плоскости XZ системы frame: точки (радиус, осевая координата).
TopoDS_Wire profileWire(const gp_Ax3& frame, const std::vector<std::pair<double, double>>& rz) {
    BRepBuilderAPI_MakePolygon poly;
    for (const auto& [r, z] : rz) {
        gp_Pnt p = frame.Location();
        p.Translate(gp_Vec(frame.XDirection()) * r + gp_Vec(frame.Direction()) * z);
        poly.Add(p);
    }
    poly.Close();
    return poly.Wire();
}

}  // namespace

// ---------------------------------------------------------------- пружина

Result<FeatureResult> spring(const TopoDS_Shape& target, const SpringParams& p) {
    using R = Result<FeatureResult>;
    if (p.helix.definition == HelixDefinition::Spiral)
        return R::failure(ErrorCode::InvalidInput, "a spring is wound on a helix: the Archimedean spiral is not supported");
    if (!std::isfinite(p.wireDiameter) || !(p.wireDiameter > 0.0))
        return R::failure(ErrorCode::InvalidInput, "wire diameter must be greater than 0, got " + num(p.wireDiameter));
    const double rw = p.wireDiameter / 2.0;
    auto size = helixSize(p.helix);
    if (!size) return R::failure(size.error().code, size.error().message);
    if (!(p.helix.radius > rw))
        return R::failure(ErrorCode::InvalidInput, "mean coil radius " + num(p.helix.radius) + " must exceed the wire radius " + num(rw));
    // Витки не касаются: расстояние между соседними витками вдоль оси не меньше диаметра проволоки.
    if (size.value().pitch + 1e-9 < p.wireDiameter / std::cos(p.helix.taperAngle))
        return R::failure(ErrorCode::InvalidInput, "pitch " + num(size.value().pitch) + " is smaller than the wire diameter " + num(p.wireDiameter) +
                                                       ": the coils overlap");
    HelixParams hp = p.helix;
    hp.reversed = false;
    auto helix = helixEdge(hp);
    if (!helix) return R::failure(helix.error().code, helix.error().message);
    try {
        // Круг в плоскости, перпендикулярной касательной в начале винтовой линии.
        BRepAdaptor_Curve c(helix.value());
        gp_Pnt start;
        gp_Vec tangent;
        c.D1(c.FirstParameter(), start, tangent);
        if (tangent.Magnitude() < 1e-12) return R::failure(ErrorCode::OperationFailed, "the helix has no tangent at its start");
        const gp_Circ circle(gp_Ax2(start, gp_Dir(tangent)), rw);
        const TopoDS_Wire section = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(circle).Edge()).Wire();
        auto sweepRes = screwSweep(helix.value(), section, p.helix.frame.Direction(), {"Wire"});
        if (!sweepRes) return R::failure(sweepRes.error().code, "spring: " + sweepRes.error().message);
        const TopoDS_Shape& tool = sweepRes.value().solid;
        if (!isValidShape(tool)) return R::failure(ErrorCode::OperationFailed, "the spring body is invalid");
        auto res = applyTool(p.mode, target, tool, newHistory(), {});
        if (!res) return res;
        for (const auto& role : sweepRes.value().roles) res.value().roles.push_back(role);
        return res;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("spring", e.what()));
    }
}

// ---------------------------------------------------------------- моделированная резьба

namespace {

struct FaceCylinder {
    gp_Ax1 axis;
    double radius = 0.0;
    double lo = 0.0, hi = 0.0;  // интервал грани вдоль оси от axis.Location()
    bool internal = false;
};

Result<FaceCylinder> analyseFace(const TopoDS_Face& face) {
    using R = Result<FaceCylinder>;
    if (face.IsNull()) return R::failure(ErrorCode::InvalidInput, "thread needs a cylindrical face");
    BRepAdaptor_Surface s(face);
    if (s.GetType() != GeomAbs_Cylinder)
        return R::failure(ErrorCode::InvalidInput, "a modeled thread is made on a cylindrical face, the face is not a cylinder");
    const gp_Cylinder cyl = s.Cylinder();
    FaceCylinder out;
    out.axis = cyl.Axis();
    out.radius = cyl.Radius();
    double lo = 1e300, hi = -1e300;
    for (TopExp_Explorer ex(face, TopAbs_VERTEX); ex.More(); ex.Next()) {
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()));
        const double z = gp_Vec(out.axis.Location(), p).Dot(gp_Vec(out.axis.Direction()));
        lo = std::min(lo, z);
        hi = std::max(hi, z);
    }
    if (!(hi > lo)) return R::failure(ErrorCode::InvalidInput, "the cylindrical face has no extent along its axis");
    out.lo = lo;
    out.hi = hi;
    // Внутренняя — внешняя нормаль грани направлена к оси.
    const auto mid = pointInsideFace(face);
    if (!mid) return R::failure(ErrorCode::InvalidInput, "cannot find a point on the cylindrical face");
    const auto n = outwardNormal(face, *mid);
    if (!n) return R::failure(ErrorCode::InvalidInput, "the normal of the cylindrical face is undefined");
    gp_Vec radial(out.axis.Location(), *mid);
    radial -= gp_Vec(out.axis.Direction()) * radial.Dot(gp_Vec(out.axis.Direction()));
    out.internal = gp_Vec(*n).Dot(radial) < 0.0;
    return out;
}

}  // namespace

Result<ThreadFace> threadFaceInfo(const TopoDS_Face& face) {
    auto fc = analyseFace(face);
    if (!fc) return Result<ThreadFace>::failure(fc.error().code, fc.error().message);
    return ThreadFace{fc.value().radius, fc.value().hi - fc.value().lo, fc.value().internal};
}

Result<ThreadTool> threadTool(const TopoDS_Face& face, const ModeledThreadParams& p) {
    using R = Result<ThreadTool>;
    auto fc = analyseFace(face);
    if (!fc) return R::failure(fc.error().code, fc.error().message);
    const FaceCylinder& f = fc.value();
    if (p.internal && *p.internal != f.internal)
        return R::failure(ErrorCode::InvalidInput, std::string("the face is ") + (f.internal ? "a hole (internal thread)" : "a shaft (external thread)") +
                                                       ", the thread type is set to " + (*p.internal ? "internal" : "external"));
    const bool internal = f.internal;
    auto prof = metricProfile(p.nominal, p.pitch);
    if (!prof) return R::failure(prof.error().code, prof.error().message);
    const MetricProfile& mp = prof.value();
    const double diameter = 2.0 * f.radius;
    if (!internal) {
        if (std::abs(diameter - mp.nominal) > 0.04 * mp.pitch)
            return R::failure(ErrorCode::InvalidInput, "the shaft diameter " + num(diameter) + " does not match the thread diameter " + num(mp.nominal) +
                                                           " (tolerance " + num(0.04 * mp.pitch) + " mm)");
    } else {
        const double low = mp.minor - 0.05 * mp.pitch, high = mp.minor + 0.5 * (mp.nominal - mp.minor);
        if (diameter < low || diameter > high)
            return R::failure(ErrorCode::InvalidInput, "the hole diameter " + num(diameter) + " does not suit the internal thread " + num(mp.nominal) + "x" +
                                                           num(mp.pitch) + ": expected " + num(low) + " ... " + num(high) + " mm (D1 = " + num(mp.minor) + ")");
    }
    if (!std::isfinite(p.length) || !(p.length > 0.0)) return R::failure(ErrorCode::InvalidInput, "thread length must be greater than 0, got " + num(p.length));
    if (!std::isfinite(p.offset) || p.offset < 0.0) return R::failure(ErrorCode::InvalidInput, "thread offset must be >= 0, got " + num(p.offset));
    const double extent = f.hi - f.lo;
    if (p.offset + p.length > extent + 1e-6)
        return R::failure(ErrorCode::InvalidInput, "thread (offset " + num(p.offset) + " + length " + num(p.length) + ") is longer than the face " + num(extent) + " mm");
    const double turns = p.length / p.pitch;
    if (turns > kMaxHelixTurns) return R::failure(ErrorCode::InvalidInput, "the thread has too many turns: " + num(turns));
    // Система резьбы: Z вдоль оси в материал от входа, начало — на оси в начале резьбы.
    const gp_Dir axisDir = f.axis.Direction();
    const gp_Dir into = p.fromMaxEnd ? axisDir.Reversed() : axisDir;
    const double zEntry = p.fromMaxEnd ? f.hi : f.lo;
    const double zStart = zEntry + (p.fromMaxEnd ? -p.offset : p.offset);
    gp_Pnt origin = f.axis.Location().Translated(gp_Vec(axisDir) * zStart);
    const double extra = p.runOut ? p.pitch : 0.0;
    origin.Translate(gp_Vec(into) * (-extra));
    const gp_Ax3 frame(origin, into);
    const double extension = 0.05 * mp.pitch;
    const GroovePolygon groove = threadGroove(mp, internal, extension);
    double rMin = 1e300, rMax = -1e300;
    for (const auto& [r, z] : groove.points) {
        rMin = std::min(rMin, r);
        rMax = std::max(rMax, r);
    }
    // Резьба режется по виткам: один проход по всей длине даёт булеву операцию, время которой
    // растёт быстрее длины (8 витков — десятки секунд). Сегменты касаются торцами-плоскостями
    // (общее сечение канавки), поэтому булева операция работает с каждым локально.
    const double totalTurns = turns + 2.0 * extra / mp.pitch;
    const int segmentCount = std::max(1, static_cast<int>(std::ceil(totalTurns / kSegmentTurns - 1e-9)));
    ThreadTool out;
    out.axis = gp_Ax1(f.axis.Location(), into);
    out.internal = internal;
    out.faceRadius = f.radius;
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    double done = 0.0;
    for (int k = 0; k < segmentCount; ++k) {
        const double segTurns = std::min(kSegmentTurns, totalTurns - done);
        if (segTurns < 1e-6) break;
        gp_Pnt segOrigin = origin;
        segOrigin.Translate(gp_Vec(into) * (done * mp.pitch));
        const gp_Ax3 segFrame(segOrigin, into);
        HelixParams hp;
        hp.definition = HelixDefinition::PitchTurns;
        hp.radius = 0.5 * (rMin + rMax);
        hp.pitch = mp.pitch;
        hp.turns = segTurns;
        hp.leftHand = p.hand == ThreadHand::Left;
        hp.frame = segFrame;
        auto helix = helixEdge(hp);
        if (!helix) return R::failure(helix.error().code, helix.error().message);
        const TopoDS_Wire section = profileWire(segFrame, groove.points);
        auto sweepRes = screwSweep(helix.value(), section, segFrame.Direction(), {"Root", "FlankA", "Mouth", "FlankB"});
        if (!sweepRes) return R::failure(sweepRes.error().code, "modeled thread: " + sweepRes.error().message);
        out.segments.push_back(sweepRes.value().solid);
        builder.Add(all, sweepRes.value().solid);
        for (const auto& role : sweepRes.value().roles) {
            // Торцы сегментов — внутренние сечения канавки; ролей получают только крайние.
            if (role.second == "Start" && k != 0) continue;
            if (role.second == "End" && k != segmentCount - 1) continue;
            out.roles.push_back(role);
        }
        done += segTurns;
    }
    out.solid = all;
    return out;
}

Result<FeatureResult> modeledThread(const TopoDS_Shape& target, const TopoDS_Face& face, const ModeledThreadParams& p) {
    using R = Result<FeatureResult>;
    if (target.IsNull()) return R::failure(ErrorCode::InvalidInput, "a modeled thread needs a body");
    auto tool = threadTool(face, p);
    if (!tool) return R::failure(tool.error().code, tool.error().message);
    for (const TopoDS_Shape& seg : tool.value().segments)
        if (!isValidShape(seg)) return R::failure(ErrorCode::OperationFailed, "the thread groove is not a valid solid");
    try {
        // Тело, которому принадлежит грань: в многотельной детали режется только оно.
        TopoDS_Shape body = target;
        std::vector<TopoDS_Shape> others;
        if (target.ShapeType() != TopAbs_SOLID) {
            bool found = false;
            for (TopExp_Explorer ex(target, TopAbs_SOLID); ex.More(); ex.Next()) {
                bool has = false;
                for (TopExp_Explorer fe(ex.Current(), TopAbs_FACE); fe.More() && !has; fe.Next()) has = fe.Current().IsSame(face);
                if (has && !found) {
                    body = ex.Current();
                    found = true;
                } else {
                    others.push_back(ex.Current());
                }
            }
            if (!found) return R::failure(ErrorCode::InvalidInput, "the face does not belong to the body");
        }
        auto step = booleanWithHistory(kernel::BooleanType::Cut, {body}, tool.value().segments, true, true);
        if (!step) return R::failure(step.error().code, "modeled thread: " + step.error().message);
        BooleanStep& st = step.value();
        if (countSolids(st.shape) == 0) return R::failure(ErrorCode::OperationFailed, "modeled thread: the cut removes the whole body");
        if (std::abs(volumeOf(body) - volumeOf(st.shape)) <= 1e-9 * std::max(1.0, volumeOf(body)))
            return R::failure(ErrorCode::OperationFailed, "modeled thread: the groove does not intersect the body");
        FeatureResult out;
        out.tool = tool.value().solid;
        out.history = copyHistory(newHistory());
        mergeInto(out.history, st.history);
        out.warnings = st.warnings;
        if (others.empty()) {
            out.shape = st.shape;
        } else {
            TopoDS_Compound c;
            BRep_Builder b;
            b.MakeCompound(c);
            for (const auto& o : others) b.Add(c, o);
            b.Add(c, st.shape);
            out.shape = c;
        }
        if (std::string pr = checkSolidResult(out.shape); !pr.empty()) return R::failure(ErrorCode::OperationFailed, "modeled thread: " + pr);
        for (const auto& role : tool.value().roles) out.roles.push_back(role);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, occtMessage("modeled thread", e.what()));
    }
}

}  // namespace bendcore::modeling
