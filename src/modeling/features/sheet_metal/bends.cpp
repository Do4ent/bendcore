// Гиб по линии эскиза и ступенька (docs/modeling/SHEET_METAL.md, «Гиб по линии»).
// Тело делится плоскостями, перпендикулярными листу, на неподвижную часть, полосу зоны гиба
// (её длина — длина гиба по нейтральному слою) и подвижную часть. Полоса наворачивается на
// цилиндр гиба тем же отображением, что и при сгибании развёртки (вырезы в полосе сохраняются),
// подвижная часть переносится жёстко.

#include "sheet_common.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <gp_Lin.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>

#include <cmath>

namespace bendcore::modeling {

using namespace sheet;

namespace {

using R = Result<FeatureResult>;

struct StripBend {
    gp_Pnt origin;    // точка линии на лицевой грани S
    gp_Dir n;         // внешняя нормаль S (материал — против n на толщину t)
    gp_Dir lineDir;   // направление линии
    gp_Dir sDir;      // в плоскости S, перпендикулярно линии, в сторону подвижной части
    double s0 = 0.0;  // начало зоны гиба от линии вдоль sDir
    double angle = M_PI / 2;
    double R = 1.0, K = 0.44, t = 1.0;
    bool towardN = true;  // гиб в сторону n (S — внутренняя сторона)
};

TopoDS_Shape box(const gp_Pnt& o, const gp_Dir& x, const gp_Dir& y, const gp_Dir& z, double x0, double x1, double y0, double y1,
                 double z0, double z1) {
    auto at = [&](double u, double v, double w) { return o.Translated(gp_Vec(x) * u + gp_Vec(y) * v + gp_Vec(z) * w); };
    BRepBuilderAPI_MakePolygon poly(at(x0, y0, z0), at(x1, y0, z0), at(x1, y1, z0), at(x0, y1, z0), Standard_True);
    return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(poly.Wire(), Standard_True).Face(), gp_Vec(z) * (z1 - z0)).Shape();
}

bool hasSolid(const TopoDS_Shape& s) { return !s.IsNull() && detail::countSolids(s) > 0; }

Result<FeatureResult> bendStrip(const TopoDS_Shape& body, const StripBend& b) {
    const double t = b.t;
    const double rho = b.R + b.K * t;
    const double ba = rho * b.angle;
    Bnd_Box bb;
    BRepBndLib::Add(body, bb);
    const double L = std::sqrt(bb.SquareExtent()) * 2 + 10.0;
    const gp_Dir X = b.sDir, Y = b.n, Z = b.lineDir;
    try {
        auto part = [&](double x0, double x1) -> Result<TopoDS_Shape> {
            auto c = commonOf(body, box(b.origin, X, Y, Z, x0, x1, -L, L, -L, L));
            if (!c) return c.error();
            return c.value().shape;
        };
        auto fixedR = part(-L, b.s0), zoneR = part(b.s0, b.s0 + ba), movingR = part(b.s0 + ba, L);
        if (!fixedR) return fixedR.error();
        if (!zoneR) return zoneR.error();
        if (!movingR) return movingR.error();
        if (!hasSolid(movingR.value())) return R::failure(ErrorCode::InvalidInput, "nothing to bend beyond the bend line");
        if (!hasSolid(fixedR.value())) return R::failure(ErrorCode::InvalidInput, "no fixed part before the bend line");
        if (!hasSolid(zoneR.value())) return R::failure(ErrorCode::InvalidInput, "the bend zone holds no material");
        const TopoDS_Shape zone = zoneR.value();
        // Полоса зоны — плоский участок листа: верхние грани на S, объём = площадь × t.
        const gp_Pln S(b.origin, b.n);
        double topArea = 0.0;
        std::vector<TopoDS_Face> tops;
        for (const TopoDS_Face& f : facesOf(zone)) {
            auto ip = interiorPoint(f);
            if (!ip || S.Distance(ip->point) > 1e-6 || ip->normal.Dot(b.n) < 1 - 1e-9) continue;
            tops.push_back(f);
            topArea += areaOf(f);
        }
        if (std::abs(topArea * t - volumeOf(zone)) > 1e-6 * std::max(1.0, volumeOf(zone)))
            return R::failure(ErrorCode::InvalidInput,
                              "the bend zone crosses other features: only a flat wall of the sheet can be bent along a line");
        // Зона гиба как зона развёртки: развёртка — плоскость S.
        SheetAnalysis an;
        an.thickness = t;
        const gp_Pnt oj = b.origin.Translated(gp_Vec(X) * b.s0);
        an.flatFrame = gp_Ax3(oj, b.n, X);
        const gp_Dir bdir = b.towardN ? b.n : b.n.Reversed();
        const double rS = b.towardN ? b.R : b.R + t;
        SheetRegion reg;
        reg.kind = SheetRegionKind::Bend;
        reg.unfolded = true;
        const gp_Pnt C = oj.Translated(gp_Vec(bdir) * rS);
        const gp_Dir fx = bdir.Reversed();
        const gp_Dir fz(gp_Vec(fx).Crossed(gp_Vec(X)));
        reg.frame = gp_Ax3(C, fz, fx);
        reg.radiusA = rS;
        reg.radiusB = b.towardN ? rS + t : rS - t;
        reg.innerRadius = b.R;
        reg.u0 = 0.0;
        reg.sigma = 1.0;
        reg.angle = b.angle;
        reg.kFactor = b.K;
        reg.neutral = rho;
        reg.devOrigin = oj;
        reg.devAlong = gp_Vec(X);
        reg.devAxis = gp_Vec(fz);
        std::vector<TopoDS_Shape> bends;
        for (const auto& f : tops) {
            auto w = wrapFlatFace(an, reg, f);
            if (!w) return R::failure(w.error().code, "bend: " + w.error().message);
            auto th = thickenFace(w.value(), -t);
            if (!th) return th.error();
            bends.push_back(th.value());
        }
        // Подвижная часть: сдвиг на −BA вдоль sDir, поворот вокруг оси гиба на α.
        gp_Trsf tr, rot;
        tr.SetTranslation(gp_Vec(X) * -ba);
        rot.SetRotation(gp_Ax1(C, fz), b.angle);
        const gp_Trsf M = rot * tr;
        const TopoDS_Shape moved = BRepBuilderAPI_Transform(movingR.value(), M, true).Shape();
        {
            BRepAlgoAPI_Common common(fixedR.value(), moved);
            if (common.IsDone() && volumeOf(common.Shape()) > 1e-6 * std::max(1.0, volumeOf(moved)))
                return R::failure(ErrorCode::InvalidInput, "flanges intersect: the bent part overlaps the body");
        }
        std::vector<TopoDS_Shape> all;
        for (const auto& s : {fixedR.value(), moved})
            for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) all.push_back(ex.Current());
        for (const auto& s : bends) all.push_back(s);
        auto fused = fuseAll(all);
        if (!fused) return R::failure(fused.error().code, "bend: " + fused.error().message);
        FeatureResult out;
        out.shape = fused.value().shape;
        out.history = detail::newHistory();
        const gp_Trsf Minv = M.Inverted();
        PointMapper fwd{{fixedR.value(), zone, movingR.value()}, [&](std::size_t z, const gp_Pnt& p) {
                            if (z == 0) return p;
                            if (z == 1) return sheetFromFlat(an, reg, p);
                            return p.Transformed(M);
                        }};
        PointMapper bwd{{makeCompound(bends), moved, fixedR.value()}, [&](std::size_t z, const gp_Pnt& p) {
                            if (z == 0) return sheetToFlat(an, reg, p);
                            if (z == 1) return p.Transformed(Minv);
                            return p;
                        }};
        matchFaceHistory(out.history, body, out.shape, fwd, bwd);
        // Роли: грани гиба (стороны A и B) — по внутренним точкам.
        for (const TopoDS_Face& f : facesOf(out.shape)) {
            auto ip = interiorPoint(f);
            if (!ip) continue;
            for (const auto& bs : bends)
                for (const TopoDS_Face& bf : facesOf(bs)) {
                    BRepAdaptor_Surface a(bf, false);
                    if (a.GetType() != GeomAbs_Cylinder) continue;
                    const double r = gp_Lin(a.Cylinder().Axis()).Distance(ip->point);
                    if (std::abs(r - a.Cylinder().Radius()) > 1e-6) continue;
                    if (gp_Lin(gp_Ax1(C, fz)).Distance(ip->point) > b.R + t + 1e-6) continue;
                    BRepAdaptor_Surface fa(f, false);
                    if (fa.GetType() != GeomAbs_Cylinder) continue;
                    const std::string role = std::abs(fa.Cylinder().Radius() - b.R) < 1e-7 ? "Bend.Inner" : "Bend.Outer";
                    bool seen = false;
                    for (const auto& [rf, rr] : out.roles) seen = seen || rf.IsSame(f);
                    if (!seen) out.roles.push_back({f, role});
                }
        }
        if (std::string p = detail::checkSolidResult(out.shape); !p.empty()) return R::failure(ErrorCode::OperationFailed, p);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("bend", e.GetMessageString()));
    }
}

