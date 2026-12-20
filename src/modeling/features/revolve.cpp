// Вращение и вырез вращением (docs/modeling/FEATURES.md, раздел 3).

#include "feature_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepTools_History.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Tool.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <optional>

namespace bendcore::modeling {

using namespace detail;

namespace {

// Вращение с окончанием по каждой стороне (A3): угол, до вершины, до поверхности.
// Стороны с известным углом задают диапазон поворота; сторона «до поверхности» берёт почти полный
// оборот (с зазором kGap) и режется продолженной поверхностью — остаётся часть, содержащая
// профиль и не содержащая дальнего конца.
constexpr double kGap = 1e-3;  // рад

Result<FeatureResult> revolveExplicit(const Profile& profile, const TopoDS_Shape& target, const RevolveParams& p,
                                      const gp_Ax1& axis, const gp_Dir& axisDir, double sideSign) {
    const double twoPi = 2.0 * M_PI;
    const gp_Dir normal = profile.placement.Direction();
    const gp_Vec e0 = gp_Vec(normal).Crossed(gp_Vec(axisDir)).Normalized() * sideSign;  // от оси к профилю
    auto vertexAngle = [&](const gp_Pnt& v) -> Result<double> {
        gp_Vec w(axis.Location(), v);
        w -= gp_Vec(axisDir) * w.Dot(gp_Vec(axisDir));
        if (w.Magnitude() < 1e-9) return Error{ErrorCode::InvalidInput, "the vertex lies on the revolve axis"};
        double phi = std::atan2(e0.Crossed(w).Dot(gp_Vec(axisDir)), e0.Dot(w));
        if (phi < 0.0) phi += twoPi;
        if (phi < 1e-9 || phi > twoPi - 1e-9)
            return Error{ErrorCode::InvalidInput, "the vertex lies in the half-plane of the profile: the angle is zero"};
        return phi;
    };
    // Угол стороны (>= 0) или nullopt, если сторона «до поверхности».
    struct Side { bool present = false; bool surface = false; double angle = 0.0; TopoDS_Face face; };
    auto resolve = [&](const RevolveEnd& e, bool positive) -> Result<Side> {
        Side sd;
        switch (e.type) {
            case RevolveEndType::None: return sd;
            case RevolveEndType::Angle:
                if (!(std::isfinite(e.angle) && e.angle >= 0.0))
                    return Error{ErrorCode::InvalidInput, "revolve angle must be >= 0"};
                sd.present = e.angle > 0.0;
                sd.angle = e.angle;
                return sd;
            case RevolveEndType::ToVertex: {
                if (!e.vertex) return Error{ErrorCode::InvalidInput, "revolve up to a vertex requires a vertex"};
                auto phi = vertexAngle(*e.vertex);
                if (!phi) return phi.error();
                sd.present = true;
                sd.angle = positive ? phi.value() : twoPi - phi.value();
                return sd;
            }
            case RevolveEndType::ToSurface:
                if (e.face.IsNull()) return Error{ErrorCode::InvalidInput, "revolve up to a surface requires a face"};
                sd.present = sd.surface = true;
                sd.face = e.face;
                return sd;
        }
        return sd;
    };
    auto s1 = resolve(p.toward1, true);
    if (!s1) return s1.error();
    auto s2 = resolve(p.toward2, false);
    if (!s2) return s2.error();
    Side a = s1.value(), b = s2.value();
    if (!a.present && !b.present) return Error{ErrorCode::InvalidInput, "revolve has zero angle"};

    // Диапазон поворота [lo, hi] относительно профиля.
    double hi = a.surface ? 0.0 : a.angle, lo = b.surface ? 0.0 : -b.angle;
    if (a.surface && b.surface) { hi = twoPi / 2 - kGap / 2; lo = -hi; }
    else if (a.surface) hi = lo + twoPi - kGap;
    else if (b.surface) lo = hi - (twoPi - kGap);
    if (!a.surface && !b.surface && hi - lo > twoPi + 1e-12)
        return Error{ErrorCode::InvalidInput, "total revolve angle must be in (0, 2*pi]"};
    const bool full = hi - lo >= twoPi - 1e-12;
    if (full) { hi = twoPi + lo; }

    gp_Trsf rot;
    rot.SetRotation(axis, lo);
    auto base = transformCopy(profile.face, rot);
    if (!base) return base.error();
    std::optional<BRepPrimAPI_MakeRevol> made;
    if (full) made.emplace(base.value().shape, axis, false);
    else made.emplace(base.value().shape, axis, hi - lo, false);
    BRepPrimAPI_MakeRevol& rev = *made;
    if (!rev.IsDone()) return Error{ErrorCode::OperationFailed, "BRepPrimAPI_MakeRevol failed"};
    TopoDS_Shape tool = rev.Shape();

    if (!a.surface && !b.surface) {
        History history = sweepHistory(rev, tool, base.value());
        return detail::applyTool(p.mode, target, tool, history, {});
    }

    // ---- сторона «до поверхности»: резка продолженными поверхностями
    const auto cIn = pointInsideFace(profile.face);
    if (!cIn) return Error{ErrorCode::OperationFailed, "cannot find a point inside the profile"};
    const std::vector<gp_Pnt> samples = pointsInsideFace(profile.face, 12);
    GProp_GProps gp;
    BRepGProp::SurfaceProperties(profile.face, gp);
    const double diag = boundingDiagonal({profile.face, target, a.face, b.face});
    const double size = 3.0 * diag + 10.0;
    ShapeList cutters;
    TopoDS_Face cut1, cut2;
    if (a.surface) {
        auto e = extendFace(a.face, size, gp.CentreOfMass());
        if (!e) return e.error();
        cut1 = e.value();
        cutters.Append(cut1);
    }
    if (b.surface) {
        auto e = extendFace(b.face, size, gp.CentreOfMass());
        if (!e) return e.error();
        cut2 = e.value();
        cutters.Append(cut2);
    }
    const double delta = std::min(1e-3, 0.25 * std::abs(hi - lo));
    auto rotated = [&](double angle) {
        gp_Trsf t;
        t.SetRotation(axis, angle);
        return cIn->Transformed(t);
    };
    auto rotatedPoint = [&](const gp_Pnt& pt, double angle) {
        gp_Trsf t;
        t.SetRotation(axis, angle);
        return pt.Transformed(t);
    };
    const double startAngle = lo < -1e-12 ? 0.0 : delta;  // профиль лежит на границе, если стороны назад нет
    const gp_Pnt inside = rotatedPoint(*cIn, startAngle);
    ShapeList args;
    args.Append(tool);
    BRepAlgoAPI_Splitter splitter;
    splitter.SetArguments(args);
    splitter.SetTools(cutters);
    splitter.Build();
    if (!splitter.IsDone()) return Error{ErrorCode::OperationFailed, "BRepAlgoAPI_Splitter failed"};
    TopoDS_Shape piece;
    int pieces = 0;
    for (TopExp_Explorer ex(splitter.Shape(), TopAbs_SOLID); ex.More(); ex.Next()) {
        ++pieces;
        BRepClass3d_SolidClassifier cls(ex.Current(), inside, 1e-7);
        if (cls.State() == TopAbs_IN) piece = ex.Current();
    }
    if (piece.IsNull() || pieces < 2)
        return Error{ErrorCode::InvalidInput, "the limit surface does not cut the revolution (no part bounded by it)"};
    // Дальний конец не должен остаться в части: иначе поверхность не ограничивает вращение.
    auto inPiece = [&](const gp_Pnt& q) { return BRepClass3d_SolidClassifier(piece, q, 1e-7).State() == TopAbs_IN; };
    if ((a.surface && inPiece(rotated(hi - delta))) || (b.surface && inPiece(rotated(lo + delta))))
        return Error{ErrorCode::InvalidInput, "the limit surface does not bound the revolution: the profile sweeps past it"};
    // Профиль целиком должен остаться в части: поверхность, рассекающая сам профиль, его не ограничивает.
    for (const gp_Pnt& sp : samples)
        if (!inPiece(rotatedPoint(sp, startAngle)))
            return Error{ErrorCode::InvalidInput, "the limit surface crosses the profile: it does not bound the whole profile"};

    // История: профиль → тело вращения (без записей грани профиля — торцы назначаются ниже) →
    // часть после резки.
    TransformedCopy copy = base.value();
    copy.pairs.erase(std::remove_if(copy.pairs.begin(), copy.pairs.end(),
                                    [](const auto& pr) { return pr.first.ShapeType() == TopAbs_FACE; }),
                     copy.pairs.end());
    History history = sweepHistory(rev, tool, copy);
    History split = normalizeHistory(tool, piece, new BRepTools_History(args, splitter));
    mergeInto(history, split);
    ShapeMap pieceMap;
    TopExp::MapShapes(piece, pieceMap);
    auto imageOf = [&](const TopoDS_Shape& f) -> TopoDS_Shape {
        if (f.IsNull()) return {};
        if (pieceMap.Contains(f)) return f;
        for (const TopoDS_Shape& m : split->Modified(f))
            if (pieceMap.Contains(m)) return m;
        return {};
    };
    auto cutCap = [&](const TopoDS_Face& cutter) -> TopoDS_Shape {
        if (pieceMap.Contains(cutter)) return cutter;
        for (const TopoDS_Shape& m : splitter.Modified(cutter))
            if (pieceMap.Contains(m) && m.ShapeType() == TopAbs_FACE) return m;
        return {};
    };
    TopoDS_Shape startCap = imageOf(rev.FirstShape()), endCap = imageOf(rev.LastShape());
    if (startCap.IsNull() && b.surface) startCap = cutCap(cut2);
    if (endCap.IsNull() && a.surface) endCap = cutCap(cut1);
    if (!startCap.IsNull()) history->AddModified(profile.face, startCap);
    if (!endCap.IsNull()) history->AddGenerated(profile.face, endCap);
    return detail::applyTool(p.mode, target, piece, history, {});
}

}  // namespace

Result<FeatureResult> revolve(const Profile& profile, const TopoDS_Shape& target, const RevolveParams& p) {
    auto pln = validateProfile(profile);
    if (!pln) return pln.error();
    const double twoPi = 2.0 * M_PI;
    const double angTol = 1e-12;

    double start = 0.0, sweep = 0.0;
    const bool explicitEnds = p.toward1.type != RevolveEndType::None;
    switch (explicitEnds ? RevolveExtent::Full : p.extent) {
        case RevolveExtent::Angle:
        case RevolveExtent::Symmetric:
            if (!(std::isfinite(p.angle) && p.angle > 0.0 && p.angle <= twoPi + angTol))
                return Error{ErrorCode::InvalidInput, "revolve angle must be in (0, 2*pi]"};
            sweep = std::min(p.angle, twoPi);
            start = p.extent == RevolveExtent::Symmetric ? -sweep / 2 : 0.0;
            break;
        case RevolveExtent::Full: sweep = twoPi; break;
        case RevolveExtent::TwoSided:
            if (!(std::isfinite(p.angle) && std::isfinite(p.angle2) && p.angle >= 0.0 && p.angle2 >= 0.0))
                return Error{ErrorCode::InvalidInput, "two-sided revolve angles must be >= 0"};
            sweep = p.angle + p.angle2;
            if (!(sweep > 0.0 && sweep <= twoPi + angTol))
                return Error{ErrorCode::InvalidInput, "total revolve angle must be in (0, 2*pi]"};
            sweep = std::min(sweep, twoPi);
            start = -p.angle2;
            break;
    }
    if (!target.IsNull()) {
        if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    } else if (p.mode == FeatureMode::Cut) {
        return Error{ErrorCode::InvalidInput, "cut requires a target body"};
    }

    try {
        const gp_Dir normal = profile.placement.Direction();
        const gp_Dir axisDir = p.reversed ? p.axis.Direction().Reversed() : p.axis.Direction();
        const gp_Ax1 axis(p.axis.Location(), axisDir);
        if (std::abs(axisDir.Dot(normal)) > 1e-7 || pln.value().Distance(axis.Location()) > 1e-6)
            return Error{ErrorCode::InvalidInput, "revolve axis must lie in the sketch plane"};

        // Профиль по одну сторону от оси: знак расстояния в плоскости до оси.
        const gp_Vec side = gp_Vec(normal).Crossed(gp_Vec(axisDir));
        double dmin = 0.0, dmax = 0.0;
        bool first = true;
        for (TopExp_Explorer ex(profile.face, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge e = TopoDS::Edge(ex.Current());
            if (BRep_Tool::Degenerated(e)) continue;
            BRepAdaptor_Curve c(e);
            for (int i = 0; i <= 32; ++i) {
                const double t = c.FirstParameter() + (c.LastParameter() - c.FirstParameter()) * i / 32.0;
                const double d = gp_Vec(axis.Location(), c.Value(t)).Dot(side);
                if (first) { dmin = dmax = d; first = false; }
                dmin = std::min(dmin, d);
                dmax = std::max(dmax, d);
            }
        }
        const double tol = 1e-6;
        if (dmin < -tol && dmax > tol) return Error{ErrorCode::InvalidInput, "profile crosses the revolve axis"};
        if (std::max(std::abs(dmin), std::abs(dmax)) <= tol)
            return Error{ErrorCode::InvalidInput, "profile lies on the revolve axis"};

        if (p.toward1.type != RevolveEndType::None)
            return revolveExplicit(profile, target, p, axis, axisDir, dmax > tol ? 1.0 : -1.0);
        if (p.toward2.type != RevolveEndType::None)
            return Error{ErrorCode::InvalidInput, "the second revolve direction needs the first one"};

        gp_Trsf rot;
        rot.SetRotation(axis, start);
        auto base = transformCopy(profile.face, rot);
        if (!base) return base.error();
        const bool full = sweep >= twoPi - angTol;
        std::optional<BRepPrimAPI_MakeRevol> made;
        if (full) made.emplace(base.value().shape, axis, false);
        else made.emplace(base.value().shape, axis, sweep, false);
        BRepPrimAPI_MakeRevol& rev = *made;
        if (!rev.IsDone()) return Error{ErrorCode::OperationFailed, "BRepPrimAPI_MakeRevol failed"};
        const TopoDS_Shape tool = rev.Shape();
        History history = sweepHistory(rev, tool, base.value());
        return detail::applyTool(p.mode, target, tool, history, {});
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("revolve", e.what())};
    }
}

}  // namespace bendcore::modeling
