// Weldments, stage C2b (docs/modeling/FRAMES.md, sections 8 and 9): end caps, gussets, plates and fillet welds.

#include <bendcore/modeling/weldments.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakeOffset.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformAbscissa.hxx>
#include <GProp_GProps.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <ShapeFix_Face.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Pln.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace bendcore::modeling {

namespace {

using R = Result<WeldPart>;

constexpr double kTol = 1e-4;

std::string fmt(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.4g", v);
    return buf;
}

double volumeOf(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return std::abs(p.Mass());
}

double areaOf(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(s, p);
    return std::abs(p.Mass());
}

gp_Pnt centreOf(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::SurfaceProperties(s, p);
    return p.CentreOfMass();
}

bool finitePositive(double v) { return std::isfinite(v) && v > 0.0; }

// Outward normal of a planar face of a solid; false when the face is not planar.
bool outwardNormal(const TopoDS_Face& f, gp_Dir& n, gp_Pln* plane = nullptr) {
    BRepAdaptor_Surface s(f);
    if (s.GetType() != GeomAbs_Plane) return false;
    const gp_Pln pl = s.Plane();
    n = pl.Axis().Direction();
    if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
    if (plane) *plane = pl;
    return true;
}

// A planar face from a wire, with the orientation fixed.
TopoDS_Face faceFromWire(const gp_Pln& pl, const TopoDS_Wire& w) {
    BRepBuilderAPI_MakeFace mk(pl, w, true);
    ShapeFix_Face fix(mk.Face());
    fix.FixOrientation();
    fix.Perform();
    return TopoDS::Face(fix.Face());
}

// The face of a member at one end: the planar face whose outward normal is the closest to the axis direction there.
bool endFace(const FrameMember& m, const TopoDS_Shape& solid, bool atEnd, TopoDS_Face& face, gp_Dir& out, gp_Pln& plane) {
    const double sign = atEnd ? 1.0 : -1.0;
    double bestKey = -1e300, bestArea = 0.0;
    bool found = false;
    for (TopExp_Explorer ex(solid, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        gp_Dir n;
        gp_Pln pl;
        if (!outwardNormal(f, n, &pl)) continue;
        if (gp_Vec(n).Dot(gp_Vec(m.direction)) * sign < 0.2) continue;
        const double key = gp_Vec(m.origin, centreOf(f)).Dot(gp_Vec(m.direction)) * sign;
        const double area = areaOf(f);
        if (!found || key > bestKey + kTol || (std::abs(key - bestKey) <= kTol && area > bestArea)) {
            found = true;
            bestKey = key;
            bestArea = area;
            face = f;
            out = n;
            plane = pl;
        }
    }
    return found;
}

// The first wire of the result of an offset.
bool firstWire(const TopoDS_Shape& s, TopoDS_Wire& w) {
    TopExp_Explorer ex(s, TopAbs_WIRE);
    if (!ex.More()) return false;
    w = TopoDS::Wire(ex.Current());
    return true;
}

// The contour face shrunk by `inset` (a wire of the face must be the only wire of its face).
Result<TopoDS_Face> shrink(const gp_Pln& pl, const TopoDS_Face& face, double inset) {
    using F = Result<TopoDS_Face>;
    if (inset <= 0.0) return face;
    const double a0 = areaOf(face);
    for (double sign : {-1.0, 1.0}) {
        BRepOffsetAPI_MakeOffset mk(face, GeomAbs_Arc);
        mk.Perform(sign * inset);
        TopoDS_Wire w;
        if (!mk.IsDone() || !firstWire(mk.Shape(), w)) continue;
        TopoDS_Face f = faceFromWire(pl, w);
        const double a = areaOf(f);
        if (a > 1e-9 && a < a0) return f;
    }
    return F::failure(ErrorCode::InvalidInput, "the inset " + fmt(inset) + " mm is larger than the contour allows");
}

WeldPart finish(const std::string& kind, const std::string& size, double thickness, double area, const TopoDS_Shape& solid) {
    WeldPart p;
    p.kind = kind;
    p.size = size;
    p.thickness = thickness;
    p.area = area;
    p.solid = solid;
    p.volume = volumeOf(solid);
    p.mass = p.volume * 1e-9 * kFrameSteelDensity;
    return p;
}

TopoDS_Shape prism(const TopoDS_Face& f, const gp_Vec& v) {
    BRepPrimAPI_MakePrism mk(f, v);
    if (!mk.IsDone()) return TopoDS_Shape();
    TopoDS_Shape s = mk.Shape();
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    if (p.Mass() < 0.0) s.Reverse();
    return s;
}

// The free face of a prism: the planar face with the largest centre projection on `n`.
TopoDS_Face topFace(const TopoDS_Shape& solid, const gp_Dir& n) {
    TopoDS_Face best;
    double bestKey = -1e300;
    for (TopExp_Explorer ex(solid, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        gp_Dir fn;
        if (!outwardNormal(f, fn)) continue;
        if (gp_Vec(fn).Dot(gp_Vec(n)) < 0.99) continue;
        const double key = gp_Vec(gp_Pnt(0, 0, 0), centreOf(f)).Dot(gp_Vec(n));
        if (best.IsNull() || key > bestKey) {
            best = f;
            bestKey = key;
        }
    }
    return best;
}

Result<TopoDS_Shape> chamfered(const TopoDS_Shape& solid, const gp_Dir& n, double c, double thickness) {
    using S = Result<TopoDS_Shape>;
    if (c <= 0.0) return solid;
    if (c >= thickness) return S::failure(ErrorCode::InvalidInput, "the chamfer " + fmt(c) + " mm must be smaller than the thickness " + fmt(thickness) + " mm");
    const TopoDS_Face top = topFace(solid, n);
    if (top.IsNull()) return S::failure(ErrorCode::InvalidInput, "the free face of the part was not found for the chamfer");
    BRepFilletAPI_MakeChamfer mk(solid);
    for (TopExp_Explorer ex(top, TopAbs_EDGE); ex.More(); ex.Next()) mk.Add(c, TopoDS::Edge(ex.Current()));
    mk.Build();
    if (!mk.IsDone()) return S::failure(ErrorCode::OperationFailed, "the chamfer of " + fmt(c) + " mm does not fit the part");
    return mk.Shape();
}

}  // namespace

// ---------------------------------------------------------------- end cap

Result<WeldPart> makeEndCap(const FrameMember& m, const TopoDS_Shape& solid, const EndCapSpec& spec) {
    if (!finitePositive(spec.thickness)) return R::failure(ErrorCode::InvalidInput, "the thickness of the cap must be a number > 0");
    if (!(spec.inset >= 0.0) || !std::isfinite(spec.inset)) return R::failure(ErrorCode::InvalidInput, "the inset must be a number >= 0");
    if (!(spec.chamfer >= 0.0) || !std::isfinite(spec.chamfer)) return R::failure(ErrorCode::InvalidInput, "the chamfer must be a number >= 0");
    if (spec.end != "start" && spec.end != "end") return R::failure(ErrorCode::InvalidInput, "the end must be 'start' or 'end'");
    if (spec.contour != "outer" && spec.contour != "inner") return R::failure(ErrorCode::InvalidInput, "the contour must be 'outer' or 'inner'");
    TopoDS_Face face;
    gp_Dir n;
    gp_Pln pl;
    if (!endFace(m, solid, spec.end == "end", face, n, pl))
        return R::failure(ErrorCode::InvalidInput, m.bodyName + ": no planar end face at the " + spec.end + " of the member");
    const TopoDS_Wire outer = BRepTools::OuterWire(face);
    TopoDS_Face contour;
    gp_Vec dir(n);
    if (spec.contour == "outer") {
        contour = faceFromWire(pl, outer);
    } else {
        std::vector<TopoDS_Wire> inner;
        for (TopExp_Explorer ex(face, TopAbs_WIRE); ex.More(); ex.Next()) {
            const TopoDS_Wire w = TopoDS::Wire(ex.Current());
            if (!w.IsSame(outer)) inner.push_back(w);
        }
        if (inner.empty()) return R::failure(ErrorCode::InvalidInput, m.bodyName + ": the profile has no inner contour (it is not hollow)");
        if (inner.size() > 1) return R::failure(ErrorCode::InvalidInput, m.bodyName + ": the profile has several inner contours");
        contour = faceFromWire(pl, inner.front());
        dir.Reverse();
    }
    auto shrunk = shrink(pl, contour, spec.inset);
    if (!shrunk) return R::failure(shrunk.error().code, m.bodyName + ": " + shrunk.error().message);
    const double area = areaOf(shrunk.value());
    TopoDS_Shape solidCap = prism(shrunk.value(), dir * spec.thickness);
    if (solidCap.IsNull()) return R::failure(ErrorCode::OperationFailed, m.bodyName + ": the cap could not be extruded");
    auto cut = chamfered(solidCap, n, spec.chamfer, spec.thickness);
    if (!cut) return R::failure(cut.error().code, m.bodyName + ": " + cut.error().message);
    std::string size = m.profile.designation + " t=" + fmt(spec.thickness);
    if (spec.contour == "inner") size += " in";
    if (spec.inset > 0.0) size += " s=" + fmt(spec.inset);
    if (spec.chamfer > 0.0) size += " c=" + fmt(spec.chamfer);
    WeldPart p = finish("EndCap", size, spec.thickness, area, cut.value());
    p.host = m.bodyName;
    return p;
}

// ---------------------------------------------------------------- gusset

Result<WeldPart> makeGusset(const FrameMember& a, const FrameMember& b, const GussetSpec& spec) {
    if (!finitePositive(spec.legA) || !finitePositive(spec.legB)) return R::failure(ErrorCode::InvalidInput, "the legs of the gusset must be numbers > 0");
    if (!finitePositive(spec.thickness)) return R::failure(ErrorCode::InvalidInput, "the thickness of the gusset must be a number > 0");
    if (!(spec.chamfer >= 0.0) || !std::isfinite(spec.chamfer)) return R::failure(ErrorCode::InvalidInput, "the chamfer must be a number >= 0");
    if (spec.chamfer >= std::min(spec.legA, spec.legB)) return R::failure(ErrorCode::InvalidInput, "the chamfer must be smaller than both legs");
    if (spec.position != "center" && spec.position != "edge" && spec.position != "edge-back")
        return R::failure(ErrorCode::InvalidInput, "the position must be 'center', 'edge' or 'edge-back'");
    // The joint: the closest points of the two axes (segments).
    const gp_Vec ua(a.direction), ub(b.direction);
    const gp_Vec w0(b.origin, a.origin);
    const double A = 1.0, B = ua.Dot(ub), C = 1.0, D = ua.Dot(w0), E = ub.Dot(w0);
    const double den = A * C - B * B;
    if (den < 1e-9) return R::failure(ErrorCode::InvalidInput, "the members " + a.bodyName + " and " + b.bodyName + " are parallel: no gusset between them");
    double s = (B * E - C * D) / den, t = (A * E - B * D) / den;
    const double tol = 1.0;
    if (s < -tol || s > a.axisLength + tol || t < -tol || t > b.axisLength + tol)
        return R::failure(ErrorCode::InvalidInput, "the axes of " + a.bodyName + " and " + b.bodyName + " do not meet");
    const gp_Pnt pa = a.origin.Translated(ua * s), pb = b.origin.Translated(ub * t);
    if (pa.Distance(pb) > tol) return R::failure(ErrorCode::InvalidInput, "the members " + a.bodyName + " and " + b.bodyName + " do not meet (the axes are " + fmt(pa.Distance(pb)) + " mm apart)");
    const gp_Pnt P((pa.X() + pb.X()) / 2, (pa.Y() + pb.Y()) / 2, (pa.Z() + pb.Z()) / 2);
    // The legs go from the joint along the longer part of each member.
    const gp_Vec da = (s > a.axisLength / 2.0) ? ua.Reversed() : ua;
    const gp_Vec db = (t > b.axisLength / 2.0) ? ub.Reversed() : ub;
    gp_Vec n = da.Crossed(db);
    const double sinT = n.Magnitude();
    n.Normalize();
    const double c = spec.chamfer;
    std::vector<gp_Pnt> poly;
    if (c > 0.0) {
        poly = {P.Translated(da * c), P.Translated(da * spec.legA), P.Translated(db * spec.legB), P.Translated(db * c)};
    } else {
        poly = {P, P.Translated(da * spec.legA), P.Translated(db * spec.legB)};
    }
    const double z0 = spec.position == "center" ? -spec.thickness / 2.0 : spec.position == "edge" ? 0.0 : -spec.thickness;
    BRepBuilderAPI_MakePolygon pg;
    for (auto q : poly) pg.Add(q.Translated(n * (spec.offset + z0)));
    pg.Close();
    BRepBuilderAPI_MakeFace mkf(pg.Wire(), true);
    if (!mkf.IsDone()) return R::failure(ErrorCode::OperationFailed, "the gusset contour could not be built");
    const TopoDS_Shape sol = prism(mkf.Face(), n * spec.thickness);
    if (sol.IsNull()) return R::failure(ErrorCode::OperationFailed, "the gusset could not be extruded");
    const double area = (spec.legA * spec.legB - c * c) * sinT / 2.0;
    WeldPart p = finish("Gusset", "a=" + fmt(spec.legA) + " b=" + fmt(spec.legB) + " t=" + fmt(spec.thickness) + (c > 0 ? " c=" + fmt(c) : ""), spec.thickness, area, sol);
    p.host = a.bodyName;
    p.host2 = b.bodyName;
    return p;
}

// ---------------------------------------------------------------- plate

Result<WeldPart> makePlate(const FrameMember& m, const TopoDS_Shape& solid, const PlateSpec& spec) {
    if (!finitePositive(spec.length) || !finitePositive(spec.width) || !finitePositive(spec.thickness))
        return R::failure(ErrorCode::InvalidInput, "the length, width and thickness of the plate must be numbers > 0");
    if (!std::isfinite(spec.offsetStart) || !std::isfinite(spec.offsetSide)) return R::failure(ErrorCode::InvalidInput, "the offsets must be numbers");
    if (spec.face.size() != 2 || (spec.face[0] != '+' && spec.face[0] != '-') || (spec.face[1] != 'x' && spec.face[1] != 'y'))
        return R::failure(ErrorCode::InvalidInput, "the face must be '+x', '-x', '+y' or '-y'");
    const gp_Vec x(m.xdir), y = gp_Vec(m.direction).Crossed(gp_Vec(m.xdir));
    gp_Vec want = spec.face[1] == 'x' ? x : y;
    if (spec.face[0] == '-') want.Reverse();
    TopoDS_Face face;
    double bestKey = -1e300;
    gp_Dir n;
    for (TopExp_Explorer ex(solid, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face f = TopoDS::Face(ex.Current());
        gp_Dir fn;
        if (!outwardNormal(f, fn)) continue;
        if (gp_Vec(fn).Dot(want) < 0.999) continue;
        const double key = gp_Vec(m.origin, centreOf(f)).Dot(want);
        if (face.IsNull() || key > bestKey + kTol) {
            face = f;
            bestKey = key;
            n = fn;
        }
    }
    if (face.IsNull()) return R::failure(ErrorCode::InvalidInput, m.bodyName + ": the member has no planar face '" + spec.face + "'");
    const gp_Vec nv(n), u(m.direction);
    const gp_Vec wv = nv.Crossed(u);
    const gp_Pnt fc = centreOf(face);
    const double dist = gp_Vec(fc, m.origin).Dot(nv);
    const gp_Pnt o = m.origin.Translated(nv * (-dist));
    const gp_Pnt p0 = o.Translated(u * spec.offsetStart + wv * (spec.offsetSide - spec.width / 2.0));
    BRepBuilderAPI_MakePolygon pg(p0, p0.Translated(u * spec.length), p0.Translated(u * spec.length + wv * spec.width), p0.Translated(wv * spec.width), true);
    BRepBuilderAPI_MakeFace mkf(pg.Wire(), true);
    if (!mkf.IsDone()) return R::failure(ErrorCode::OperationFailed, "the plate contour could not be built");
    const double area = spec.length * spec.width;
    BRepAlgoAPI_Common common(mkf.Face(), face);
    const double inside = common.IsDone() ? areaOf(common.Shape()) : 0.0;
    if (inside < area * (1.0 - 1e-4))
        return R::failure(ErrorCode::InvalidInput, m.bodyName + ": the plate " + fmt(spec.length) + "x" + fmt(spec.width) + " leaves the face '" + spec.face + "'");
    const TopoDS_Shape sol = prism(mkf.Face(), nv * spec.thickness);
    if (sol.IsNull()) return R::failure(ErrorCode::OperationFailed, "the plate could not be extruded");
    WeldPart p = finish("Plate", fmt(spec.length) + "x" + fmt(spec.width) + "x" + fmt(spec.thickness), spec.thickness, area, sol);
    p.host = m.bodyName;
    return p;
}

// ---------------------------------------------------------------- welds

Result<std::string> weldJointDesignation(const std::string& text, bool fillet) {
    using S = Result<std::string>;
    // Cyrillic С У Т Н in UTF-8, and their Latin look-alikes.
    std::string t = text;
    t.erase(std::remove_if(t.begin(), t.end(), [](unsigned char c) { return std::isspace(c) != 0; }), t.end());
    std::string letter, digits;
    std::size_t i = 0;
    auto starts = [&](const char* s) { return t.compare(i, std::char_traits<char>::length(s), s) == 0; };
    char kind = 0;
    if (starts("\xD0\xA1")) { kind = 'S'; i += 2; }       // С
    else if (starts("\xD0\xA3")) { kind = 'U'; i += 2; }  // У
    else if (starts("\xD0\xA2")) { kind = 'T'; i += 2; }  // Т
    else if (starts("\xD0\x9D")) { kind = 'N'; i += 2; }  // Н
    else if (i < t.size()) {
        switch (t[i]) {
            case 'C': case 'c': kind = 'S'; break;
            case 'Y': case 'y': case 'U': case 'u': kind = 'U'; break;
            case 'T': case 't': kind = 'T'; break;
            case 'H': case 'h': case 'N': case 'n': kind = 'N'; break;
            default: break;
        }
        if (kind) ++i;
    }
    digits = t.substr(i);
    const bool digitsOk = !digits.empty() && digits.size() <= 2 && std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c) != 0; }) && std::stoi(digits) >= 1;
    if (!kind || !digitsOk) return S::failure(ErrorCode::InvalidInput, "the joint designation '" + text + "' is not of the form \xD0\xA2" "1, \xD0\xA3" "4, \xD0\x9D" "1, \xD0\xA1" "2 (letter and number)");
    if (fillet && kind == 'S') return S::failure(ErrorCode::InvalidInput, "a fillet weld does not fit a butt joint (С): use У, Т or Н");
    static const char* names[] = {"\xD0\xA1", "\xD0\xA3", "\xD0\xA2", "\xD0\x9D"};
    const char* l = kind == 'S' ? names[0] : kind == 'U' ? names[1] : kind == 'T' ? names[2] : names[3];
    return std::string(l) + std::to_string(std::stoi(digits));
}

