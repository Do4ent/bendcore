#pragma once

// Сопряжения: описание, проверка допустимости, функции невязки и аналитический якобиан.
// Формулы — docs/assembly/SOLVER.md, раздел 2.

#include <bendcore/assembly_v2/geometry.hpp>
#include <bendcore/kernel/result.hpp>

#include <Eigen/Core>

#include <memory>
#include <optional>
#include <vector>

namespace bendcore::assembly_v2 {

enum class MateType {
    Coincident,     // точка-точка, точка-плоскость, точка-ось, плоскость-плоскость, ось-ось
    Concentric,     // ось-ось (оси, цилиндры)
    Distance,       // плоскость-плоскость, точка-плоскость, точка-точка
    Angle,          // между направлениями (ось, нормаль, ось цилиндра)
    Parallel,       // направления параллельны
    Perpendicular,  // направления перпендикулярны
    Tangent,        // плоскость-цилиндр, цилиндр-цилиндр, плоскость-сфера
    Rigid,          // жёсткая связь двух компонентов
    Gear,           // передача: углы поворота вокруг двух осей связаны передаточным отношением
    LimitDistance,  // предельное расстояние: min ≤ x ≤ max (точка-точка, точка-плоскость, плоскость-плоскость)
    LimitAngle,     // предельный угол между направлениями: min ≤ θ ≤ max
    Symmetric,      // симметрия a и b относительно плоскости c (точки, оси, плоскости)
    Width,          // середина пары плоскостей b в заданной доле пары плоскостей a (центр — 0.5)
    // Механические сопряжения (A2, docs/assembly/SOLVER.md, раздел 2.2).
    Cam,             // кулачок: точка или цилиндр a касается цепочки граней кулачка b
    Slot,            // паз: точка или ось a движется по средней кривой паза b
    Path,            // путь: точка a на кривой b, опционально ориентация по касательной
    Screw,           // винт: соосность и связь Δz − h·p·Δφ/2π
    RackPinion,      // рейка-шестерня: Δs − σ·r·Δθ
    Hinge,           // шарнир: соосность и совпадение плоскостей, пределы угла
    Universal,       // карданный шарнир: tan θ2 = tan θ1 / cos β
    LinearCoupling,  // линейная связь: Δs_b − k·Δs_a
};

const char* toString(MateType type) noexcept;

// Ориентация направлений (плоскость-плоскость, соосность, параллельность, цилиндр-цилиндр)
// или сторона касания (плоскость-цилиндр, плоскость-сфера):
//  Aligned     — направления сонаправлены / тело касания на стороне нормали плоскости;
//  AntiAligned — встречные / тело с обратной стороны;
//  Closest     — выбирается по текущим положениям в начале решения.
//  Угол с опорным направлением (Mate::c): Aligned — ориентированный угол +θ вокруг опорного
//  направления, AntiAligned — −θ (переворот), Closest — знак по текущим положениям.
enum class Alignment { Aligned, AntiAligned, Closest };

// Состояние предельного сопряжения в решении (метод активного набора): неактивное сопряжение
// не даёт уравнений, активное закреплено на нижней или верхней границе.
enum class LimitState { Inactive, AtMin, AtMax };

const char* toString(LimitState state) noexcept;

// Направляющая поверхность компонента в его локальной СК (кулачок): цепочка граней.
// Реализация на OCCT — document/guides.hpp; решатель знает только интерфейс.
class SurfaceGuide {
public:
    virtual ~SurfaceGuide() = default;
    struct Foot {
        Vec3 point = Vec3::Zero();   // ближайшая точка поверхности
        Vec3 normal = Vec3::UnitZ(); // единичная внешняя нормаль в ней
    };
    // Ближайшая к p точка поверхности. false — проекция не найдена.
    virtual bool nearest(const Vec3& p, Foot& out) const = 0;
};

// Направляющая кривая компонента в его локальной СК (паз, путь): цепочка рёбер.
class CurveGuide {
public:
    virtual ~CurveGuide() = default;
    struct Foot {
        Vec3 point = Vec3::Zero();  // ближайшая точка кривой c(u)
        Vec3 d1 = Vec3::UnitX();    // c'(u) в ней
        Vec3 d2 = Vec3::Zero();     // c''(u)
        bool clamped = false;       // ближайшая точка — конец незамкнутой кривой (не ортогональная проекция)
    };
    virtual bool nearest(const Vec3& p, Foot& out) const = 0;
    // Опорное направление для кадра «касательная, нормаль, бинормаль»: нормаль плоскости
    // плоской кривой, иначе ось Z компонента.
    virtual Vec3 up() const = 0;
};

// Конкретная форма уравнений, определяется по типу сопряжения и типам сущностей.
enum class MateForm {
    Unprepared,
    PointPoint,               // 3: pa − pb
    PointPlane,               // 1: nb·(pa − pb) − value
    PointLine,                // 2: ub·(pa − pb), vb·(pa − pb)
    PlanePlane,               // 4: na − s·nb; nb·(pa − pb) − value
    LineLine,                 // 5: da − s·db; ub·(pa − pb), vb·(pa − pb)
    PointPointDistance,       // 1: (|pa − pb|² − D²) / (2D)
    Angle,                    // 1: da·db − cos θ
    Parallel,                 // 3: da − s·db
    Perpendicular,            // 1: da·db
    TangentPlaneCylinder,     // 2: na·db; na·(pb − pa) − σ·ρ
    TangentCylinderCylinder,  // 4: da − s·db; (|w|² − D²) / (2D), w = (I − db dbᵀ)(pa − pb)
    TangentPlaneSphere,       // 1: na·(cb − pa) − σ·ρ
    Rigid,                    // 9: tb − (Ra t_rel + ta); Rb ex − Ra R_rel ex; Rb ey − Ra R_rel ey
    Gear,                     // 1: wrap(θa − θa0) + σ·u·wrap(θb − θb0)
    LimitPointPoint,          // 1: (|pa − pb|² − D²) / (2D), D — активная граница (0 при неактивном)
    LimitPointPlane,          // 1: nb·(pa − pb) − D
    LimitPlanePlane,          // 4: na − s·nb; nb·(pa − pb) − D
    LimitAngle,               // 1: da·db − cos θ_D
    SymmetricPoints,          // 3: pa − R(pb), R — отражение в плоскости c
    SymmetricLines,           // 5: da − s·H·db; ua·(pa − R(pb)), va·(pa − R(pb))
    SymmetricPlanes,          // 4: na − s·H·nb; na·(pa − R(pb))
    Width,                    // 4: na1 − s·nb1; na1·(mb − (1 − f)·pa1 − f·pa2)
    AngleOriented,            // 1: wrap(atan2(k·(da × db), da·db) − σθ)
    LineLineLocked,           // 6: как LineLine и ua·(cos φ0·vb − sin φ0·ub)
    Cam,                      // 1: n(q)·(p − q) − σ·ρ, q — ближайшая точка цепочки граней
    CurveFollow,              // 3: M·(p − q(u*)), M = I (точка) или I − d dᵀ (ось); паз и путь без ориентации
    CurveFollowOriented,      // 6: как CurveFollow и da − σ·d*(u*), d* — направление в кадре кривой (рыскание, тангаж)
    Screw,                    // 6: как LineLine и wrapP(Δz − h·p·Δφ/2π, p)
    RackPinion,               // 1: wrapP(Δs − σ·r·Δθ, 2π·r)
    Hinge,                    // 6: как LineLine и nb2·(pa2 − pb2)
    HingeLimited,             // 7: как Hinge и неравенство угла φ − φ0 в [min, max]
    Universal,                // 1: wrap(θ2 − atan2(sin θ1, cos β·cos θ1))
    LinearCoupling,           // 1: (s_b − s_b0) − k·(s_a − s_a0), s = D·p
};

const char* toString(MateForm form) noexcept;

// Число уравнений (строк невязки) формы.
int equationCount(MateForm form) noexcept;

struct Mate {
    MateId id = 0;  // назначает Assembly::addMate
    MateType type = MateType::Coincident;
    Feature a;
    Feature b;
    // Distance: расстояние (мм) — для плоскость-плоскость и точка-плоскость со знаком
    // (точка/плоскость a на стороне нормали b при value > 0), для точка-точка > 0.
    // Angle: угол между направлениями, рад, в (0, π).
    double value = 0.0;
    Alignment alignment = Alignment::Closest;
    // Tangent цилиндр-цилиндр: внутреннее касание (расстояние осей |ρa − ρb|) вместо внешнего.
    bool internalTangency = false;
    // Rigid: положение b в СК a. Если не задано, Assembly::addMate берёт текущее.
    std::optional<Transform> relative;
    // Gear: value — передаточное отношение u = zb/za > 0 (поворот a на φ — поворот b на ∓φ/u);
    // internalTangency — внутреннее зацепление (b вращается в ту же сторону, что a);
    // gearPhase — углы (θa0, θb0) осей при сборке (см. gearAngles). Если не заданы,
    // Assembly::addMate берёт текущие.
    std::optional<Eigen::Vector2d> gearPhase;