struct LineOnFace {
    gp_Pnt origin;
    gp_Dir n, lineDir, sDir;
};

Result<LineOnFace> lineOnFace(const TopoDS_Face& face, const gp_Pnt& p1, const gp_Pnt& p2, bool flipSide) {
    using RL = Result<LineOnFace>;
    BRepAdaptor_Surface s(face, false);
    if (s.GetType() != GeomAbs_Plane) return RL::failure(ErrorCode::InvalidInput, "bend line must lie on a flat face of the sheet");
    auto ip = interiorPoint(face);
    if (!ip) return RL::failure(ErrorCode::InvalidInput, "face has no interior point");
    const gp_Pln pl(ip->point, ip->normal);
    if (pl.Distance(p1) > 1e-6 || pl.Distance(p2) > 1e-6) return RL::failure(ErrorCode::InvalidInput, "bend line is not in the plane of the face");
    if (p1.Distance(p2) < 1e-6) return RL::failure(ErrorCode::InvalidInput, "bend line has zero length");
    LineOnFace l;
    l.origin = p1;
    l.n = ip->normal;
    l.lineDir = gp_Dir(gp_Vec(p1, p2));
    gp_Dir side(gp_Vec(l.n).Crossed(gp_Vec(l.lineDir)));
    l.sDir = flipSide ? side.Reversed() : side;
    return l;
}

}  // namespace

