#pragma once

// Массивы уровня 2 (docs/modeling/PATTERNS_LEVEL2.md, этап A5): выбор экземпляров (пропуск и
// зеркальные), массив по кривой, по точкам и таблице, заполнение области, вариационный массив.
// Функции строят преобразования экземпляров (чистая геометрия, эталоны — аналитические) и
// применяют их к телу цели через ту же булеву операцию, что линейный и круговой массивы.

#include <bendcore/modeling/feature_table.hpp>
#include <bendcore/modeling/features.hpp>

#include <TopoDS_Edge.hxx>
#include <gp_Quaternion.hxx>

#include <array>
#include <vector>

namespace bendcore::modeling {

// Предельное число экземпляров одного массива.
inline constexpr std::size_t kMaxPatternInstances = 5000;

// Центр масс тела (объёмные свойства).
gp_Pnt centerOfMass(const TopoDS_Shape& shape);
// Тождественное преобразование (с допуском).
bool isIdentityTrsf(const gp_Trsf& t);

// Положение экземпляра: точка, куда переходит опорная точка исходного тела, и поворот вокруг неё.
struct PointPlacement {
    gp_Pnt point;
    gp_Quaternion rotation;  // по умолчанию тождественный
};

// Преобразования экземпляров: x -> point + rotation * (x - anchor). Порядок и число — как у points.
std::vector<gp_Trsf> placementsAt(const std::vector<PointPlacement>& points, const gp_Pnt& anchor);

// Выбор экземпляров. all[k] — преобразование экземпляра k (исходный экземпляр — тождественное).
// Возвращает преобразования копий, которые нужно создать, в порядке индексов: пропущенные и
// исходный экземпляр не включаются, зеркальные получают отражение. InvalidInput: индекс вне
// диапазона, пропуск или отражение исходного экземпляра. seedIsIdentity = false (вариационный
// массив): тождественный экземпляр — обычная копия.
Result<std::vector<gp_Trsf>> selectInstances(const std::vector<gp_Trsf>& all, const InstanceSelection& selection,
                                             const gp_Pnt& anchor, bool seedIsIdentity = true);

// Массив по готовым преобразованиям экземпляров: выбор экземпляров, копии инструмента и одна
// булева операция mode (как linearPattern). Число экземпляров не больше kMaxPatternInstances.
Result<FeatureResult> placeInstances(const TopoDS_Shape& target, const TopoDS_Shape& tool, FeatureMode mode,
                                     const std::vector<gp_Trsf>& all, const InstanceSelection& selection);

// Вариационный массив: у каждого экземпляра свой инструмент (исходная операция, перестроенная с
// другими параметрами) и своё положение. Зеркало — относительно anchor (центр масс исходного
// инструмента).
struct VariedInstance {
    TopoDS_Shape tool;
    gp_Trsf placement;
};
Result<FeatureResult> placeVariedInstances(const TopoDS_Shape& target, FeatureMode mode,
                                           const std::vector<VariedInstance>& instances,
                                           const InstanceSelection& selection, const gp_Pnt& anchor);

// ---------------------------------------------------------------- массив по кривой

enum class CurveSpacing { Count, Distance };
enum class CurveOrientation {
    Translate,   // перенос без поворота
    Tangent,     // исходное тело поворачивается вслед за касательной (минимальное вращение рамки)
    FaceNormal,  // ось Z рамки — нормаль грани в точке, ось X — касательная в плоскости грани
};

struct CurvePatternParams {
    CurveSpacing spacing = CurveSpacing::Count;
    int count = 5;           // число точек (Count)
    double distance = 10.0;  // шаг по длине, мм (Distance)
    double offset = 0.0;     // отступ первой точки от начала кривой по длине, мм
    CurveOrientation orientation = CurveOrientation::Translate;
    TopoDS_Face normalFace;  // грань для FaceNormal
};

// Точки кривой на равном расстоянии по длине (GCPnts_UniformAbscissa) и рамки по ориентации.
// path — рёбра в порядке обхода и с ориентацией вдоль обхода; Count: точки включают оба конца
// разомкнутой кривой, у замкнутой — count точек с шагом L / count; Distance: точки через distance
// от первой, пока помещаются. Ошибки (InvalidInput): пустой путь, разрыв цепочки, длина 0,
// count < 2 у разомкнутой (< 1 у замкнутой), distance <= 0, offset вне [0, L), точка дальше
// 1e-3 мм от грани, касательная вдоль нормали грани, больше kMaxPatternInstances точек.
Result<std::vector<PointPlacement>> curvePlacements(const std::vector<TopoDS_Edge>& path, const CurvePatternParams& params);

// Длина цепочки рёбер, мм.
Result<double> pathLength(const std::vector<TopoDS_Edge>& path);

// ---------------------------------------------------------------- заполнение области

enum class FillLayout { Square, Diamond, Concentric };

struct FillPatternParams {
    FillLayout layout = FillLayout::Square;
    double pitch1 = 10.0;  // шаг вдоль строки (Concentric — шаг между кольцами), мм
    double pitch2 = 0.0;   // шаг между строками (Square: 0 = pitch1; Diamond: 0 = pitch1 * sqrt(3) / 2);
                           // Concentric: шаг по дуге кольца (0 = pitch1)
    double margin = 0.0;   // отступ центров экземпляров от границы грани, мм
    double angle = 0.0;    // поворот сетки (Concentric: начальный угол колец), рад
    bool originAtFaceCenter = false;  // сетка от центра масс грани, иначе — от проекции опорной точки
    bool radial = false;   // Concentric: экземпляры поворачиваются вокруг нормали грани вслед за кольцом
};

// Точки сетки внутри плоской грани: узлы Square — o + i p1 e1 + j p2 e2; Diamond — то же, но
// нечётные строки сдвинуты на p1 / 2; Concentric — центр и кольца радиуса k p1 с
// floor(2 pi r / p2) точками. Узел принимается, если BRepClass_FaceClassifier даёт «внутри» (на
// границе — только при margin = 0) и расстояние до границы грани не меньше margin. Порядок:
// строки по возрастанию j, внутри строки по возрастанию i (кольца — по возрастанию k и угла).
// o — проекция anchor на плоскость грани либо центр масс грани. Ошибки: грань не плоская
// (Unsupported), pitch <= 0, margin < 0, слишком густая сетка (> kMaxPatternInstances узлов),
// ни одного узла внутри грани (InvalidInput).
struct FillResult {
    std::vector<PointPlacement> points;
    gp_Pnt origin;
    gp_Dir normal;  // внешняя нормаль грани
};
Result<FillResult> fillPlacements(const TopoDS_Face& face, const gp_Pnt& anchor, const FillPatternParams& params);

// ---------------------------------------------------------------- таблица

// Строки x, y, z, rx, ry, rz (мм, градусы: поворот Rz Ry Rx вокруг точки экземпляра в осях детали).
// relative: точка = anchor + (x, y, z); иначе — (x, y, z).
Result<std::vector<PointPlacement>> tablePlacements(const std::vector<std::array<double, 6>>& rows, bool relative,
                                                    const gp_Pnt& anchor);

}  // namespace bendcore::modeling
