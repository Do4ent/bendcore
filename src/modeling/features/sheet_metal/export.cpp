// Плоский шаблон листового тела: развёртка по параметрам листа, таблица гибов, экспорт в DXF
// (docs/modeling/SHEET_METAL.md, «Плоский шаблон»).

#include "sheet_common.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace bendcore::modeling {

using namespace sheet;

Result<FlatPattern> unfoldSheetByParams(const TopoDS_Shape& body, const TopoDS_Face& fixedFace, const SheetParams& params,
                                        SheetAnalysisOptions options) {
    options.kFactor = params.kFactor;
    if (params.kSource == KFactorSource::Din6935) {
        // K зависит от радиуса: сначала распознавание, затем K каждого гиба.
        auto an = analyzeSheet(body, fixedFace, options);
        if (!an) return an.error();
        for (const SheetRegion& r : an.value().regions)
            if (r.kind == SheetRegionKind::Bend && !r.sideA.empty())
                options.bendKFactors.push_back({r.sideA.front(), kFactorDin6935(r.innerRadius, an.value().thickness)});
    }
    return unfoldSheet(body, fixedFace, options);
}

std::vector<BendTableRow> bendTable(const FlatPattern& pattern) {
    std::vector<BendTableRow> rows;
    for (const BendLine& b : pattern.bends) {
        BendTableRow r;
        r.id = b.id;
        r.up = b.up;
        r.angleDeg = b.angle * 180.0 / M_PI;
        r.innerRadius = b.innerRadius;
        r.kFactor = b.kFactor;
        r.allowance = b.allowance;
        r.deduction = b.deduction;
        r.length = b.length;
        rows.push_back(r);
    }
    return rows;
}

namespace {

std::string fmt(double v, int digits = 3) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", digits, std::abs(v) < 0.5 * std::pow(10.0, -digits) ? 0.0 : v);
    return buf;
}

}  // namespace

std::string bendTableCsv(const FlatPattern& pattern) {
    std::ostringstream os;
    os << "id;direction;angle;radius;k;allowance;deduction;length\n";
    for (const BendTableRow& r : bendTable(pattern))
        os << r.id << ';' << (r.up ? "up" : "down") << ';' << fmt(r.angleDeg, 2) << ';' << fmt(r.innerRadius) << ';' << fmt(r.kFactor, 4) << ';'
           << fmt(r.allowance) << ';' << fmt(r.deduction) << ';' << fmt(r.length) << '\n';
    return os.str();
}

std::vector<std::vector<std::pair<double, double>>> flatPatternOutline(const FlatPattern& pattern, double tolerance) {
    const gp_Ax3& fr = pattern.frame;
    auto X = [&](const gp_Pnt& p) { return gp_Vec(fr.Location(), p).Dot(gp_Vec(fr.XDirection())) - pattern.minX; };
    auto Y = [&](const gp_Pnt& p) { return gp_Vec(fr.Location(), p).Dot(gp_Vec(fr.YDirection())) - pattern.minY; };
    std::vector<std::vector<std::pair<double, double>>> out;
    std::vector<TopoDS_Edge> done;
    for (const TopoDS_Shape& s : pattern.outline) {
        const TopoDS_Edge e = TopoDS::Edge(s);
        if (std::any_of(done.begin(), done.end(), [&](const TopoDS_Edge& x) { return x.IsSame(e); })) continue;
        done.push_back(e);
        BRepAdaptor_Curve c(e);
        std::vector<std::pair<double, double>> pts;
        if (c.GetType() == GeomAbs_Line) {
            pts = {{X(c.Value(c.FirstParameter())), Y(c.Value(c.FirstParameter()))}, {X(c.Value(c.LastParameter())), Y(c.Value(c.LastParameter()))}};
        } else {
            GCPnts_QuasiUniformDeflection q(c, std::max(tolerance, 1e-4));
            if (!q.IsDone()) continue;
            for (int i = 1; i <= q.NbPoints(); ++i) pts.push_back({X(q.Value(i)), Y(q.Value(i))});
        }
        if (pts.size() >= 2) out.push_back(std::move(pts));
    }
    return out;
}