Result<FeatureResult> sketchedBend(const TopoDS_Shape& body, const TopoDS_Face& face, const gp_Pnt& p1, const gp_Pnt& p2,
                                   const SketchedBendParams& p) {
    auto ok = validateSheetParams(p.sheet);
    if (!ok) return ok.error();
    if (!(p.angle > 1e-6 && p.angle < M_PI - 1e-6)) return R::failure(ErrorCode::InvalidInput, "bend angle must be in (0°, 180°)");
    auto l = lineOnFace(face, p1, p2, p.flipSide);
    if (!l) return l.error();
    StripBend b;
    b.origin = l.value().origin;
    b.n = l.value().n;
    b.lineDir = l.value().lineDir;
    b.sDir = l.value().sDir;
    b.t = p.sheet.thickness;
    b.R = p.radius > 0 ? p.radius : p.sheet.radius;
    if (b.R < 1e-6) return R::failure(ErrorCode::InvalidInput, "bend radius must be > 0");
    b.K = effectiveKFactor(p.sheet, b.R);
    b.angle = p.angle;
    b.towardN = !p.flipDirection;
    const double ba = (b.R + b.K * b.t) * b.angle;
    switch (p.position) {
        case BendLinePosition::Centerline: b.s0 = -ba / 2; break;
        case BendLinePosition::BendOutside: b.s0 = 0.0; break;
        case BendLinePosition::MaterialInside: b.s0 = -(b.R + b.t) * std::tan(b.angle / 2); break;
        case BendLinePosition::MaterialOutside: b.s0 = -b.R * std::tan(b.angle / 2); break;
    }
    return bendStrip(body, b);
}