    // LimitDistance / LimitAngle: value — нижняя граница, valueMax — верхняя (value ≤ valueMax).
    double valueMax = 0.0;
    // Symmetric: плоскость симметрии. Angle: опорное направление (ось, нормаль, ось цилиндра) —
    // с ним Alignment::Aligned / AntiAligned задаёт ориентированный угол +θ / −θ.
    std::optional<Feature> c;
    // Width: вторые плоскости пар (a2 — на компоненте a, b2 — на компоненте b); value — доля
    // (0.5 — «центр»): середина пары b отстоит от a по нормали на долю расстояния между a и a2.
    std::optional<Feature> a2;
    std::optional<Feature> b2;
    // Concentric: блокировка поворота вокруг общей оси (строка ua·(cos φ0·vb − sin φ0·ub) = 0);
    // lockPhase — относительный угол φ0 при добавлении (lockAngle). Если не задан,
    // Assembly::addMate берёт текущий.
    bool lockRotation = false;
    std::optional<double> lockPhase;
    // Предельные сопряжения: состояние в текущем решении (задаёт решатель / resolveLimitState).
    LimitState limit = LimitState::Inactive;

    // ---- механические сопряжения (A2)
    // Cam: value — радиус толкателя (цилиндр/сфера a: если ≤ 0, берётся радиус сущности, у точки 0);
    //   сторона — Alignment (Aligned: толкатель со стороны внешней нормали). surfaceGuide — грани b.
    // Slot / Path: curveGuide — кривая b. Path: followTangent — ось a вдоль касательной кривой с
    //   рысканием value и тангажем valueMax (рад).
    // Screw: value — шаг p > 0 (мм/оборот), leftHanded — левая резьба.
    // RackPinion: value — делительный радиус r (≤ 0 у цилиндра a — его радиус); b — прямая рейки.
    //   Aligned: Δs = +r·Δθ, AntiAligned: −r·Δθ, Closest: по стороне рейки от оси шестерни.
    // Hinge: a, b — оси, a2, b2 — плоскости (совпадают). value, valueMax — пределы угла (рад) от
    //   положения при добавлении; предел задан, если valueMax > value.
    // Universal: value — угол входной вилки от плоскости валов при добавлении (рад).
    // LinearCoupling: value — коэффициент k ≠ 0 (a и b — сущности с направлением).
    bool leftHanded = false;
    bool followTangent = false;
    std::shared_ptr<const SurfaceGuide> surfaceGuide;
    std::shared_ptr<const CurveGuide> curveGuide;
    // Состояние отсчёта, снятое при добавлении (раскладка по типу, см. initialMechPhase):
    //   Screw (z0, φ0); RackPinion (s0, θ0); Hinge (φ0); Universal (δ1, δ2);
    //   LinearCoupling (Da[3], s_a0, Db[3], s_b0). Если пусто, Assembly::addMate снимает текущее.
    std::vector<double> phase;