std::array<double, 4> flatBendLine2d(const FlatPattern& pattern, const BendLine& b) {
    const gp_Ax3& fr = pattern.frame;
    auto X = [&](const gp_Pnt& p) { return gp_Vec(fr.Location(), p).Dot(gp_Vec(fr.XDirection())) - pattern.minX; };
    auto Y = [&](const gp_Pnt& p) { return gp_Vec(fr.Location(), p).Dot(gp_Vec(fr.YDirection())) - pattern.minY; };
    return {X(b.start), Y(b.start), X(b.end), Y(b.end)};
}

namespace {

class Dxf {
public:
    void pair(int code, const std::string& v) { os_ << code << '\n' << v << '\n'; }
    void pair(int code, int v) { pair(code, std::to_string(v)); }
    void real(int code, double v) { pair(code, fmt(v, 6)); }
    void layer(const std::string& name, int color, const char* ltype) {
        pair(0, "LAYER");
        pair(2, name);
        pair(70, 0);
        pair(62, color);
        pair(6, ltype);
    }
    void line(const char* layer, double x0, double y0, double x1, double y1) {
        pair(0, "LINE");
        pair(8, layer);
        real(10, x0);
        real(20, y0);
        real(30, 0);
        real(11, x1);
        real(21, y1);
        real(31, 0);
    }
    void circle(const char* layer, double x, double y, double r) {
        pair(0, "CIRCLE");
        pair(8, layer);
        real(10, x);
        real(20, y);
        real(30, 0);
        real(40, r);
    }
    void arc(const char* layer, double x, double y, double r, double a0, double a1) {
        pair(0, "ARC");
        pair(8, layer);
        real(10, x);
        real(20, y);
        real(30, 0);
        real(40, r);
        real(50, a0);
        real(51, a1);
    }
    void polyline(const char* layer, const std::vector<std::pair<double, double>>& pts) {
        pair(0, "POLYLINE");
        pair(8, layer);
        pair(66, 1);
        pair(70, 0);
        for (const auto& [x, y] : pts) {
            pair(0, "VERTEX");
            pair(8, layer);
            real(10, x);
            real(20, y);
            real(30, 0);
        }
        pair(0, "SEQEND");
        pair(8, layer);
    }
    void text(const char* layer, double x, double y, double h, const std::string& s) {
        pair(0, "TEXT");
        pair(8, layer);
        real(10, x);
        real(20, y);
        real(30, 0);
        real(40, h);
        pair(1, s);
    }
    std::string str() const { return os_.str(); }

private:
    std::ostringstream os_;
};

double deg(double rad) {
    double d = rad * 180.0 / M_PI;
    while (d < 0) d += 360.0;
    while (d >= 360.0) d -= 360.0;
    return d;
}

}  // namespace

