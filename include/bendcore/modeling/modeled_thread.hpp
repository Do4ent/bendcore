#pragma once

// Пружины и моделированная резьба (docs/modeling/CURVES_LEVEL2.md, этап B2a): сечение движется по
// винтовой линии в режиме «бинормаль» (BRepOffsetAPI_MakePipeShell::SetMode(gp_Dir)) — винтовое
// движение без вращения сечения вокруг касательной. Резьба — канавка основного профиля метрической
// резьбы ГОСТ 9150 / ISO 68-1, вырезанная на цилиндрической грани.

#include <bendcore/modeling/curves.hpp>
#include <bendcore/modeling/features.hpp>

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>

#include <optional>
#include <utility>
#include <vector>

namespace bendcore::modeling {

// ---------------------------------------------------------------- профиль метрической резьбы

// Основной профиль метрической резьбы (ГОСТ 9150-2002, ISO 68-1): угол профиля 60 градусов,
// H = sqrt(3)/2 * P, рабочая высота H1 = 5/8 * H, плоский срез вершины внутренней резьбы P/4 и
// наружной P/8. Внутренний диаметр D1 = d - 2 * H1.
struct MetricProfile {
    double nominal = 0.0;    // d = D, мм
    double pitch = 0.0;      // P, мм
    double H = 0.0;          // высота исходного треугольника
    double H1 = 0.0;         // рабочая высота профиля
    double minor = 0.0;      // D1 (d1 наружной резьбы по основному профилю), мм
    double crestFlat = 0.0;  // P/8: плоский срез вершины наружной резьбы и впадины внутренней
    double rootFlat = 0.0;   // P/4: плоский срез впадины наружной резьбы и вершины внутренней
};

// InvalidInput: диаметр или шаг не положительные или не конечные, шаг больше d/2.
Result<MetricProfile> metricProfile(double nominal, double pitch);

// Канавка (пространство между витками) в осевом сечении: многоугольник (r, z) против часовой
// стрелки. Наружная резьба: основание на радиусе D1/2 (ширина P/4), устье на d/2 (7P/8), продолжено
// наружу на extension; внутренняя: основание на D/2 (ширина P/8), устье на D1/2 (3P/4), продолжено
// внутрь на extension. Рёбра по порядку: дно, боковая сторона, устье, боковая сторона.
struct GroovePolygon {
    std::vector<std::pair<double, double>> points;  // (радиус, осевая координата), 4 точки
    double area = 0.0;                              // площадь, мм^2
    double centroidRadius = 0.0;                    // радиус центра тяжести, мм
};
GroovePolygon threadGroove(const MetricProfile& profile, bool internal, double extension);

// ---------------------------------------------------------------- винтовое движение сечения

struct ScrewSweepResult {
    TopoDS_Shape solid;  // TopoDS_Solid
    // Грани по рёбрам сечения (Generated) и торцы: роль -> грани.
    std::vector<std::pair<TopoDS_Shape, std::string>> roles;
};

// Сечение profile (замкнутая проволока) движется вдоль винтовой линии helix с постоянной
// бинормалью axisDirection (ось винтовой линии). Для круглого сечения с центром на винтовой линии
// объём тела V = pi r^2 L; для сечения в осевой плоскости V = 2 pi n A r_c (n — число витков, A
// — площадь сечения, r_c — радиус его центра тяжести). roleNames — имена рёбер сечения по порядку
// обхода (пусто: "Side<k>"). InvalidInput: сечение не замкнуто или не проволока; OperationFailed:
// MakePipeShell не построил тело.
Result<ScrewSweepResult> screwSweep(const TopoDS_Edge& helix, const TopoDS_Wire& profile, const gp_Dir& axisDirection,
                                    const std::vector<std::string>& roleNames = {});

// ---------------------------------------------------------------- пружина

struct SpringParams {
    HelixParams helix;          // helix.radius — средний радиус витка; конус — коническая пружина
    double wireDiameter = 2.0;  // диаметр проволоки, мм
    FeatureMode mode = FeatureMode::Boss;
};

// Пружина: круг диаметра wireDiameter движется по винтовой линии helix. Виток не должен
// касаться соседнего: шаг не меньше диаметра проволоки (у конической — с учётом наклона), средний
// радиус больше радиуса проволоки. Объём тела — pi r^2 L, L — длина винтовой линии. Ошибки:
// InvalidInput (размеры, спираль Архимеда вместо винтовой линии), OperationFailed.
Result<FeatureResult> spring(const TopoDS_Shape& target, const SpringParams& params);

// ---------------------------------------------------------------- моделированная резьба

struct ModeledThreadParams {
    double nominal = 10.0;       // номинальный диаметр d = D, мм
    double pitch = 1.5;          // шаг P, мм
    ThreadHand hand = ThreadHand::Right;
    double length = 10.0;        // длина резьбы вдоль оси, мм (n = length / P витков канавки)
    double offset = 0.0;         // отступ начала резьбы от торца входа, мм
    bool fromMaxEnd = false;     // вход со стороны большей координаты вдоль оси грани
    bool runOut = false;         // канавка продолжена на шаг за оба конца длины (выход резьбы)
    std::optional<bool> internal;  // nullopt: по ориентации грани (внутренняя — грань к оси)
};

// Цилиндрическая грань под резьбу: радиус, длина вдоль оси и признак отверстия (внешняя нормаль
// к оси). InvalidInput: грань не цилиндр.
struct ThreadFace {
    double radius = 0.0;
    double length = 0.0;
    bool internal = false;
};
Result<ThreadFace> threadFaceInfo(const TopoDS_Face& face);

// Моделированная резьба на цилиндрической грани тела: канавка основного профиля вырезается
// винтовым движением (ModeledThreadParams). Наружная резьба — грань диаметра d (допуск 4% шага),
// внутренняя — грань отверстия диаметром от D1 - 0,05 P до D1 + (D - D1)/2. Объём канавки при длине,
// кратной шагу, и канавке, проходящей торцы, V = (L / P) * 2 pi * A * r_c. Ошибки: InvalidInput
// (грань не цилиндр, диаметр не подходит резьбе, длина больше грани, внутренняя/наружная не
// совпадает с гранью), OperationFailed (канавка не построена, вырез не изменил тело).
Result<FeatureResult> modeledThread(const TopoDS_Shape& target, const TopoDS_Face& face, const ModeledThreadParams& params);

// Инструмент резьбы (канавка) в системе детали для проверок: тело, ось и признак внутренней.
struct ThreadTool {
    TopoDS_Shape solid;                  // компаунд сегментов (по витку)
    std::vector<TopoDS_Shape> segments;  // сегменты канавки: булева операция идёт по ним
    gp_Ax1 axis;         // ось грани, направление — в материал от входа
    bool internal = false;
    double faceRadius = 0.0;
    std::vector<std::pair<TopoDS_Shape, std::string>> roles;
};
Result<ThreadTool> threadTool(const TopoDS_Face& face, const ModeledThreadParams& params);

}  // namespace bendcore::modeling
