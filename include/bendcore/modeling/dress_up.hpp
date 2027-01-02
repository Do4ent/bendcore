#pragma once

// Скругления, фаски и оболочка уровня 2 (docs/modeling/FEATURES.md, разделы «Скругление
// уровня 2», «Фаска уровня 2», «Оболочка уровня 2»; план docs/modeling/PART_LEVEL2_PLAN.md, A2):
//   - скругление рёбер: переменный радиус (точки (t, r), линейный или гладкий закон), форма
//     сечения — круговое, коника (ρ), с непрерывной кривизной (G2), отступы в вершинах;
//   - скругление «грань — грань» (смежные наборы — по общим рёбрам, несмежные плоские
//     грани — шар, касающийся обеих граней);
//   - полное скругление (три грани, средняя заменяется);
//   - расширенный выбор рёбер: цепочка касания, все рёбра граней;
//   - фаска в вершине и асимметричная фаска с переворотом сторон (ChamferParams::flip);
//   - оболочка с разной толщиной граней.
// Каждая функция возвращает тело и историю BRepTools_History от target к результату: новые
// грани — Generated(ребро | грань | вершина входа), по ней работает топологическое именование.

#include <bendcore/modeling/features.hpp>

#include <TopoDS_Shape.hxx>

#include <string>
#include <vector>