Result<std::string> flatPatternDxf(const FlatPattern& pattern, const FlatDxfOptions& options) {
    using RS = Result<std::string>;
    if (pattern.outline.empty()) return RS::failure(ErrorCode::InvalidInput, "the flat pattern has no outline");
    const gp_Ax3& fr = pattern.frame;
    const double ox = pattern.minX, oy = pattern.minY;
    auto X = [&](const gp_Pnt& p) { return gp_Vec(fr.Location(), p).Dot(gp_Vec(fr.XDirection())) - ox; };
    auto Y = [&](const gp_Pnt& p) { return gp_Vec(fr.Location(), p).Dot(gp_Vec(fr.YDirection())) - oy; };
    Dxf d;
    d.pair(0, "SECTION");
    d.pair(2, "HEADER");
    d.pair(9, "$ACADVER");
    d.pair(1, "AC1009");
    d.pair(0, "ENDSEC");
    d.pair(0, "SECTION");
    d.pair(2, "TABLES");
    d.pair(0, "TABLE");
    d.pair(2, "LTYPE");
    d.pair(70, 2);
    d.pair(0, "LTYPE");
    d.pair(2, "CONTINUOUS");
    d.pair(70, 0);
    d.pair(3, "Solid line");
    d.pair(72, 65);
    d.pair(73, 0);
    d.real(40, 0.0);
    d.pair(0, "LTYPE");
    d.pair(2, "DASHDOT");
    d.pair(70, 0);
    d.pair(3, "Dash dot");
    d.pair(72, 65);
    d.pair(73, 4);
    d.real(40, 15.0);
    d.real(49, 10.0);
    d.real(49, -2.5);
    d.real(49, 0.0);
    d.real(49, -2.5);
    d.pair(0, "ENDTAB");
    d.pair(0, "TABLE");
    d.pair(2, "LAYER");
    d.pair(70, 4);
    d.layer("CUT", 7, "CONTINUOUS");
    d.layer("BEND_UP", 5, "DASHDOT");
    d.layer("BEND_DOWN", 1, "DASHDOT");
    d.layer("NOTES", 3, "CONTINUOUS");
    d.pair(0, "ENDTAB");
    d.pair(0, "ENDSEC");
    d.pair(0, "SECTION");
    d.pair(2, "ENTITIES");
    std::vector<TopoDS_Edge> done;
    try {
        for (const TopoDS_Shape& s : pattern.outline) {
            const TopoDS_Edge e = TopoDS::Edge(s);
            if (std::any_of(done.begin(), done.end(), [&](const TopoDS_Edge& x) { return x.IsSame(e); })) continue;
            done.push_back(e);
            BRepAdaptor_Curve c(e);
            const double t0 = c.FirstParameter(), t1 = c.LastParameter();
            if (c.GetType() == GeomAbs_Line) {
                const gp_Pnt a = c.Value(t0), b = c.Value(t1);
                d.line("CUT", X(a), Y(a), X(b), Y(b));
            } else if (c.GetType() == GeomAbs_Circle) {
                const gp_Circ circ = c.Circle();
                const gp_Pnt ctr = circ.Location();
                const bool full = std::abs(std::abs(t1 - t0) - 2 * M_PI) < 1e-9;
                if (full) {
                    d.circle("CUT", X(ctr), Y(ctr), circ.Radius());
                } else {
                    // Дуга от первой точки к последней; обход против часовой стрелки при взгляде вдоль +Z
                    // шаблона: если ось окружности смотрит против нормали шаблона или ребро идёт в обратную
                    // сторону, концы меняются.
                    const gp_Pnt a = c.Value(t0), b = c.Value(t1);
                    const bool axisUp = circ.Axis().Direction().Dot(fr.Direction()) > 0;
                    const bool forward = t1 > t0;
                    const gp_Pnt s = (axisUp == forward) ? a : b, f = (axisUp == forward) ? b : a;
                    const double a0 = std::atan2(Y(s) - Y(ctr), X(s) - X(ctr)), a1 = std::atan2(Y(f) - Y(ctr), X(f) - X(ctr));
                    d.arc("CUT", X(ctr), Y(ctr), circ.Radius(), deg(a0), deg(a1));
                }
            } else {
                GCPnts_QuasiUniformDeflection q(c, std::max(options.tolerance, 1e-4));
                if (!q.IsDone()) return RS::failure(ErrorCode::OperationFailed, "an outline curve cannot be discretized for DXF");
                std::vector<std::pair<double, double>> pts;
                for (int i = 1; i <= q.NbPoints(); ++i) pts.push_back({X(q.Value(i)), Y(q.Value(i))});
                if (pts.size() >= 2) d.polyline("CUT", pts);
            }
        }
        if (options.bendLines)
            for (const BendLine& b : pattern.bends)
                d.line(b.up ? "BEND_UP" : "BEND_DOWN", X(b.start), Y(b.start), X(b.end), Y(b.end));
        if (options.table) {
            const double w = pattern.maxX - pattern.minX, h = pattern.maxY - pattern.minY;
            double y = -6.0;
            d.text("NOTES", 0, y, 3.5, "FLAT PATTERN " + fmt(w, 2) + " x " + fmt(h, 2) + " mm");
            for (const BendTableRow& r : bendTable(pattern)) {
                y -= 5.0;
                d.text("NOTES", 0, y, 3.0,
                       r.id + " " + (r.up ? "UP" : "DOWN") + " ANGLE " + fmt(r.angleDeg, 1) + " R " + fmt(r.innerRadius, 2) + " K " + fmt(r.kFactor, 3) +
                           " BA " + fmt(r.allowance, 2) + " L " + fmt(r.length, 2));
            }
        }
    } catch (const Standard_Failure& e) {
        return RS::failure(ErrorCode::OperationFailed, std::string("DXF export: ") + e.GetMessageString());
    }
    d.pair(0, "ENDSEC");
    d.pair(0, "EOF");
    return d.str();
}

}  // namespace bendcore::modeling
