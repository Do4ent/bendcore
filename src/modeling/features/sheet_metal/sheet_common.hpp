#pragma once

// Общие части листового металла: точки граней, нормали, касательность, утолщение граней,
// перенос кривых по аффинному отображению параметров, булевы операции списком
// (docs/modeling/SHEET_METAL.md).

#include <bendcore/modeling/sheet_metal.hpp>

#include "../feature_common.hpp"

#include <Geom2d_Curve.hxx>
#include <Geom_Surface.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Ax3.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Pnt2d.hxx>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling::sheet {

using detail::History;

constexpr double kTol = 1e-6;  // мм, совпадение геометрии листа

// Точка внутри грани и внешняя нормаль в ней (ориентация грани учтена).
struct FacePoint {
    gp_Pnt point;
    gp_Dir normal;
    double u = 0.0, v = 0.0;
};
std::optional<FacePoint> interiorPoint(const TopoDS_Face& face);
// Внешняя нормаль грани в точке (u, v).
gp_Dir faceNormal(const TopoDS_Face& face, double u, double v);
// Грани по обе стороны ребра касательны (нормали сонаправлены) в середине ребра.
bool tangentAcross(const TopoDS_Edge& edge, const TopoDS_Face& f1, const TopoDS_Face& f2);

std::vector<TopoDS_Face> facesOf(const TopoDS_Shape& shape);
std::vector<TopoDS_Edge> edgesOf(const TopoDS_Shape& shape);
// Тело (solid) формы, содержащее грань; пустая форма — не найдено.
TopoDS_Shape solidContaining(const TopoDS_Shape& shape, const TopoDS_Shape& face);
bool sameShape(const std::vector<TopoDS_Face>& list, const TopoDS_Shape& s);

// Аффинное отображение плоскости: (x, y) → (a11 x + a12 y + b1, a21 x + a22 y + b2).
struct Affine2 {
    double a11 = 1, a12 = 0, a21 = 0, a22 = 1, b1 = 0, b2 = 0;
    gp_Pnt2d apply(const gp_Pnt2d& p) const {
        return gp_Pnt2d(a11 * p.X() + a12 * p.Y() + b1, a21 * p.X() + a22 * p.Y() + b2);
    }
    double det() const { return a11 * a22 - a12 * a21; }
    Affine2 inverse() const;
};
// Образ кривой [first, last] при аффинном отображении (точно: B-сплайн с преобразованными
// полюсами, отрезок прямой — отрезок).
Handle(Geom2d_Curve) mapCurve(const Handle(Geom2d_Curve)& curve, double first, double last, const Affine2& map,
                              double& newFirst, double& newLast);

// Грань на поверхности surface с контурами из 2D-кривых (в параметрах поверхности): каждый
// контур — список кривых по порядку обхода. Первый контур — внешний. Ориентация исправляется.
Result<TopoDS_Face> faceFromCurves(const Handle(Geom_Surface)& surface,
                                   const std::vector<std::vector<std::pair<Handle(Geom2d_Curve), std::pair<double, double>>>>& loops);

// Контуры грани как 2D-кривые на её поверхности в порядке обхода (внешний — первый).
using CurveLoop = std::vector<std::pair<Handle(Geom2d_Curve), std::pair<double, double>>>;
Result<std::vector<CurveLoop>> faceLoops(const TopoDS_Face& face);

// Утолщение грани листа до тела. Плоская грань — призма на |offset| (offset > 0 — по внешней
// нормали грани). Цилиндрическая — до соосного цилиндра радиуса r + offset·(±1 по нормали):
// те же 2D-кривые контуров на втором цилиндре, линейчатые боковые грани между парами рёбер
// (радиальные), сшивка в тело.
Result<TopoDS_Shape> thickenFace(const TopoDS_Face& face, double offset);

// Объединение тел списком через kernel::booleanOp (упрощение результата включено).
// history — от граней входов к результату.
struct FuseResult {
    TopoDS_Shape shape;
    History history;
};
Result<FuseResult> fuseAll(const std::vector<TopoDS_Shape>& solids);
// Пересечение / вычитание с историей.
Result<FuseResult> commonOf(const TopoDS_Shape& a, const TopoDS_Shape& b);
Result<FuseResult> cutOf(const TopoDS_Shape& a, const TopoDS_Shape& b);

// Грань без внутренних контуров (внешний контур на той же поверхности).
TopoDS_Face outerFace(const TopoDS_Face& face);

double areaOf(const TopoDS_Shape& shape);
double volumeOf(const TopoDS_Shape& shape);

// Строки-числа для сериализации.
std::string num(double v);
// Плоская грань развёртки (в плоскости an.flatFrame, нормаль +Z) → грань на цилиндре стороны A
// зоны гиба r (обратное к развёртке отображение кривых).
Result<TopoDS_Face> wrapFlatFace(const SheetAnalysis& an, const SheetRegion& r, const TopoDS_Face& f);

// Грань стороны A зоны гиба → плоская грань развёртки (нормаль +Z развёртки).
Result<TopoDS_Face> developBendFace(const SheetAnalysis& an, const SheetRegion& r, const TopoDS_Face& f);

// История граней по соответствию внутренних точек: точка грани входа → зона (первая из zones,
// которая её содержит) → map(зона, точка) → грань результата, и обратно.
struct PointMapper {
    std::vector<TopoDS_Shape> zones;
    std::function<gp_Pnt(std::size_t, const gp_Pnt&)> map;
};
void matchFaceHistory(History& h, const TopoDS_Shape& input, const TopoDS_Shape& output, const PointMapper& forward,
                      const PointMapper& backward);

}  // namespace bendcore::modeling::sheet