    // Заполняется prepareMate.
    MateForm form = MateForm::Unprepared;

    static Mate coincident(const Feature& a, const Feature& b, Alignment al = Alignment::Closest);
    static Mate concentric(const Feature& a, const Feature& b, Alignment al = Alignment::Closest);
    static Mate distance(const Feature& a, const Feature& b, double value,
                         Alignment al = Alignment::Closest);
    static Mate angle(const Feature& a, const Feature& b, double radians);
    static Mate parallel(const Feature& a, const Feature& b, Alignment al = Alignment::Closest);
    static Mate perpendicular(const Feature& a, const Feature& b);
    static Mate tangent(const Feature& a, const Feature& b, Alignment side = Alignment::Closest,
                        bool internal = false);
    static Mate rigid(ComponentId a, ComponentId b, std::optional<Transform> relative = {});
    // Передача между осями a и b (оси или цилиндры, например делительные цилиндры колёс):
    // ratio = zb/za; внешнее зацепление — противоположные направления вращения.
    static Mate gear(const Feature& a, const Feature& b, double ratio, bool internal = false);
    // Предельное расстояние min ≤ x ≤ max (знак и порядок — как у distance).
    static Mate limitDistance(const Feature& a, const Feature& b, double min, double max,
                              Alignment al = Alignment::Closest);
    // Предельный угол между направлениями, рад: min ≤ θ ≤ max, 0 ≤ min ≤ max ≤ π.
    static Mate limitAngle(const Feature& a, const Feature& b, double minRadians, double maxRadians);
    // Симметрия a и b относительно плоскости.
    static Mate symmetric(const Feature& a, const Feature& b, const Feature& plane,
                          Alignment al = Alignment::Closest);
    // Ширина: a, a2 — плоскости пары на одном компоненте, b, b2 — на другом.
    static Mate width(const Feature& a, const Feature& a2, const Feature& b, const Feature& b2,
                      double fraction = 0.5, Alignment al = Alignment::Closest);
    // Ориентированный угол от a к b вокруг опорного направления reference; al = Aligned даёт
    // +radians, AntiAligned — −radians, Closest — знак по положениям.
    static Mate orientedAngle(const Feature& a, const Feature& b, const Feature& reference, double radians,
                              Alignment al = Alignment::Aligned);
    // Соосность с блокировкой поворота вокруг оси.
    static Mate lockedConcentric(const Feature& a, const Feature& b, Alignment al = Alignment::Closest);