Result<FeatureResult> jog(const TopoDS_Shape& body, const TopoDS_Face& face, const gp_Pnt& p1, const gp_Pnt& p2, const JogParams& p) {
    auto ok = validateSheetParams(p.sheet);
    if (!ok) return ok.error();
    if (!(p.angle > 1e-6 && p.angle < M_PI - 1e-6)) return R::failure(ErrorCode::InvalidInput, "jog angle must be in (0°, 180°)");
    if (!(p.offset > 0)) return R::failure(ErrorCode::InvalidInput, "jog offset must be > 0");
    auto l = lineOnFace(face, p1, p2, p.flipSide);
    if (!l) return l.error();
    const double t = p.sheet.thickness;
    const double Rr = p.radius > 0 ? p.radius : p.sheet.radius;
    if (Rr < 1e-6) return R::failure(ErrorCode::InvalidInput, "jog radius must be > 0");
    const double K = effectiveKFactor(p.sheet, Rr);
    // Подъём одноимённой стороны: (2R + s)(1 − cos α) + w·sin α = смещение.
    const double w = (p.offset - (2 * Rr + t) * (1 - std::cos(p.angle))) / std::sin(p.angle);
    if (w < -1e-9)
        return R::failure(ErrorCode::InvalidInput, "jog offset " + num(p.offset) + " is smaller than the two bends give (" +
                                                       num((2 * Rr + t) * (1 - std::cos(p.angle))) + ")");
    StripBend b1;
    b1.origin = l.value().origin;
    b1.n = l.value().n;
    b1.lineDir = l.value().lineDir;
    b1.sDir = l.value().sDir;
    b1.t = t;
    b1.R = Rr;
    b1.K = K;
    b1.angle = p.angle;
    b1.towardN = !p.flipDirection;
    auto first = bendStrip(body, b1);
    if (!first) return R::failure(first.error().code, "jog, first bend: " + first.error().message);
    // Вторая линия: на наклонной стенке на расстоянии w от конца первого гиба; гиб обратный.
    const double ba = (Rr + K * t) * p.angle;
    const gp_Dir bdir = b1.towardN ? b1.n : b1.n.Reversed();
    const double rS = b1.towardN ? Rr : Rr + t;
    const gp_Pnt C = b1.origin.Translated(gp_Vec(bdir) * rS);
    const gp_Dir fz(gp_Vec(bdir.Reversed()).Crossed(gp_Vec(b1.sDir)));
    gp_Trsf tr, rot;
    tr.SetTranslation(gp_Vec(b1.sDir) * -ba);
    rot.SetRotation(gp_Ax1(C, fz), p.angle);
    const gp_Trsf M = rot * tr;
    StripBend b2 = b1;
    b2.origin = b1.origin.Translated(gp_Vec(b1.sDir) * (ba + w)).Transformed(M);
    b2.n = b1.n.Transformed(M);
    b2.sDir = b1.sDir.Transformed(M);
    b2.lineDir = b1.lineDir.Transformed(M);
    b2.towardN = !b1.towardN;
    b2.s0 = 0.0;
    auto second = bendStrip(first.value().shape, b2);
    if (!second) return R::failure(second.error().code, "jog, second bend: " + second.error().message);
    const History secondHistory = second.value().history;
    FeatureResult out = std::move(second).value();
    History h = first.value().history;
    detail::mergeInto(h, out.history);
    out.history = h;
    for (auto& [f, role] : out.roles) role = "Jog2." + role;
    const auto firstRoles = first.value().roles;
    for (const auto& [f, role] : firstRoles) {
        if (detail::containsSubShape(out.shape, f)) {
            out.roles.push_back({f, "Jog1." + role});
            continue;
        }
        for (const TopoDS_Shape& m : secondHistory->Modified(f))
            if (detail::containsSubShape(out.shape, m)) out.roles.push_back({m, "Jog1." + role});
    }
    return out;
}

}  // namespace bendcore::modeling
