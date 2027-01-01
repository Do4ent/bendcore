// Развёртка листового тела и обратное сгибание (docs/modeling/SHEET_METAL.md, «Развёртка»).
// Стенки: часть тела в зоне стенки (пересечение с призмой зоны) переносится жёстко.
// Гибы: грани стороны A разворачиваются точным аффинным отображением кривых (u, v) → (ρ·u, v)
// и выдавливаются на толщину. Части объединяются; история — по соответствию внутренних точек
// граней через отображения зон.

#include "sheet_common.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <ElCLib.hxx>
#include <ElSLib.hxx>
#include <gp_Lin.hxx>
#include <TopoDS_Iterator.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_Plane.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <sstream>

namespace bendcore::modeling {

using namespace sheet;

namespace {

constexpr double kMatchTol = 1e-5;

// Параметры (u, v) грани на цилиндре → (u, v) в системе зоны гиба.
Affine2 cylinderToRegion(const TopoDS_Face& f, const SheetRegion& r) {
    BRepAdaptor_Surface s(f, false);
    const gp_Ax3 pf = s.Cylinder().Position();
    const gp_Vec nf = gp_Vec(pf.XDirection()).Crossed(gp_Vec(pf.YDirection()));
    const gp_Vec nr = gp_Vec(r.frame.XDirection()).Crossed(gp_Vec(r.frame.YDirection()));
    const double su = nf.Dot(nr) > 0 ? 1.0 : -1.0;
    const double sv = gp_Vec(pf.Direction()).Dot(gp_Vec(r.frame.Direction())) > 0 ? 1.0 : -1.0;
    double uf0, uf1, vf0, vf1;
    BRepTools::UVBounds(f, uf0, uf1, vf0, vf1);
    const double uc = 0.5 * (uf0 + uf1), vc = 0.5 * (vf0 + vf1);
    const gp_Pnt p = s.Value(uc, vc);
    double u, v;
    ElSLib::CylinderParameters(r.frame, r.radiusA, p, u, v);
    const double ref = r.u0 + r.sigma * r.angle / 2;
    while (u - ref > M_PI) u -= 2 * M_PI;
    while (u - ref <= -M_PI) u += 2 * M_PI;
    Affine2 a;
    a.a11 = su;
    a.a12 = 0;
    a.b1 = u - su * uc;
    a.a21 = 0;
    a.a22 = sv;
    a.b2 = v - sv * vc;
    return a;
}

// (u, v) зоны гиба → координаты (x, y) плоскости развёртки.
Affine2 regionToFlat(const SheetAnalysis& an, const SheetRegion& r) {
    const gp_Vec xf(an.flatFrame.XDirection()), yf(an.flatFrame.YDirection());
    const gp_Vec o(an.flatFrame.Location(), r.devOrigin);
    const double k = r.sigma * r.neutral;
    Affine2 a;
    a.a11 = k * r.devAlong.Dot(xf);
    a.a12 = r.devAxis.Dot(xf);
    a.b1 = o.Dot(xf) - k * r.u0 * r.devAlong.Dot(xf);
    a.a21 = k * r.devAlong.Dot(yf);
    a.a22 = r.devAxis.Dot(yf);
    a.b2 = o.Dot(yf) - k * r.u0 * r.devAlong.Dot(yf);
    return a;
}

Affine2 compose(const Affine2& outer, const Affine2& inner) {
    Affine2 c;
    c.a11 = outer.a11 * inner.a11 + outer.a12 * inner.a21;
    c.a12 = outer.a11 * inner.a12 + outer.a12 * inner.a22;
    c.a21 = outer.a21 * inner.a11 + outer.a22 * inner.a21;
    c.a22 = outer.a21 * inner.a12 + outer.a22 * inner.a22;
    c.b1 = outer.a11 * inner.b1 + outer.a12 * inner.b2 + outer.b1;
    c.b2 = outer.a21 * inner.b1 + outer.a22 * inner.b2 + outer.b2;
    return c;
}

Result<std::vector<CurveLoop>> mapLoops(const std::vector<CurveLoop>& loops, const Affine2& map) {
    std::vector<CurveLoop> out;
    for (const auto& loop : loops) {
        CurveLoop l;
        for (const auto& [c, range] : loop) {
            double f, e;
            Handle(Geom2d_Curve) m = mapCurve(c, range.first, range.second, map, f, e);
            if (m.IsNull()) continue;  // вырожденный отрезок
            l.push_back({m, {f, e}});
        }
        if (!l.empty()) out.push_back(std::move(l));
    }
    return out;
}

// Ориентирует грань так, чтобы её нормаль совпала с wanted (в внутренней точке).
TopoDS_Face orientFace(TopoDS_Face f, const std::function<gp_Dir(const gp_Pnt&)>& wanted) {
    auto p = interiorPoint(f);
    if (p && p->normal.Dot(wanted(p->point)) < 0) f.Reverse();
    return f;
}

// Грань стороны A зоны гиба → плоская грань развёртки (нормаль +Z развёртки).
Result<TopoDS_Face> developFace(const SheetAnalysis& an, const SheetRegion& r, const TopoDS_Face& f) {
    auto loops = faceLoops(f);
    if (!loops) return loops.error();
    const Affine2 map = compose(regionToFlat(an, r), cylinderToRegion(f, r));
    auto mapped = mapLoops(loops.value(), map);
    if (!mapped) return mapped.error();
    Handle(Geom_Plane) plane = new Geom_Plane(an.flatFrame);
    auto face = faceFromCurves(plane, mapped.value());
    if (!face) return face.error();
    const gp_Dir z = an.flatFrame.Direction();
    return orientFace(face.value(), [&](const gp_Pnt&) { return z; });
}

// Плоская грань развёртки (в плоскости Z = 0) → грань на цилиндре стороны A зоны гиба.
Result<TopoDS_Face> wrapFace(const SheetAnalysis& an, const SheetRegion& r, const TopoDS_Face& f) {
    auto loops = faceLoops(f);
    if (!loops) return loops.error();
    BRepAdaptor_Surface s(f, false);
    if (s.GetType() != GeomAbs_Plane) return Error{ErrorCode::InvalidInput, "flat bend zone face is not planar"};
    // Параметры плоскости грани → координаты развёртки (по трём точкам).
    auto chart = [&](const gp_Pnt& p) {
        const gp_Vec d(an.flatFrame.Location(), p);
        return gp_Pnt2d(d.Dot(gp_Vec(an.flatFrame.XDirection())), d.Dot(gp_Vec(an.flatFrame.YDirection())));
    };
    const gp_Pnt2d p00 = chart(s.Value(0, 0)), p10 = chart(s.Value(1, 0)), p01 = chart(s.Value(0, 1));
    Affine2 planeToFlat;
    planeToFlat.a11 = p10.X() - p00.X();
    planeToFlat.a21 = p10.Y() - p00.Y();
    planeToFlat.a12 = p01.X() - p00.X();
    planeToFlat.a22 = p01.Y() - p00.Y();
    planeToFlat.b1 = p00.X();
    planeToFlat.b2 = p00.Y();
    const Affine2 map = compose(regionToFlat(an, r).inverse(), planeToFlat);
    auto mapped = mapLoops(loops.value(), map);
    if (!mapped) return mapped.error();
    Handle(Geom_CylindricalSurface) cyl = new Geom_CylindricalSurface(r.frame, r.radiusA);
    auto face = faceFromCurves(cyl, mapped.value());
    if (!face) return face.error();
    // Внешняя нормаль стороны A: от оси, если сторона A наружная (rB < rA), иначе к оси.
    const bool aOuter = r.radiusB < r.radiusA;
    const gp_Ax1 axis(r.frame.Location(), r.frame.Direction());
    return orientFace(face.value(), [&](const gp_Pnt& p) {
        const gp_Lin l(axis);
        const gp_Pnt c = ElCLib::Value(ElCLib::Parameter(l, p), l);
        gp_Dir d(gp_Vec(c, p));
        return aOuter ? d : d.Reversed();
    });
}

bool insideSolid(const TopoDS_Shape& solid, const gp_Pnt& p, double tol) {
    Bnd_Box box;
    BRepBndLib::Add(solid, box);
    box.Enlarge(tol);
    if (box.IsOut(p)) return false;
    BRepClass3d_SolidClassifier cls(solid, p, tol);
    return cls.State() == TopAbs_IN || cls.State() == TopAbs_ON;
}

double pointFaceDistance(const gp_Pnt& p, const TopoDS_Face& f) {
    BRepExtrema_DistShapeShape d(BRepBuilderAPI_MakeVertex(p).Vertex(), f);
    if (!d.IsDone() || d.NbSolution() == 0) return 1e300;
    return d.Value();
}

// Грань формы, содержащая точку (ближайшая в пределах tol).
std::optional<TopoDS_Face> faceAt(const std::vector<TopoDS_Face>& faces, const std::vector<Bnd_Box>& boxes, const gp_Pnt& p,
                                  double tol) {
    double best = tol;
    std::optional<TopoDS_Face> out;
    for (std::size_t i = 0; i < faces.size(); ++i) {
        if (boxes[i].IsOut(p)) continue;
        const double d = pointFaceDistance(p, faces[i]);
        if (d <= best) {
            best = d;
            out = faces[i];
        }
    }
    return out;
}

// История граней по соответствию точек: point → зона → точка в другом состоянии → грань.
struct Mapper {
    std::vector<TopoDS_Shape> zones;   // зоны в состоянии «откуда»
    std::function<gp_Pnt(std::size_t, const gp_Pnt&)> map;  // зона, точка → точка в другом состоянии
};

void matchHistory(History& h, const TopoDS_Shape& input, const TopoDS_Shape& output, const Mapper& forward,
                  const Mapper& backward) {
    const auto inFaces = facesOf(input), outFaces = facesOf(output);
    auto boxes = [](const std::vector<TopoDS_Face>& fs) {
        std::vector<Bnd_Box> b(fs.size());
        for (std::size_t i = 0; i < fs.size(); ++i) {
            BRepBndLib::Add(fs[i], b[i]);
            b[i].Enlarge(kMatchTol);
        }
        return b;
    };
    const auto inBoxes = boxes(inFaces), outBoxes = boxes(outFaces);
    std::set<std::pair<int, int>> done;
    auto indexIn = [&](const std::vector<TopoDS_Face>& fs, const TopoDS_Face& f) {
        for (std::size_t i = 0; i < fs.size(); ++i)
            if (fs[i].IsSame(f)) return int(i);
        return -1;
    };
    auto add = [&](const TopoDS_Face& a, const TopoDS_Face& b) {
        const auto key = std::make_pair(indexIn(inFaces, a), indexIn(outFaces, b));
        if (done.insert(key).second) h->AddModified(a, b);
    };
    auto run = [&](const std::vector<TopoDS_Face>& from, const Mapper& m, const std::vector<TopoDS_Face>& to,
                   const std::vector<Bnd_Box>& toBoxes, bool forwardDir) {
        for (const auto& f : from) {
            auto ip = interiorPoint(f);
            if (!ip) continue;
            for (std::size_t z = 0; z < m.zones.size(); ++z) {
                if (m.zones[z].IsNull() || !insideSolid(m.zones[z], ip->point, kMatchTol)) continue;
                const gp_Pnt q = m.map(z, ip->point);
                if (auto g = faceAt(to, toBoxes, q, kMatchTol)) {
                    if (forwardDir) add(f, *g);
                    else add(*g, f);
                }
                break;
            }
        }
    };
    run(inFaces, forward, outFaces, outBoxes, true);
    run(outFaces, backward, inFaces, inBoxes, false);
}

// ---------------------------------------------------------------- данные сгибания

void writeTrsf(std::ostream& os, const gp_Trsf& t) {
    for (int i = 1; i <= 3; ++i)
        for (int j = 1; j <= 4; ++j) os << ' ' << num(t.Value(i, j));
}
void writeAx3(std::ostream& os, const gp_Ax3& a) {
    const gp_Pnt o = a.Location();
    const gp_Dir z = a.Direction(), x = a.XDirection(), y = a.YDirection();
    os << ' ' << num(o.X()) << ' ' << num(o.Y()) << ' ' << num(o.Z()) << ' ' << num(z.X()) << ' ' << num(z.Y()) << ' '
       << num(z.Z()) << ' ' << num(x.X()) << ' ' << num(x.Y()) << ' ' << num(x.Z()) << ' ' << num(y.X()) << ' '
       << num(y.Y()) << ' ' << num(y.Z());
}
void writeXYZ(std::ostream& os, const gp_XYZ& p) { os << ' ' << num(p.X()) << ' ' << num(p.Y()) << ' ' << num(p.Z()); }

bool readAx3(std::istream& is, gp_Ax3& a) {
    double o[3], z[3], x[3], y[3];
    for (double& v : o) is >> v;
    for (double& v : z) is >> v;
    for (double& v : x) is >> v;
    for (double& v : y) is >> v;
    if (!is) return false;
    try {
        a = gp_Ax3(gp_Pnt(o[0], o[1], o[2]), gp_Dir(z[0], z[1], z[2]), gp_Dir(x[0], x[1], x[2]));
        if (gp_Vec(a.YDirection()).Dot(gp_Vec(y[0], y[1], y[2])) < 0) a.YReverse();
    } catch (const Standard_Failure&) {
        return false;
    }
    return true;
}

std::string writeFoldData(const SheetAnalysis& an, const std::vector<TopoDS_Shape>& flatZoneFaces) {
    std::ostringstream os;
    os << "bendcore-sheet-fold 1\n";
    os << "t " << num(an.thickness) << "\nframe";
    writeAx3(os, an.flatFrame);
    os << "\nregions " << an.regions.size() << "\n";
    for (const SheetRegion& r : an.regions) {
        os << (r.kind == SheetRegionKind::Wall ? "W" : "B") << ' ' << r.parent << ' ' << (r.unfolded ? 1 : 0);
        writeTrsf(os, r.toFlat);
        writeAx3(os, r.frame);
        os << ' ' << num(r.radiusA) << ' ' << num(r.radiusB) << ' ' << num(r.u0) << ' ' << num(r.sigma) << ' '
           << num(r.angle) << ' ' << num(r.neutral) << ' ' << num(r.kFactor);
        writeXYZ(os, r.devOrigin.XYZ());
        writeXYZ(os, r.devAlong.XYZ());
        writeXYZ(os, r.devAxis.XYZ());
        os << "\n";
    }
    BRep_Builder b;
    TopoDS_Compound all;
    b.MakeCompound(all);
    for (const auto& z : flatZoneFaces) b.Add(all, z);
    os << "BREP\n";
    BRepTools::Write(all, os);
    return os.str();
}

struct FoldData {
    SheetAnalysis an;
    std::vector<TopoDS_Shape> zoneFaces;  // по зонам: составное граней стороны A в развёртке
};

Result<FoldData> readFoldData(const std::string& text) {
    using R = Result<FoldData>;
    std::istringstream is(text);
    std::string tag;
    int version = 0;
    is >> tag >> version;
    if (tag != "bendcore-sheet-fold" || version != 1) return R::failure(ErrorCode::ParseError, "fold data: unknown format");
    FoldData d;
    std::string key;
    is >> key >> d.an.thickness;
    if (key != "t" || !(d.an.thickness > 0)) return R::failure(ErrorCode::ParseError, "fold data: thickness");
    is >> key;
    if (key != "frame" || !readAx3(is, d.an.flatFrame)) return R::failure(ErrorCode::ParseError, "fold data: frame");
    std::size_t n = 0;
    is >> key >> n;
    if (key != "regions" || n == 0 || n > 100000) return R::failure(ErrorCode::ParseError, "fold data: regions");
    for (std::size_t i = 0; i < n; ++i) {
        SheetRegion r;
        std::string kind;
        int unfolded = 0;
        is >> kind >> r.parent >> unfolded;
        r.kind = kind == "B" ? SheetRegionKind::Bend : SheetRegionKind::Wall;
        r.unfolded = unfolded != 0;
        double m[12];
        for (double& v : m) is >> v;
        if (!is) return R::failure(ErrorCode::ParseError, "fold data: region " + std::to_string(i));
        try {
            r.toFlat.SetValues(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11]);
        } catch (const Standard_Failure&) {
            return R::failure(ErrorCode::ParseError, "fold data: transform of region " + std::to_string(i));
        }
        if (!readAx3(is, r.frame)) return R::failure(ErrorCode::ParseError, "fold data: frame of region " + std::to_string(i));
        is >> r.radiusA >> r.radiusB >> r.u0 >> r.sigma >> r.angle >> r.neutral >> r.kFactor;
        double o[3], a[3], x[3];
        for (double& v : o) is >> v;
        for (double& v : a) is >> v;
        for (double& v : x) is >> v;
        if (!is) return R::failure(ErrorCode::ParseError, "fold data: region " + std::to_string(i));
        r.devOrigin = gp_Pnt(o[0], o[1], o[2]);
        r.devAlong = gp_Vec(a[0], a[1], a[2]);
        r.devAxis = gp_Vec(x[0], x[1], x[2]);
        r.innerRadius = std::min(r.radiusA, r.radiusB);
        d.an.regions.push_back(r);
    }
    is >> key;
    if (key != "BREP") return R::failure(ErrorCode::ParseError, "fold data: zones");
    std::getline(is, key);
    TopoDS_Shape all;
    BRep_Builder b;
    try {
        BRepTools::Read(all, is, b);
    } catch (const Standard_Failure&) {
        return R::failure(ErrorCode::ParseError, "fold data: zone geometry");
    }
    if (all.IsNull()) return R::failure(ErrorCode::ParseError, "fold data: zone geometry");
    for (TopoDS_Iterator it(all); it.More(); it.Next()) d.zoneFaces.push_back(it.Value());
    if (d.zoneFaces.size() != n) return R::failure(ErrorCode::ParseError, "fold data: zone count");
    return d;
}

TopoDS_Shape compoundOf(const std::vector<TopoDS_Shape>& shapes) {
    BRep_Builder b;
    TopoDS_Compound c;
    b.MakeCompound(c);
    for (const auto& s : shapes)
        if (!s.IsNull()) b.Add(c, s);
    return c;
}

// Зона в состоянии развёртки из граней зоны (утолщение на толщину внутрь).
Result<TopoDS_Shape> zoneSolid(const TopoDS_Shape& zoneFaces, double t) {
    std::vector<TopoDS_Shape> parts;
    for (TopExp_Explorer ex(zoneFaces, TopAbs_FACE); ex.More(); ex.Next()) {
        auto s = thickenFace(TopoDS::Face(ex.Current()), -t);
        if (!s) return s.error();
        parts.push_back(s.value());
    }
    if (parts.empty()) return Error{ErrorCode::InvalidInput, "zone without faces"};
    if (parts.size() == 1) return parts.front();
    auto f = fuseAll(parts);
    if (!f) return f.error();
    return f.value().shape;
}

// Грань без внутренних контуров, которые примыкают к граням формующих элементов.
TopoDS_Face withoutFormWires(const TopoDS_Face& face, const std::vector<TopoDS_Face>& forms, std::vector<gp_Pnt>& marks) {
    const TopoDS_Wire outer = BRepTools::OuterWire(face);
    TopoDS_Face f = TopoDS::Face(face.EmptyCopied());
    BRep_Builder b;
    b.Add(f, outer);
    for (TopExp_Explorer wx(face, TopAbs_WIRE); wx.More(); wx.Next()) {
        if (wx.Current().IsSame(outer)) continue;
        bool form = false;
        for (TopExp_Explorer ex(wx.Current(), TopAbs_EDGE); ex.More() && !form; ex.Next())
            for (const auto& ff : forms)
                for (TopExp_Explorer fe(ff, TopAbs_EDGE); fe.More(); fe.Next())
                    if (fe.Current().IsSame(ex.Current())) {
                        form = true;
                        break;
                    }
        if (form) {
            Bnd_Box box;
            BRepBndLib::Add(wx.Current(), box);
            double x0, y0, z0, x1, y1, z1;
            box.Get(x0, y0, z0, x1, y1, z1);
            marks.push_back(gp_Pnt((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2));
        } else {
            b.Add(f, wx.Current());
        }
    }
    return f;
}

double edgeLength(const TopoDS_Edge& e) {
    BRepAdaptor_Curve c(e);
    return GCPnts_AbscissaPoint::Length(c);
}

}  // namespace

namespace sheet {
Result<TopoDS_Face> wrapFlatFace(const SheetAnalysis& an, const SheetRegion& r, const TopoDS_Face& f) { return wrapFace(an, r, f); }
Result<TopoDS_Face> developBendFace(const SheetAnalysis& an, const SheetRegion& r, const TopoDS_Face& f) { return developFace(an, r, f); }
void matchFaceHistory(History& h, const TopoDS_Shape& input, const TopoDS_Shape& output, const PointMapper& forward,
                      const PointMapper& backward) {
    matchHistory(h, input, output, Mapper{forward.zones, forward.map}, Mapper{backward.zones, backward.map});
}
}  // namespace sheet

Result<FlatPattern> unfoldSheet(const TopoDS_Shape& body, const TopoDS_Face& fixedFace, const SheetAnalysisOptions& options) {
    using R = Result<FlatPattern>;
    auto analysed = analyzeSheet(body, fixedFace, options);
    if (!analysed) return analysed.error();
    const SheetAnalysis& an = analysed.value();
    const double t = an.thickness;
    if (!an.forms.empty() && !options.dropForms)
        return R::failure(ErrorCode::Unsupported,
                          "forming tools in the sheet: unfold before forming or suppress the forming tools");
    FlatPattern out;
    out.frame = an.flatFrame;
    out.warnings = an.warnings;
    try {
        std::vector<TopoDS_Shape> foldedZones(an.regions.size()), flatPieces(an.regions.size()),
            flatZoneFaces(an.regions.size());
        std::vector<gp_Pnt> marks;
        for (std::size_t i = 0; i < an.regions.size(); ++i) {
            const SheetRegion& r = an.regions[i];
            std::vector<TopoDS_Shape> zoneFaceList, pieces, foldedZoneParts;
            for (const TopoDS_Face& f : r.sideA) {
                if (r.kind == SheetRegionKind::Bend && r.unfolded) {
                    auto dev = developFace(an, r, f);
                    if (!dev) return R::failure(dev.error().code, "unfold bend: " + dev.error().message);
                    auto piece = thickenFace(dev.value(), -t);
                    if (!piece) return piece.error();
                    pieces.push_back(piece.value());
                    zoneFaceList.push_back(outerFace(dev.value()));
                    auto fz = thickenFace(f, -t);
                    if (!fz) return fz.error();
                    foldedZoneParts.push_back(fz.value());
                    continue;
                }
                // Стенка и несгибаемый гиб: часть тела в зоне переносится жёстко.
                TopoDS_Face face = f;
                bool direct = r.kind == SheetRegionKind::Bend;
                if (!an.forms.empty()) {
                    std::vector<gp_Pnt> m;
                    face = withoutFormWires(f, an.forms, m);
                    if (!m.empty()) direct = true;
                    for (const auto& p : m) marks.push_back(p.Transformed(r.toFlat));
                }
                auto zone = thickenFace(outerFace(face), -t);
                if (!zone) return zone.error();
                foldedZoneParts.push_back(zone.value());
                TopoDS_Shape piece;
                if (direct) {
                    auto th = thickenFace(face, -t);
                    if (!th) return th.error();
                    piece = th.value();
                } else {
                    auto c = commonOf(an.body, zone.value());
                    if (!c) return R::failure(c.error().code, "unfold: wall zone: " + c.error().message);
                    piece = c.value().shape;
                }
                pieces.push_back(BRepBuilderAPI_Transform(piece, r.toFlat, true).Shape());
                zoneFaceList.push_back(BRepBuilderAPI_Transform(outerFace(f), r.toFlat, true).Shape());
            }
            flatPieces[i] = compoundOf(pieces);
            foldedZones[i] = compoundOf(foldedZoneParts);
            flatZoneFaces[i] = compoundOf(zoneFaceList);
        }
        std::vector<TopoDS_Shape> all;
        double sum = 0.0;
        for (const auto& p : flatPieces)
            for (TopExp_Explorer ex(p, TopAbs_SOLID); ex.More(); ex.Next()) {
                all.push_back(ex.Current());
                sum += volumeOf(ex.Current());
            }
        auto fused = fuseAll(all);
        if (!fused) return R::failure(fused.error().code, "unfold: " + fused.error().message);
        out.shape = fused.value().shape;
        const double vol = volumeOf(out.shape);
        if (sum - vol > 1e-6 * std::max(1.0, sum))
            return R::failure(ErrorCode::InvalidInput, "the flat pattern overlaps itself (" + num(sum - vol) + " mm3)");
        if (detail::countSolids(out.shape) != 1) out.warnings.push_back("the flat pattern has " + std::to_string(detail::countSolids(out.shape)) + " solids");

        // История граней.
        out.history = detail::newHistory();
        Mapper fwd{foldedZones, [&](std::size_t z, const gp_Pnt& p) { return sheetToFlat(an, an.regions[z], p); }};
        Mapper bwd{flatPieces, [&](std::size_t z, const gp_Pnt& q) { return sheetFromFlat(an, an.regions[z], q); }};
        matchHistory(out.history, an.body, out.shape, fwd, bwd);
        for (const auto& f : an.forms) out.history->Remove(f);

        // Сторона A развёртки, габарит, контур.
        const gp_Pln flatPlane(an.flatFrame);
        Bnd_Box box;
        for (const TopoDS_Face& f : facesOf(out.shape)) {
            auto ip = interiorPoint(f);
            if (!ip || flatPlane.Distance(ip->point) > kMatchTol || ip->normal.Dot(an.flatFrame.Direction()) < 1 - 1e-9) continue;
            out.area += areaOf(f);
            for (TopExp_Explorer ex(f, TopAbs_EDGE); ex.More(); ex.Next()) out.outline.push_back(ex.Current());
        }
        {
            gp_Trsf toLocal;
            toLocal.SetTransformation(an.flatFrame);
            const TopoDS_Shape local = BRepBuilderAPI_Transform(compoundOf(out.outline), toLocal, true).Shape();
            BRepBndLib::AddOptimal(local, box, false, false);
            double z0, z1;
            box.Get(out.minX, out.minY, z0, out.maxX, out.maxY, z1);
        }
        // Линии гибов.
        int bendNo = 0;
        for (std::size_t i = 0; i < an.regions.size(); ++i) {
            const SheetRegion& r = an.regions[i];
            if (r.kind != SheetRegionKind::Bend || !r.unfolded) continue;
            BendLine bl;
            bl.region = int(i);
            bl.id = "B" + std::to_string(++bendNo);
            bl.up = r.up;
            bl.angle = r.angle;
            bl.innerRadius = r.innerRadius;
            bl.kFactor = r.kFactor;
            bl.allowance = r.neutral * r.angle;
            bl.deduction = bendDeduction(r.innerRadius, r.kFactor, t, r.angle);
            const double margin = 1.0 + (r.vMax - r.vMin);
            const gp_Pnt a = r.devOrigin.Translated(r.devAlong * (bl.allowance / 2) + r.devAxis * (r.vMin - margin));
            const gp_Pnt b = r.devOrigin.Translated(r.devAlong * (bl.allowance / 2) + r.devAxis * (r.vMax + margin));
            BRepAlgoAPI_Section sec(flatZoneFaces[i], BRepBuilderAPI_MakeEdge(a, b).Edge());
            sec.Build();
            double lo = 1e300, hi = -1e300;
            for (TopExp_Explorer ex(sec.Shape(), TopAbs_EDGE); ex.More(); ex.Next()) {
                bl.length += edgeLength(TopoDS::Edge(ex.Current()));
                for (TopExp_Explorer vx(ex.Current(), TopAbs_VERTEX); vx.More(); vx.Next()) {
                    const double s = gp_Vec(r.devOrigin, BRep_Tool::Pnt(TopoDS::Vertex(vx.Current()))).Dot(r.devAxis);
                    lo = std::min(lo, s);
                    hi = std::max(hi, s);
                }
            }
            if (hi < lo) {
                lo = r.vMin;
                hi = r.vMax;
                bl.length = hi - lo;
            }
            bl.start = r.devOrigin.Translated(r.devAlong * (bl.allowance / 2) + r.devAxis * lo);
            bl.end = r.devOrigin.Translated(r.devAlong * (bl.allowance / 2) + r.devAxis * hi);
            out.bends.push_back(bl);
        }
        for (const auto& p : marks) out.formMarks.push_back({p, "form"});
        out.foldData = writeFoldData(an, flatZoneFaces);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("unfold", e.GetMessageString()));
    }
}