    // ---- механические сопряжения (A2)
    // Кулачок: a — толкатель (точка, сфера или цилиндр), b — компонент кулачка с поверхностью guide.
    static Mate cam(const Feature& follower, ComponentId camComponent, std::shared_ptr<const SurfaceGuide> guide,
                    double followerRadius = 0.0, Alignment side = Alignment::Closest);
    // Паз: a — точка или ось, b — компонент с средней кривой паза.
    static Mate slot(const Feature& follower, ComponentId slotComponent, std::shared_ptr<const CurveGuide> guide);
    // Путь: как паз, плюс ориентация оси a по касательной (followTangent) с рысканием и тангажем.
    static Mate path(const Feature& follower, ComponentId pathComponent, std::shared_ptr<const CurveGuide> guide,
                     bool followTangent = false, double yaw = 0.0, double pitch = 0.0,
                     Alignment al = Alignment::Closest);
    static Mate screw(const Feature& a, const Feature& b, double pitch, bool leftHanded = false,
                      Alignment al = Alignment::Closest);
    static Mate rackPinion(const Feature& pinion, const Feature& rack, double pitchRadius = 0.0,
                           Alignment al = Alignment::Closest);
    static Mate hinge(const Feature& axisA, const Feature& planeA, const Feature& axisB, const Feature& planeB,
                      Alignment al = Alignment::Closest);
    static Mate hingeLimited(const Feature& axisA, const Feature& planeA, const Feature& axisB, const Feature& planeB,
                             double minRadians, double maxRadians, Alignment al = Alignment::Closest);
    static Mate universal(const Feature& shaftA, const Feature& shaftB, double inputAngle = 0.0,
                          Alignment al = Alignment::Closest);
    static Mate linearCoupling(const Feature& a, const Feature& b, double ratio);
};

// Состояние отсчёта механического сопряжения по текущим положениям (раскладка — Mate::phase).
// Для остальных типов — пустой вектор. Ошибка — вырожденная геометрия (например, оси кардана параллельны).
kernel::Result<std::vector<double>> initialMechPhase(const Mate& mate, const Transform& poseA, const Transform& poseB);

// Компоненты, на которые ссылается сопряжение (a, b, затем c; a2/b2 лежат на тех же компонентах).
std::vector<ComponentId> mateComponents(const Mate& mate);

// Сопряжение использует третью сущность c (симметрия, ориентированный угол).
bool usesThirdFeature(MateForm form) noexcept;
// Предельная форма: последняя строка невязки — неравенство.
bool isLimitForm(MateForm form) noexcept;

// Величина x, ограничиваемая предельным сопряжением: расстояние (мм, со знаком для плоскостей)
// или угол (рад) между направлениями. Сопряжение должно быть подготовлено (prepareMate).
double limitMeasure(const Mate& mate, const Transform& poseA, const Transform& poseB);

// Состояние предельного сопряжения по положениям: x < min — AtMin, x > max — AtMax, иначе
// Inactive. Остальные сопряжения возвращаются без изменений.
Mate resolveLimitState(const Mate& mate, const Transform& poseA, const Transform& poseB);

// Относительный угол φ осей a и b вокруг общей оси для блокировки поворота: φ = atan2(ua·vb, ua·ub).
// Ошибка — сопряжение не соосность линий.
kernel::Result<double> lockAngle(const Mate& mate, const Transform& poseA, const Transform& poseB);

// Углы поворота компонентов a и b сопряжения Gear вокруг своих осей, отсчитанные от линии
// центров c (перпендикуляр от оси a к оси b): θ = atan2(u·(d × c), u·c), где u — мировой образ
// детерминированного перпендикуляра к оси в СК компонента (perpendicularBasis). Ошибка — оси
// совпадают (линии центров нет).
kernel::Result<Eigen::Vector2d> gearAngles(const Mate& mate, const Transform& poseA, const Transform& poseB);

// Проверяет типы сущностей и параметры, приводит порядок a/b к каноническому (например,
// точка — a, плоскость — b) и заполняет form. Ошибка InvalidInput/Unsupported с причиной.
kernel::Result<Mate> prepareMate(Mate mate);

// Заменяет Alignment::Closest на конкретное значение по положениям компонентов.
// poseC — положение компонента сущности c (симметрия, угол с опорным направлением).
Mate resolveAlignment(const Mate& mate, const Transform& poseA, const Transform& poseB,
                      const Transform& poseC = Transform::identity());

// Невязка и якобиан сопряжения по переменным (dt, ω) компонентов a и b (см. applyIncrement).
struct MateEvaluation {
    Eigen::VectorXd residual;
    Eigen::Matrix<double, Eigen::Dynamic, 6> jacobianA;
    Eigen::Matrix<double, Eigen::Dynamic, 6> jacobianB;
    // Только при usesThirdFeature(form): производные по переменным компонента сущности c
    // (иначе 0 строк).
    Eigen::Matrix<double, Eigen::Dynamic, 6> jacobianC;
};

// mate должен быть подготовлен (prepareMate). Alignment::Closest разрешается по переданным
// положениям. Ошибка, если сопряжение не подготовлено.
kernel::Result<MateEvaluation> evaluateMate(const Mate& mate, const Transform& poseA,
                                            const Transform& poseB,
                                            const Transform& poseC = Transform::identity());

namespace detail {
// Без проверок: mate подготовлен и Closest уже разрешён. out переразмечается по форме.
void evaluateResolved(const Mate& mate, const Transform& poseA, const Transform& poseB, const Transform& poseC,
                      MateEvaluation& out);
}  // namespace detail

}  // namespace bendcore::assembly_v2