Result<std::string> weldStandardTitle(const std::string& standard) {
    using S = Result<std::string>;
    if (standard == "GOST 5264") return std::string("\xD0\x93\xD0\x9E\xD0\xA1\xD0\xA2 5264-80");
    if (standard == "GOST 14771") return std::string("\xD0\x93\xD0\x9E\xD0\xA1\xD0\xA2 14771-76");
    return S::failure(ErrorCode::InvalidInput, "the standard of the weld must be 'GOST 5264' or 'GOST 14771', not '" + standard + "'");
}

WeldMark weldMark(const WeldSeam& seam) {
    auto comma = [](double v) {
        std::string t = fmt(v);
        std::replace(t.begin(), t.end(), '.', ',');
        return t;
    };
    WeldMark m;
    auto title = weldStandardTitle(seam.standard);
    m.standardText = (title ? title.value() : seam.standard) + "-" + seam.designation;
    m.sizeText = comma(seam.leg);
    if (seam.dashLength > 0.0) m.sizeText += "-" + comma(seam.dashLength) + (seam.pattern == "staggered" ? "/" : "Z") + comma(seam.pitch);
    m.fillet = seam.kind != "butt";
    m.contour = seam.contour;
    m.field = seam.field;
    m.visible = seam.visible;
    return m;
}