namespace bendcore::modeling {

// ---------------------------------------------------------------- выбор рёбер

// Рёбра цепочек касания: каждое ребро edges дополняется рёбрами, которые продолжают его
// гладко (G1, угол касательных ≤ angularTolerance) и лежат на тех же двух гранях тела, что и
// цепочка (как контур BRepFilletAPI_MakeFillet). Порядок: рёбра входа, затем добавленные.
// Ошибки: InvalidInput (не ребро тела).
Result<std::vector<TopoDS_Shape>> tangentChain(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges,
                                               double angularTolerance = 1e-3);

// Все рёбра граней faces (без повторов, без вырожденных и швов). Ошибки: не грань тела.
Result<std::vector<TopoDS_Shape>> edgesOfFaces(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& faces);

// ---------------------------------------------------------------- скругление рёбер

enum class RadiusLaw {
    Linear,  // кусочно-линейный r(t) между точками
    Smooth,  // интерполяция Law_Interpol (кубический сплайн, r'(0) = r'(1) = 0)
};

enum class FilletProfile {
    Circular,             // дуга окружности (BRepFilletAPI_MakeFillet, ChFi3d_Rational)
    Conic,                // рациональная квадратичная кривая с параметром rho
    CurvatureContinuous,  // кривая Безье 4-й степени с нулевой кривизной на краях (G2 с плоскими гранями)
};

// Точка закона радиуса: t — относительный параметр по длине контура [0, 1].
struct RadiusPoint {
    double t = 0.0;
    double radius = 1.0;
};

struct FilletParams {
    double radius = 1.0;  // постоянный радиус (variable пуст)
    // Переменный радиус: точки (t, r), не меньше двух, t строго возрастает, первая t = 0,
    // последняя t = 1. t = 0 — первая вершина (TopExp::FirstVertex) первого ребра контура.
    std::vector<RadiusPoint> variable;
    RadiusLaw law = RadiusLaw::Linear;
    bool reverseLaw = false;  // t = 0 — в последней вершине контура
    FilletProfile profile = FilletProfile::Circular;
    // Коника: положение точки плеча на отрезке от середины хорды PA–PB к вершине угла X,
    // rho ∈ (0, 1): < 0.5 — эллипс, 0.5 — парабола, > 0.5 — гипербола; для угла 90° дуга
    // окружности получается при rho = √2 − 1.
    double rho = 0.5;
    // Отступы в вершинах: вершины тела, в которых сходятся три скругляемых ребра на плоских
    // гранях; скругления обрываются на расстоянии setback от вершины по каждому ребру, угол
    // закрывается заплаткой BRepFill_Filling (G1 к скруглениям и граням).
    std::vector<TopoDS_Shape> setbackVertices;
    double setback = 0.0;
};

// Скругление рёбер edges (рёбра target) по params. Ошибки: InvalidInput (параметры, рёбра),
// Unsupported (сочетание параметров или вход, для которого вариант не определён, — с причиной),
// OperationFailed (OCCT не построил скругление — с перечнем неудачных рёбер).
Result<FeatureResult> filletEdges(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& edges,
                                  const FilletParams& params);

// ---------------------------------------------------------------- скругление «грань — грань»

enum class BallSide {
    Outside,  // шар снаружи тела: скругление добавляет материал (вогнутый угол)
    Inside,   // шар внутри тела: скругление снимает материал (выпуклый угол)
};

// Скругление между наборами граней facesA и facesB радиусом radius.
// Смежные наборы (есть общие рёбра) — скругление общих рёбер (filletEdges, круговое сечение).
// Несмежные наборы: грани каждого набора лежат в одной плоскости; шар радиуса radius касается
// обеих плоскостей со стороны side, центры шаров — линия пересечения смещённых плоскостей.
// Материал между гранями и шаром добавляется (Outside) или снимается (Inside) на участке, где
// обе грани существуют. Ошибки: InvalidInput, Unsupported (неплоские несмежные грани,
// параллельные плоскости), OperationFailed (шар не касается грани внутри её контура).
Result<FeatureResult> faceFillet(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& facesA,
                                 const std::vector<TopoDS_Shape>& facesB, double radius, BallSide side);

// ---------------------------------------------------------------- полное скругление

// Полное скругление: средняя грань middle заменяется поверхностью, касательной к боковым граням
// side1, side2 и к средней грани. Все три грани плоские; боковые смотрят в разные стороны и
// примыкают к middle. Параллельные боковые грани — цилиндр радиуса w/2 (w — расстояние между ними);
// три плоскости с общим направлением (ребро с уклоном боковых граней) — цилиндр вписанной
// окружности; три независимые плоскости (ребро сужается по длине) — конус с вершиной в общей
// точке плоскостей (радиус меняется вдоль ребра линейно). У ребра (центр шара в материале)
// материал снимается, у паза — добавляется. Ошибки: InvalidInput (грани не из тела, не смежны,
// одна плоскость), Unsupported (неплоские грани, средняя грань вне боковых), OperationFailed
// (боковые грани короче радиуса, шары сходятся в точку внутри средней грани).
Result<FeatureResult> fullRoundFillet(const TopoDS_Shape& target, const TopoDS_Shape& side1,
                                      const TopoDS_Shape& middle, const TopoDS_Shape& side2);

// ---------------------------------------------------------------- фаска в вершине

// Фаска в выпуклой вершине: срез плоскостью через точки рёбер вершины на расстояниях
// distances от неё. Рёбра вершины (их должно быть ровно три) упорядочены по направлению от
// вершины: по убыванию x, затем y, затем z (сравнение с допуском 1e-9); distances[i] — для
// i-го ребра (один элемент — одно расстояние на все рёбра). Ошибки: InvalidInput
// (расстояние ≥ длины ребра, вершина не из трёх рёбер), Unsupported (вогнутая вершина,
// криволинейное ребро).
Result<FeatureResult> vertexChamfer(const TopoDS_Shape& target, const std::vector<TopoDS_Shape>& vertices,
                                    const std::vector<double>& distances);

// ---------------------------------------------------------------- оболочка уровня 2

struct FaceThickness {
    TopoDS_Shape face;
    double thickness = 1.0;  // мм, > 0, в направлении оболочки
};

// Оболочка с разной толщиной граней: грани faceThickness получают свою толщину
// (BRepOffset_MakeOffset::SetOffsetOnFace), остальные — thickness.
Result<FeatureResult> shellFaces(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& removedFaces,
                                 double thickness, ShellDirection direction,
                                 const std::vector<FaceThickness>& faceThickness);

}  // namespace bendcore::modeling