Result<FeatureResult> foldFlat(const TopoDS_Shape& flat, const std::string& foldData, const std::vector<std::string>& bendIds) {
    using R = Result<FeatureResult>;
    auto data = readFoldData(foldData);
    if (!data) return data.error();
    const SheetAnalysis& an = data.value().an;
    const double t = an.thickness;
    const std::size_t n = an.regions.size();
    // Bends that were unfolded, numbered B1, B2, ... in the order of the regions (the numbering of the
    // bend table of the flat pattern). Selected bends are folded, the others stay flat.
    std::vector<std::string> ids(n);
    std::vector<std::string> available;
    {
        int no = 0;
        for (std::size_t i = 0; i < n; ++i)
            if (an.regions[i].kind == SheetRegionKind::Bend && an.regions[i].unfolded) {
                ids[i] = "B" + std::to_string(++no);
                available.push_back(ids[i]);
            }
    }
    std::vector<bool> fold(n, false);  // an unfolded bend folded by this operation
    for (std::size_t i = 0; i < n; ++i) fold[i] = !ids[i].empty() && bendIds.empty();
    for (const std::string& id : bendIds) {
        const auto it = std::find(ids.begin(), ids.end(), id);
        if (id.empty() || it == ids.end()) {
            std::string list;
            for (const auto& a : available) list += (list.empty() ? "" : ", ") + a;
            return R::failure(ErrorCode::InvalidInput, "fold: bend '" + id + "' is not an unfolded bend of the linked unfold (unfolded bends: " +
                                                           (list.empty() ? std::string("none") : list) + ")");
        }
        fold[std::size_t(it - ids.begin())] = true;
    }
    // Rigid motion of the fully folded frame of every region into the placement of this operation:
    // an unfolded bend that is not folded keeps its child walls flat, so they follow the parent wall
    // (T[child] = T[bend] * toFlat[bend]^-1 * toFlat[child]); in every other case a region moves as its
    // parent does.
    std::vector<gp_Trsf> place(n);
    for (std::size_t i = 1; i < n; ++i) {
        const SheetRegion& r = an.regions[i];
        const std::size_t p = std::size_t(r.parent);
        place[i] = place[p];
        if (r.kind == SheetRegionKind::Wall) {
            const SheetRegion& b = an.regions[p];
            if (b.kind == SheetRegionKind::Bend && b.unfolded && !fold[p]) place[i] = place[p] * b.toFlat.Inverted() * r.toFlat;
        }
    }
    auto rigid = [&](std::size_t i) { return an.regions[i].kind == SheetRegionKind::Wall || !an.regions[i].unfolded || !fold[i]; };
    FeatureResult out;
    try {
        std::vector<TopoDS_Shape> flatZones(n), foldedPieces(n);
        std::vector<TopoDS_Shape> all;
        double sumFlat = 0.0;
        const gp_Pln flatPlane(an.flatFrame);
        for (std::size_t i = 0; i < n; ++i) {
            const SheetRegion& r = an.regions[i];
            auto zone = zoneSolid(data.value().zoneFaces[i], t);
            if (!zone) return R::failure(zone.error().code, "fold: zone " + std::to_string(i) + ": " + zone.error().message);
            flatZones[i] = zone.value();
            auto piece = commonOf(flat, zone.value());
            if (!piece) return R::failure(piece.error().code, "fold: zone " + std::to_string(i) + ": " + piece.error().message);
            const TopoDS_Shape p = piece.value().shape;
            if (detail::countSolids(p) == 0) continue;  // зона вырезана целиком
            sumFlat += volumeOf(p);
            std::vector<TopoDS_Shape> parts;
            if (rigid(i)) {
                parts.push_back(BRepBuilderAPI_Transform(p, place[i] * r.toFlat.Inverted(), true).Shape());
            } else {
                double topArea = 0.0;
                for (const TopoDS_Face& f : facesOf(p)) {
                    auto ip = interiorPoint(f);
                    if (!ip || flatPlane.Distance(ip->point) > kMatchTol || ip->normal.Dot(an.flatFrame.Direction()) < 1 - 1e-9)
                        continue;
                    topArea += areaOf(f);
                    auto w = wrapFace(an, r, f);
                    if (!w) return R::failure(w.error().code, "fold bend: " + w.error().message);
                    auto s = thickenFace(w.value(), -t);
                    if (!s) return s.error();
                    parts.push_back(BRepBuilderAPI_Transform(s.value(), place[i], true).Shape());
                }
                if (std::abs(topArea * t - volumeOf(p)) > 1e-6 * std::max(1.0, volumeOf(p)))
                    out.warnings.push_back("bend zone " + std::to_string(i) + ": cut not normal to the sheet, folded from side A");
            }
            for (const auto& s : parts)
                for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) all.push_back(ex.Current());
            foldedPieces[i] = compoundOf(parts);
        }
        const double vFlat = volumeOf(flat);
        if (vFlat - sumFlat > 1e-6 * std::max(1.0, vFlat))
            return R::failure(ErrorCode::InvalidInput, "material outside the unfolded zones (" + num(vFlat - sumFlat) +
                                                           " mm3): add material before unfolding or after folding");
        if (all.empty()) return R::failure(ErrorCode::InvalidInput, "nothing to fold");
        auto fused = fuseAll(all);
        if (!fused) return R::failure(fused.error().code, "fold: " + fused.error().message);
        out.shape = fused.value().shape;
        out.history = detail::newHistory();
        // Point correspondence of the history: flat zone <-> placement of the zone in this operation.
        Mapper fwd{flatZones, [&](std::size_t z, const gp_Pnt& q) {
                       const gp_Pnt base = rigid(z) ? q.Transformed(an.regions[z].toFlat.Inverted()) : sheetFromFlat(an, an.regions[z], q);
                       return base.Transformed(place[z]);
                   }};
        Mapper bwd{foldedPieces, [&](std::size_t z, const gp_Pnt& p) {
                       const gp_Pnt base = p.Transformed(place[z].Inverted());
                       return rigid(z) ? base.Transformed(an.regions[z].toFlat) : sheetToFlat(an, an.regions[z], base);
                   }};
        matchHistory(out.history, flat, out.shape, fwd, bwd);
        if (std::string p = detail::checkSolidResult(out.shape); !p.empty()) return R::failure(ErrorCode::OperationFailed, "fold: " + p);
        return out;
    } catch (const Standard_Failure& e) {
        return R::failure(ErrorCode::OperationFailed, detail::occtMessage("fold", e.GetMessageString()));
    }
}

}  // namespace bendcore::modeling