namespace {

struct Contact {
    TopoDS_Face f1, f2, overlap;
    gp_Dir n1;
};

std::vector<Contact> contacts(const TopoDS_Shape& host, const TopoDS_Shape& attached) {
    struct FaceInfo {
        TopoDS_Face face;
        gp_Dir n;
        gp_Pln pl;
        Bnd_Box box;
    };
    auto collect = [](const TopoDS_Shape& s) {
        std::vector<FaceInfo> out;
        for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
            FaceInfo fi;
            fi.face = TopoDS::Face(ex.Current());
            if (!outwardNormal(fi.face, fi.n, &fi.pl)) continue;
            BRepBndLib::Add(fi.face, fi.box);
            fi.box.Enlarge(kTol * 10);
            out.push_back(std::move(fi));
        }
        return out;
    };
    const auto fa = collect(host), fb = collect(attached);
    std::vector<Contact> out;
    for (const auto& a : fa)
        for (const auto& b : fb) {
            if (gp_Vec(a.n).Dot(gp_Vec(b.n)) > -1.0 + 1e-9) continue;
            if (a.box.IsOut(b.box)) continue;
            if (std::abs(a.pl.Distance(b.pl.Location())) > kTol) continue;
            BRepAlgoAPI_Common common(a.face, b.face);
            if (!common.IsDone()) continue;
            for (TopExp_Explorer ex(common.Shape(), TopAbs_FACE); ex.More(); ex.Next()) {
                const TopoDS_Face o = TopoDS::Face(ex.Current());
                if (areaOf(o) > 1e-6) out.push_back({a.face, b.face, o, a.n});
            }
        }
    return out;
}

bool onBoundary(const TopoDS_Face& f, const gp_Pnt& p) {
    const TopoDS_Vertex v = BRepBuilderAPI_MakeVertex(p);
    for (TopExp_Explorer ex(f, TopAbs_WIRE); ex.More(); ex.Next()) {
        BRepExtrema_DistShapeShape d(v, ex.Current());
        if (d.IsDone() && d.Value() < kTol * 10) return true;
    }
    return false;
}

// Dashes of an edge of length L as [from, to] pairs.
std::vector<std::pair<double, double>> dashes(double L, double dash, double pitch) {
    std::vector<std::pair<double, double>> out;
    if (dash <= 0.0) {
        out.emplace_back(0.0, L);
        return out;
    }
    for (double s = 0.0; s < L - 1e-9; s += pitch) out.emplace_back(s, std::min(s + dash, L));
    return out;
}

}  // namespace

Result<WeldBuild> makeWeld(const TopoDS_Shape& host, const TopoDS_Shape& attached, const WeldSpec& spec) {
    using W = Result<WeldBuild>;
    if (spec.kind != "cosmetic" && spec.kind != "fillet") return W::failure(ErrorCode::InvalidInput, "the kind of the weld must be 'cosmetic' or 'fillet'");
    const bool fillet = spec.kind == "fillet";
    auto title = weldStandardTitle(spec.standard);
    if (!title) return W::failure(title.error().code, title.error().message);
    auto joint = weldJointDesignation(spec.designation, fillet);
    if (!joint) return W::failure(joint.error().code, joint.error().message);
    if (!finitePositive(spec.leg)) return W::failure(ErrorCode::InvalidInput, "the leg k of the weld must be a number > 0");
    if (!(spec.dash >= 0.0) || !(spec.pitch >= 0.0) || !std::isfinite(spec.dash) || !std::isfinite(spec.pitch))
        return W::failure(ErrorCode::InvalidInput, "the dash and the pitch must be numbers >= 0");
    if (spec.dash > 0.0 && spec.pitch < spec.dash) return W::failure(ErrorCode::InvalidInput, "the pitch of an intermittent seam must be at least the dash length");
    if (spec.dash <= 0.0 && spec.pitch > 0.0) return W::failure(ErrorCode::InvalidInput, "a pitch is given without a dash length");
    if (spec.pattern != "chain" && spec.pattern != "staggered") return W::failure(ErrorCode::InvalidInput, "the pattern must be 'chain' or 'staggered'");

    const auto cs = contacts(host, attached);
    if (cs.empty()) return W::failure(ErrorCode::InvalidInput, "the bodies have no contact: no face of one lies on a face of the other with the opposite normal");

    WeldBuild out;
    WeldSeam& seam = out.seam;
    seam.kind = spec.kind;
    seam.standard = spec.standard;
    seam.designation = joint.value();
    seam.leg = spec.leg;
    seam.dashLength = spec.dash;
    seam.pitch = spec.pitch;
    seam.pattern = spec.pattern;
    seam.contour = spec.contour;
    seam.field = spec.field;
    seam.visible = spec.visible;
    bool anchored = false;
    const double k = spec.leg;
    for (const auto& c : cs) {
        const TopoDS_Wire outerWire = BRepTools::OuterWire(c.overlap);
        for (TopExp_Explorer wx(c.overlap, TopAbs_WIRE); wx.More(); wx.Next()) {
            const TopoDS_Wire wire = TopoDS::Wire(wx.Current());
            if (!spec.inner && !wire.IsSame(outerWire)) continue;
            for (TopExp_Explorer ex(wire, TopAbs_EDGE); ex.More(); ex.Next()) {
                const TopoDS_Edge e = TopoDS::Edge(ex.Current());
                BRepAdaptor_Curve cu(e);
                const double f = cu.FirstParameter(), l = cu.LastParameter();
                const gp_Pnt pm = cu.Value((f + l) / 2.0);
                const bool onAttached = onBoundary(c.f2, pm);
                const bool onHost = onBoundary(c.f1, pm);
                gp_Vec tangent;
                gp_Pnt tmp;
                cu.D1((f + l) / 2.0, tmp, tangent);
                if (tangent.Magnitude() < 1e-12) continue;
                tangent.Normalize();
                gp_Vec u = tangent.Crossed(gp_Vec(c.n1));
                u.Normalize();
                BRepClass_FaceClassifier cl(c.overlap, pm.Translated(u * 1e-3), 1e-7);
                if (cl.State() == TopAbs_IN) u.Reverse();
                const gp_Vec w = (onAttached || !onHost) ? gp_Vec(c.n1) : gp_Vec(c.n1).Reversed();
                ++seam.edgeCount;
                if (!anchored) {
                    seam.anchor = pm;
                    anchored = true;
                }
                const bool line = cu.GetType() == GeomAbs_Line;
                const gp_Pnt p0 = cu.Value(f), p1 = cu.Value(l);
                if (line) {
                    const double L = p0.Distance(p1);
                    const gp_Vec dv(p0, p1);
                    const gp_Vec dn = dv / L;
                    for (auto [from, to] : dashes(L, spec.dash, spec.pitch)) {
                        const gp_Pnt a = p0.Translated(dn * from), b = p0.Translated(dn * to);
                        seam.length += to - from;
                        seam.segments.emplace_back(a, b);
                        if (!fillet) continue;
                        BRepBuilderAPI_MakePolygon pg(a, a.Translated(u * k), a.Translated(w * k), true);
                        BRepBuilderAPI_MakeFace mkf(pg.Wire(), true);
                        if (!mkf.IsDone()) return W::failure(ErrorCode::OperationFailed, "the section of the weld could not be built");
                        TopoDS_Shape s = prism(mkf.Face(), gp_Vec(a, b));
                        if (s.IsNull()) return W::failure(ErrorCode::OperationFailed, "the weld could not be extruded along an edge");
                        out.solids.push_back(s);
                    }
                } else {
                    GProp_GProps lp;
                    BRepGProp::LinearProperties(e, lp);
                    seam.length += lp.Mass();
                    GCPnts_QuasiUniformAbscissa pts(cu, 9);
                    if (pts.IsDone())
                        for (int i = 1; i < pts.NbPoints(); ++i) seam.segments.emplace_back(cu.Value(pts.Parameter(i)), cu.Value(pts.Parameter(i + 1)));
                    if (!fillet) continue;
                    BRepBuilderAPI_MakePolygon pg(p0, p0.Translated(u * k), p0.Translated(w * k), true);
                    BRepBuilderAPI_MakeFace mkf(pg.Wire(), true);
                    BRepOffsetAPI_MakePipe pipe(BRepBuilderAPI_MakeWire(e).Wire(), mkf.Face());
                    pipe.Build();
                    if (!pipe.IsDone()) return W::failure(ErrorCode::OperationFailed, "the weld could not be swept along a curved edge");
                    TopoDS_Shape s = pipe.Shape();
                    out.solids.push_back(s);
                }
            }
        }
    }
    if (seam.edgeCount == 0) return W::failure(ErrorCode::InvalidInput, "the contact has no edges to weld");
    for (const auto& s : out.solids) seam.volume += volumeOf(s);
    seam.mass = seam.volume * 1e-9 * kFrameSteelDensity;
    return out;
}

}  // namespace bendcore::modeling
