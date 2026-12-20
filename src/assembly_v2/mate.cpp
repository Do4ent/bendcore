#include <bendcore/assembly_v2/mate.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>

namespace bendcore::assembly_v2 {

using kernel::ErrorCode;

const char* toString(MateType type) noexcept {
    switch (type) {
        case MateType::Coincident: return "Coincident";
        case MateType::Concentric: return "Concentric";
        case MateType::Distance: return "Distance";
        case MateType::Angle: return "Angle";
        case MateType::Parallel: return "Parallel";
        case MateType::Perpendicular: return "Perpendicular";
        case MateType::Tangent: return "Tangent";
        case MateType::Rigid: return "Rigid";
        case MateType::Gear: return "Gear";
        case MateType::LimitDistance: return "LimitDistance";
        case MateType::LimitAngle: return "LimitAngle";
        case MateType::Symmetric: return "Symmetric";
        case MateType::Width: return "Width";
    }
    return "Unknown";
}

const char* toString(LimitState state) noexcept {
    switch (state) {
        case LimitState::Inactive: return "Inactive";
        case LimitState::AtMin: return "AtMin";
        case LimitState::AtMax: return "AtMax";
    }
    return "Unknown";
}

const char* toString(MateForm form) noexcept {
    switch (form) {
        case MateForm::Unprepared: return "Unprepared";
        case MateForm::PointPoint: return "PointPoint";
        case MateForm::PointPlane: return "PointPlane";
        case MateForm::PointLine: return "PointLine";
        case MateForm::PlanePlane: return "PlanePlane";
        case MateForm::LineLine: return "LineLine";
        case MateForm::PointPointDistance: return "PointPointDistance";
        case MateForm::Angle: return "Angle";
        case MateForm::Parallel: return "Parallel";
        case MateForm::Perpendicular: return "Perpendicular";
        case MateForm::TangentPlaneCylinder: return "TangentPlaneCylinder";
        case MateForm::TangentCylinderCylinder: return "TangentCylinderCylinder";
        case MateForm::TangentPlaneSphere: return "TangentPlaneSphere";
        case MateForm::Rigid: return "Rigid";
        case MateForm::Gear: return "Gear";
        case MateForm::LimitPointPoint: return "LimitPointPoint";
        case MateForm::LimitPointPlane: return "LimitPointPlane";
        case MateForm::LimitPlanePlane: return "LimitPlanePlane";
        case MateForm::LimitAngle: return "LimitAngle";
        case MateForm::SymmetricPoints: return "SymmetricPoints";
        case MateForm::SymmetricLines: return "SymmetricLines";
        case MateForm::SymmetricPlanes: return "SymmetricPlanes";
        case MateForm::Width: return "Width";
        case MateForm::AngleOriented: return "AngleOriented";
        case MateForm::LineLineLocked: return "LineLineLocked";
    }
    return "Unknown";
}

int equationCount(MateForm form) noexcept {
    switch (form) {
        case MateForm::Unprepared: return 0;
        case MateForm::PointPoint: return 3;
        case MateForm::PointPlane: return 1;
        case MateForm::PointLine: return 2;
        case MateForm::PlanePlane: return 4;
        case MateForm::LineLine: return 5;
        case MateForm::PointPointDistance: return 1;
        case MateForm::Angle: return 1;
        case MateForm::Parallel: return 3;
        case MateForm::Perpendicular: return 1;
        case MateForm::TangentPlaneCylinder: return 2;
        case MateForm::TangentCylinderCylinder: return 4;
        case MateForm::TangentPlaneSphere: return 1;
        case MateForm::Rigid: return 9;
        case MateForm::Gear: return 1;
        case MateForm::LimitPointPoint: return 1;
        case MateForm::LimitPointPlane: return 1;
        case MateForm::LimitPlanePlane: return 4;
        case MateForm::LimitAngle: return 1;
        case MateForm::SymmetricPoints: return 3;
        case MateForm::SymmetricLines: return 5;
        case MateForm::SymmetricPlanes: return 4;
        case MateForm::Width: return 4;
        case MateForm::AngleOriented: return 1;
        case MateForm::LineLineLocked: return 6;
    }
    return 0;
}

bool usesThirdFeature(MateForm form) noexcept {
    return form == MateForm::SymmetricPoints || form == MateForm::SymmetricLines ||
           form == MateForm::SymmetricPlanes || form == MateForm::AngleOriented;
}

bool isLimitForm(MateForm form) noexcept {
    return form == MateForm::LimitPointPoint || form == MateForm::LimitPointPlane ||
           form == MateForm::LimitPlanePlane || form == MateForm::LimitAngle;
}

// ---------------------------------------------------------------------------------------------
// Конструкторы описаний

namespace {
Mate makeMate(MateType type, const Feature& a, const Feature& b, double value, Alignment al) {
    Mate m;
    m.type = type;
    m.a = a;
    m.b = b;
    m.value = value;
    m.alignment = al;
    return m;
}
}  // namespace

Mate Mate::coincident(const Feature& a, const Feature& b, Alignment al) {
    return makeMate(MateType::Coincident, a, b, 0.0, al);
}
Mate Mate::concentric(const Feature& a, const Feature& b, Alignment al) {
    return makeMate(MateType::Concentric, a, b, 0.0, al);
}
Mate Mate::distance(const Feature& a, const Feature& b, double value, Alignment al) {
    return makeMate(MateType::Distance, a, b, value, al);
}
Mate Mate::angle(const Feature& a, const Feature& b, double radians) {
    return makeMate(MateType::Angle, a, b, radians, Alignment::Closest);
}
Mate Mate::parallel(const Feature& a, const Feature& b, Alignment al) {
    return makeMate(MateType::Parallel, a, b, 0.0, al);
}
Mate Mate::perpendicular(const Feature& a, const Feature& b) {
    return makeMate(MateType::Perpendicular, a, b, 0.0, Alignment::Closest);
}
Mate Mate::tangent(const Feature& a, const Feature& b, Alignment side, bool internal) {
    Mate m = makeMate(MateType::Tangent, a, b, 0.0, side);
    m.internalTangency = internal;
    return m;
}
Mate Mate::rigid(ComponentId a, ComponentId b, std::optional<Transform> relative) {
    Mate m;
    m.type = MateType::Rigid;
    m.a.component = a;
    m.b.component = b;
    m.relative = relative;
    return m;
}

Mate Mate::gear(const Feature& a, const Feature& b, double ratio, bool internal) {
    Mate m = makeMate(MateType::Gear, a, b, ratio, Alignment::Closest);
    m.internalTangency = internal;
    return m;
}

Mate Mate::limitDistance(const Feature& a, const Feature& b, double min, double max, Alignment al) {
    Mate m = makeMate(MateType::LimitDistance, a, b, min, al);
    m.valueMax = max;
    return m;
}
Mate Mate::limitAngle(const Feature& a, const Feature& b, double minRadians, double maxRadians) {
    Mate m = makeMate(MateType::LimitAngle, a, b, minRadians, Alignment::Closest);
    m.valueMax = maxRadians;
    return m;
}
Mate Mate::symmetric(const Feature& a, const Feature& b, const Feature& plane, Alignment al) {
    Mate m = makeMate(MateType::Symmetric, a, b, 0.0, al);
    m.c = plane;
    return m;
}
Mate Mate::width(const Feature& a, const Feature& a2, const Feature& b, const Feature& b2, double fraction,
                 Alignment al) {
    Mate m = makeMate(MateType::Width, a, b, fraction, al);
    m.a2 = a2;
    m.b2 = b2;
    return m;
}
Mate Mate::orientedAngle(const Feature& a, const Feature& b, const Feature& reference, double radians,
                         Alignment al) {
    Mate m = makeMate(MateType::Angle, a, b, radians, al);
    m.c = reference;
    return m;
}
Mate Mate::lockedConcentric(const Feature& a, const Feature& b, Alignment al) {
    Mate m = makeMate(MateType::Concentric, a, b, 0.0, al);
    m.lockRotation = true;
    return m;
}

std::vector<ComponentId> mateComponents(const Mate& m) {
    std::vector<ComponentId> out{m.a.component, m.b.component};
    if (m.c) out.push_back(m.c->component);
    return out;
}

// ---------------------------------------------------------------------------------------------
// Проверка и каноническая форма

namespace {

kernel::Result<Mate> fail(ErrorCode code, const Mate& m, const std::string& why) {
    return kernel::Result<Mate>::failure(code, std::string(toString(m.type)) + ": " + why);
}

std::string pairName(const Mate& m) {
    return std::string(toString(m.a.entity.type)) + "-" + toString(m.b.entity.type);
}

// Нормализует направление, проверяет конечность и радиус. Пустая строка — без ошибки.
std::string sanitize(Entity& e) {
    if (!e.point.allFinite() || !e.direction.allFinite() || !std::isfinite(e.radius)) {
        return "entity has non-finite coordinates";
    }
    if (e.hasDirection()) {
        const double n = e.direction.norm();
        if (n < 1e-12) return std::string(toString(e.type)) + " has zero direction";
        e.direction /= n;
    }
    if ((e.type == EntityType::Cylinder || e.type == EntityType::Sphere) && !(e.radius > 0.0)) {
        return std::string(toString(e.type)) + " radius must be positive";
    }
    return {};
}

void swapAB(Mate& m) { std::swap(m.a, m.b); }

}  // namespace

kernel::Result<Mate> prepareMate(Mate m) {
    if (m.type == MateType::Rigid) {
        if (m.a.component == m.b.component) {
            return fail(ErrorCode::InvalidInput, m, "components must differ");
        }
        if (m.relative && (!m.relative->position.allFinite() || !m.relative->rotation.coeffs().allFinite() ||
                           m.relative->rotation.norm() < 1e-12)) {
            return fail(ErrorCode::InvalidInput, m, "relative transform is not finite");
        }
        if (m.relative) m.relative->rotation.normalize();
        m.form = MateForm::Rigid;
        return m;
    }
    if (auto err = sanitize(m.a.entity); !err.empty()) return fail(ErrorCode::InvalidInput, m, err);
    if (auto err = sanitize(m.b.entity); !err.empty()) return fail(ErrorCode::InvalidInput, m, err);
    for (std::optional<Feature>* extra : {&m.c, &m.a2, &m.b2}) {
        if (*extra) {
            if (auto err = sanitize((*extra)->entity); !err.empty()) return fail(ErrorCode::InvalidInput, m, err);
        }
    }
    if (!std::isfinite(m.value) || !std::isfinite(m.valueMax)) {
        return fail(ErrorCode::InvalidInput, m, "value is not finite");
    }
    if (m.c && m.type != MateType::Symmetric && m.type != MateType::Angle) {
        return fail(ErrorCode::InvalidInput, m, "a third entity is used by Symmetric and Angle only");
    }
    if ((m.a2 || m.b2) && m.type != MateType::Width) {
        return fail(ErrorCode::InvalidInput, m, "second plane entities are used by Width only");
    }
    if (m.lockRotation && m.type != MateType::Concentric) {
        return fail(ErrorCode::InvalidInput, m, "rotation lock applies to Concentric only");
    }

    const Entity& ea = m.a.entity;
    const Entity& eb = m.b.entity;
    const auto is = [](const Entity& e, EntityType t) { return e.type == t; };

    switch (m.type) {
        case MateType::Coincident:
        case MateType::Distance: {
            const bool distance = m.type == MateType::Distance;
            if (!distance) m.value = 0.0;
            if (ea.isPointLike() && eb.isPointLike()) {
                if (!distance) {
                    m.form = MateForm::PointPoint;
                } else {
                    if (!(m.value > 0.0)) {
                        return fail(ErrorCode::InvalidInput, m,
                                    "point-point distance must be positive (use Coincident for 0)");
                    }
                    m.form = MateForm::PointPointDistance;
                }
                return m;
            }
            if ((ea.isPointLike() && is(eb, EntityType::Plane)) ||
                (is(ea, EntityType::Plane) && eb.isPointLike())) {
                if (is(ea, EntityType::Plane)) swapAB(m);
                m.form = MateForm::PointPlane;
                return m;
            }
            if (is(ea, EntityType::Plane) && is(eb, EntityType::Plane)) {
                m.form = MateForm::PlanePlane;
                return m;
            }
            if (!distance && ((ea.isPointLike() && eb.isLineLike()) || (ea.isLineLike() && eb.isPointLike()))) {
                if (ea.isLineLike()) swapAB(m);
                m.form = MateForm::PointLine;
                return m;
            }
            if (!distance && ea.isLineLike() && eb.isLineLike()) {
                m.form = MateForm::LineLine;
                return m;
            }
            return fail(ErrorCode::Unsupported, m, "unsupported entity pair " + pairName(m));
        }
        case MateType::Concentric:
            if (ea.isLineLike() && eb.isLineLike()) {
                m.form = m.lockRotation ? MateForm::LineLineLocked : MateForm::LineLine;
                if (m.lockPhase && !std::isfinite(*m.lockPhase)) {
                    return fail(ErrorCode::InvalidInput, m, "lock phase is not finite");
                }
                return m;
            }
            if (m.lockRotation) {
                return fail(ErrorCode::Unsupported, m, "rotation lock needs two axes or cylinders, got " + pairName(m));
            }
            if (is(ea, EntityType::Sphere) && is(eb, EntityType::Sphere)) {
                m.form = MateForm::PointPoint;
                return m;
            }
            return fail(ErrorCode::Unsupported, m, "unsupported entity pair " + pairName(m));
        case MateType::Angle:
            if (!ea.hasDirection() || !eb.hasDirection()) {
                return fail(ErrorCode::InvalidInput, m, "both entities need a direction, got " + pairName(m));
            }
            if (!(m.value > 1e-6 && m.value < std::numbers::pi - 1e-6)) {
                return fail(ErrorCode::InvalidInput, m,
                            "angle must lie in (0, pi); use Parallel for 0 or pi");
            }
            if (m.c) {
                if (!m.c->entity.hasDirection()) {
                    return fail(ErrorCode::InvalidInput, m, "the reference needs a direction, got " +
                                                                std::string(toString(m.c->entity.type)));
                }
                m.form = MateForm::AngleOriented;
                return m;
            }
            m.form = MateForm::Angle;
            return m;
        case MateType::Parallel:
        case MateType::Perpendicular:
            if (!ea.hasDirection() || !eb.hasDirection()) {
                return fail(ErrorCode::InvalidInput, m, "both entities need a direction, got " + pairName(m));
            }
            m.form = m.type == MateType::Parallel ? MateForm::Parallel : MateForm::Perpendicular;
            return m;
        case MateType::Tangent:
            if ((is(ea, EntityType::Plane) && is(eb, EntityType::Cylinder)) ||
                (is(ea, EntityType::Cylinder) && is(eb, EntityType::Plane))) {
                if (is(ea, EntityType::Cylinder)) swapAB(m);
                m.form = MateForm::TangentPlaneCylinder;
                return m;
            }
            if (is(ea, EntityType::Cylinder) && is(eb, EntityType::Cylinder)) {
                const double d = m.internalTangency ? std::abs(ea.radius - eb.radius) : ea.radius + eb.radius;
                if (d < 1e-9) {
                    return fail(ErrorCode::InvalidInput, m,
                                "internal tangency of equal radii is coaxiality; use Concentric");
                }
                m.form = MateForm::TangentCylinderCylinder;
                return m;
            }
            if ((is(ea, EntityType::Plane) && is(eb, EntityType::Sphere)) ||
                (is(ea, EntityType::Sphere) && is(eb, EntityType::Plane))) {
                if (is(ea, EntityType::Sphere)) swapAB(m);
                m.form = MateForm::TangentPlaneSphere;
                return m;
            }
            return fail(ErrorCode::Unsupported, m, "unsupported entity pair " + pairName(m));
        case MateType::Gear:
            if (!ea.isLineLike() || !eb.isLineLike())
                return fail(ErrorCode::Unsupported, m, "needs two axes or cylinders, got " + pairName(m));
            if (m.a.component == m.b.component) return fail(ErrorCode::InvalidInput, m, "components must differ");
            if (!(m.value > 0.0)) return fail(ErrorCode::InvalidInput, m, "gear ratio must be positive");
            if (m.gearPhase && !m.gearPhase->allFinite()) return fail(ErrorCode::InvalidInput, m, "gear phase is not finite");
            m.form = MateForm::Gear;
            return m;
        case MateType::LimitDistance:
            if (m.value < 0.0 && ea.isPointLike() && eb.isPointLike()) {
                return fail(ErrorCode::InvalidInput, m, "point-point distance limits must not be negative");
            }
            if (!(m.valueMax >= m.value)) {
                return fail(ErrorCode::InvalidInput, m, "the upper limit must not be below the lower limit");
            }
            if (ea.isPointLike() && eb.isPointLike()) {
                if (!(m.valueMax > 0.0)) {
                    return fail(ErrorCode::InvalidInput, m, "the upper point-point limit must be positive");
                }
                m.form = MateForm::LimitPointPoint;
                return m;
            }
            if ((ea.isPointLike() && is(eb, EntityType::Plane)) || (is(ea, EntityType::Plane) && eb.isPointLike())) {
                if (is(ea, EntityType::Plane)) swapAB(m);
                m.form = MateForm::LimitPointPlane;
                return m;
            }
            if (is(ea, EntityType::Plane) && is(eb, EntityType::Plane)) {
                m.form = MateForm::LimitPlanePlane;
                return m;
            }
            return fail(ErrorCode::Unsupported, m, "unsupported entity pair " + pairName(m));
        case MateType::LimitAngle:
            if (!ea.hasDirection() || !eb.hasDirection()) {
                return fail(ErrorCode::InvalidInput, m, "both entities need a direction, got " + pairName(m));
            }
            if (!(m.value >= 0.0 && m.valueMax <= std::numbers::pi + 1e-12 && m.value <= m.valueMax)) {
                return fail(ErrorCode::InvalidInput, m, "angle limits must satisfy 0 <= min <= max <= pi");
            }
            m.form = MateForm::LimitAngle;
            return m;
        case MateType::Symmetric: {
            if (!m.c) return fail(ErrorCode::InvalidInput, m, "needs a symmetry plane");
            if (!is(m.c->entity, EntityType::Plane)) {
                return fail(ErrorCode::Unsupported, m, "the symmetry entity must be a plane, got " +
                                                           std::string(toString(m.c->entity.type)));
            }
            if (ea.isPointLike() && eb.isPointLike()) {
                m.form = MateForm::SymmetricPoints;
                return m;
            }
            if (ea.isLineLike() && eb.isLineLike()) {
                m.form = MateForm::SymmetricLines;
                return m;
            }
            if (is(ea, EntityType::Plane) && is(eb, EntityType::Plane)) {
                m.form = MateForm::SymmetricPlanes;
                return m;
            }
            return fail(ErrorCode::Unsupported, m, "unsupported entity pair " + pairName(m));
        }
        case MateType::Width: {
            if (!m.a2 || !m.b2) return fail(ErrorCode::InvalidInput, m, "needs two plane pairs");
            if (m.a2->component != m.a.component || m.b2->component != m.b.component) {
                return fail(ErrorCode::InvalidInput, m, "the faces of a pair must belong to one component");
            }
            if (m.a.component == m.b.component) return fail(ErrorCode::InvalidInput, m, "components must differ");
            for (const Entity* e : std::initializer_list<const Entity*>{&ea, &eb, &m.a2->entity, &m.b2->entity}) {
                if (!is(*e, EntityType::Plane)) {
                    return fail(ErrorCode::Unsupported, m, "needs four planes, got " + std::string(toString(e->type)));
                }
            }
            if (!(m.value > 0.0 && m.value < 1.0)) {
                return fail(ErrorCode::InvalidInput, m, "the width fraction must lie in (0, 1)");
            }
            for (const auto& [p, q] : {std::pair<const Entity*, const Entity*>{&ea, &m.a2->entity},
                                       std::pair<const Entity*, const Entity*>{&eb, &m.b2->entity}}) {
                if (p->direction.cross(q->direction).norm() > 1e-6) {
                    return fail(ErrorCode::InvalidInput, m, "the faces of a pair are not parallel");
                }
                if (std::abs(p->direction.dot(q->point - p->point)) < 1e-9) {
                    return fail(ErrorCode::InvalidInput, m, "the faces of a pair coincide (zero width)");
                }
            }
            m.form = MateForm::Width;
            return m;
        }
        case MateType::Rigid:
            break;
    }
    return fail(ErrorCode::InvalidInput, m, "unknown mate type");
}

// ---------------------------------------------------------------------------------------------
// Ориентация

namespace {
Alignment bySign(double x) { return x >= 0.0 ? Alignment::Aligned : Alignment::AntiAligned; }
double signOf(Alignment al) { return al == Alignment::AntiAligned ? -1.0 : 1.0; }
}  // namespace

Mate resolveAlignment(const Mate& mate, const Transform& poseA, const Transform& poseB,
                      const Transform& poseC) {
    Mate m = mate;
    if (m.alignment != Alignment::Closest) return m;
    const Vec3 da = poseA.applyToDirection(m.a.entity.direction);
    const Vec3 db = poseB.applyToDirection(m.b.entity.direction);
    const Vec3 pa = poseA.applyToPoint(m.a.entity.point);
    const Vec3 pb = poseB.applyToPoint(m.b.entity.point);
    switch (m.form) {
        case MateForm::PlanePlane:
        case MateForm::LineLine:
        case MateForm::LineLineLocked:
        case MateForm::Parallel:
        case MateForm::TangentCylinderCylinder:
        case MateForm::Gear:
        case MateForm::LimitPlanePlane:
        case MateForm::Width:
            m.alignment = bySign(da.dot(db));
            break;
        case MateForm::SymmetricLines:
        case MateForm::SymmetricPlanes: {
            const Vec3 n = poseC.applyToDirection(m.c->entity.direction);
            m.alignment = bySign(da.dot(db - 2.0 * n * n.dot(db)));
            break;
        }
        case MateForm::AngleOriented: {
            const Vec3 k = poseC.applyToDirection(m.c->entity.direction);
            m.alignment = bySign(k.dot(da.cross(db)));
            break;
        }
        case MateForm::TangentPlaneCylinder:
        case MateForm::TangentPlaneSphere:
            m.alignment = bySign(da.dot(pb - pa));
            break;
        default:
            m.alignment = Alignment::Aligned;  // форма не зависит от ориентации
            break;
    }
    return m;
}

double limitMeasure(const Mate& m, const Transform& poseA, const Transform& poseB) {
    const Vec3 pa = poseA.applyToPoint(m.a.entity.point);
    const Vec3 pb = poseB.applyToPoint(m.b.entity.point);
    switch (m.form) {
        case MateForm::LimitPointPoint: return (pa - pb).norm();
        case MateForm::LimitPointPlane:
        case MateForm::LimitPlanePlane: return poseB.applyToDirection(m.b.entity.direction).dot(pa - pb);
        case MateForm::LimitAngle: {
            const double c = poseA.applyToDirection(m.a.entity.direction).dot(poseB.applyToDirection(m.b.entity.direction));
            return std::acos(std::clamp(c, -1.0, 1.0));
        }
        default: return 0.0;
    }
}

Mate resolveLimitState(const Mate& mate, const Transform& poseA, const Transform& poseB) {
    Mate m = mate;
    if (!isLimitForm(m.form)) return m;
    const double x = limitMeasure(m, poseA, poseB);
    // Touching a bound counts as active (within the activation tolerance of updateLimitStates): a body
    // that was stopped on a bound stays reported and counted at that bound after the next solve.
    const double tolMin = 1e-9 * (1.0 + std::abs(m.value));
    const double tolMax = 1e-9 * (1.0 + std::abs(m.valueMax));
    m.limit = x <= m.value + tolMin ? LimitState::AtMin : (x >= m.valueMax - tolMax ? LimitState::AtMax : LimitState::Inactive);
    return m;
}

// ---------------------------------------------------------------------------------------------
// Невязки и якобианы. Обозначения: P(r) = [I, −[r]×] — производная мировой точки с плечом
// r = p − t по (dt, ω); D(d) = [0, −[d]×] — производная мирового направления.

namespace {

using Row6 = Eigen::Matrix<double, 1, 6>;
using Mat36 = Eigen::Matrix<double, 3, 6>;

Mat36 pointJac(const Vec3& arm) {
    Mat36 j;
    j.leftCols<3>().setIdentity();
    j.rightCols<3>() = -skew(arm);
    return j;
}

Mat36 dirJac(const Vec3& d) {
    Mat36 j;
    j.leftCols<3>().setZero();
    j.rightCols<3>() = -skew(d);
    return j;
}

struct WorldEntity {
    Vec3 p;      // точка
    Vec3 d;      // направление
    Vec3 u, v;   // базис, перпендикулярный d (для прямых)
    Mat36 P;     // ∂p
    Mat36 D;     // ∂d
    Mat36 U, V;  // ∂u, ∂v
    double radius;
};

WorldEntity toWorld(const Entity& e, const Transform& pose, bool needBasis) {
    WorldEntity w;
    w.p = pose.applyToPoint(e.point);
    w.d = pose.applyToDirection(e.direction);
    w.P = pointJac(w.p - pose.position);
    w.D = dirJac(w.d);
    w.radius = e.radius;
    if (needBasis) {
        Vec3 ul, vl;
        perpendicularBasis(e.direction, ul, vl);
        w.u = pose.applyToDirection(ul);
        w.v = pose.applyToDirection(vl);
        w.U = dirJac(w.u);
        w.V = dirJac(w.v);
    }
    return w;
}

// Строки «da − s·db».
void directionRows(const WorldEntity& A, const WorldEntity& B, double s, int row, MateEvaluation& out) {
    out.residual.segment<3>(row) = A.d - s * B.d;
    out.jacobianA.middleRows<3>(row) = A.D;
    out.jacobianB.middleRows<3>(row) = -s * B.D;
}

// Строка «n·(pa − pb) − value», где n — направление сущности N (принадлежит a или b).
void planeOffsetRow(const WorldEntity& A, const WorldEntity& B, double value, int row, MateEvaluation& out) {
    const Vec3 delta = A.p - B.p;
    out.residual(row) = B.d.dot(delta) - value;
    out.jacobianA.row(row) = B.d.transpose() * A.P;
    out.jacobianB.row(row) = delta.transpose() * B.D - B.d.transpose() * B.P;
}

// Строки «ub·(pa − pb), vb·(pa − pb)» — расстояние точки a до прямой b.
void lineOffsetRows(const WorldEntity& A, const WorldEntity& B, int row, MateEvaluation& out) {
    const Vec3 delta = A.p - B.p;
    out.residual(row) = B.u.dot(delta);
    out.residual(row + 1) = B.v.dot(delta);
    out.jacobianA.row(row) = B.u.transpose() * A.P;
    out.jacobianA.row(row + 1) = B.v.transpose() * A.P;
    out.jacobianB.row(row) = delta.transpose() * B.U - B.u.transpose() * B.P;
    out.jacobianB.row(row + 1) = delta.transpose() * B.V - B.v.transpose() * B.P;
}

// Угол θ компонента сопряжения Gear вокруг оси d от линии центров c и его производная по
// переменным (dt, ω) обоих компонентов (12 столбцов: a, затем b).
struct GearAngle {
    double theta = 0.0;
    Eigen::Matrix<double, 1, 12> grad;
};

using Mat312 = Eigen::Matrix<double, 3, 12>;

struct CenterLine {
    Vec3 c;
    Mat312 C;  // ∂c
    bool ok = false;
};

// c = w/|w|, w = Δ − da(da·Δ), Δ = pb − pa.
CenterLine centerLine(const WorldEntity& A, const WorldEntity& B) {
    CenterLine out;
    const Vec3 delta = B.p - A.p;
    const double axial = A.d.dot(delta);
    const Vec3 w = delta - A.d * axial;
    const double len = w.norm();
    if (len < 1e-12 * std::max(1.0, delta.norm())) return out;
    out.c = w / len;
    Mat312 dDelta, dDa;
    dDelta << -A.P, B.P;
    dDa << A.D, Mat36::Zero();
    const Mat3 I = Mat3::Identity();
    const Mat312 dw = (I - A.d * A.d.transpose()) * dDelta - (axial * I + A.d * delta.transpose()) * dDa;
    out.C = (I - out.c * out.c.transpose()) / len * dw;
    out.ok = true;
    return out;
}

// θ = atan2(y, x), x = u·c, y = u·(d × c); u, d — направления сущности (a или b, столбцы offset).
GearAngle gearAngle(const Vec3& u, const Mat36& U, const Vec3& d, const Mat36& D, int offset, const CenterLine& cl) {
    GearAngle g;
    const Vec3 dxc = d.cross(cl.c);
    const double x = u.dot(cl.c), y = u.dot(dxc);
    g.theta = std::atan2(y, x);
    Mat312 dU = Mat312::Zero(), dD = Mat312::Zero();
    dU.middleCols<6>(offset) = U;
    dD.middleCols<6>(offset) = D;
    const Eigen::Matrix<double, 1, 12> dx = cl.c.transpose() * dU + u.transpose() * cl.C;
    // dy = (d × c)·du + (c × u)·dd + (u × d)·dc.
    const Eigen::Matrix<double, 1, 12> dy =
        dxc.transpose() * dU + cl.c.cross(u).transpose() * dD + u.cross(d).transpose() * cl.C;
    g.grad = (x * dy - y * dx) / (x * x + y * y);
    return g;
}

// Отражение мировой точки p в плоскости симметрии C: R(p) = p − 2n(n·(p − pc)). viaPlane —
// производная R по переменным компонента плоскости (при неизменной p); по p производная H = I − 2nnᵀ.
struct Reflected {
    Vec3 p;
    Mat36 viaPlane;
};

Mat3 householder(const Vec3& n) { return Mat3::Identity() - 2.0 * n * n.transpose(); }

Reflected reflectPoint(const Vec3& p, const WorldEntity& C) {
    const Vec3 w = p - C.p;
    const double k = C.d.dot(w);
    Reflected r;
    r.p = p - 2.0 * C.d * k;
    r.viaPlane = -2.0 * (k * Mat3::Identity() + C.d * w.transpose()) * C.D + 2.0 * C.d * C.d.transpose() * C.P;
    return r;
}

// Строки «da − s·H·db» симметрии направлений относительно плоскости C.
void reflectedDirectionRows(const WorldEntity& A, const WorldEntity& B, const WorldEntity& C, double s, int row,
                            MateEvaluation& out) {
    const Mat3 H = householder(C.d);
    out.residual.segment<3>(row) = A.d - s * (H * B.d);
    out.jacobianA.middleRows<3>(row) = A.D;
    out.jacobianB.middleRows<3>(row) = -s * (H * B.D);
    out.jacobianC.middleRows<3>(row) = 2.0 * s * (B.d.dot(C.d) * Mat3::Identity() + C.d * B.d.transpose()) * C.D;
}

double wrapAngle(double a) {
    constexpr double kTwoPi = 6.283185307179586;
    a = std::fmod(a + 3.141592653589793, kTwoPi);
    if (a < 0) a += kTwoPi;
    return a - 3.141592653589793;
}

}  // namespace

kernel::Result<Eigen::Vector2d> gearAngles(const Mate& m, const Transform& poseA, const Transform& poseB) {
    using R = kernel::Result<Eigen::Vector2d>;
    if (m.type != MateType::Gear) return R::failure(ErrorCode::InvalidInput, "gearAngles: not a gear mate");
    const WorldEntity A = toWorld(m.a.entity, poseA, true);
    const WorldEntity B = toWorld(m.b.entity, poseB, true);
    const CenterLine cl = centerLine(A, B);
    if (!cl.ok) return R::failure(ErrorCode::InvalidInput, "Gear: the axes coincide (no centre line)");
    const GearAngle ga = gearAngle(A.u, A.U, A.d, A.D, 0, cl);
    const GearAngle gb = gearAngle(B.u, B.U, B.d, B.D, 6, cl);
    return Eigen::Vector2d(ga.theta, gb.theta);
}

namespace detail {

void evaluateResolved(const Mate& m, const Transform& poseA, const Transform& poseB, const Transform& poseC,
                      MateEvaluation& out) {
    const int n = equationCount(m.form);
    out.residual.resize(n);
    out.jacobianA.resize(n, 6);
    out.jacobianB.resize(n, 6);
    out.jacobianC.resize(usesThirdFeature(m.form) ? n : 0, 6);
    if (out.jacobianC.rows() > 0) out.jacobianC.setZero();
    const double s = signOf(m.alignment);

    if (m.form == MateForm::Rigid) {
        const Transform rel = m.relative.value_or(Transform::identity());
        const Vec3 arm = poseA.rotation * rel.position;  // плечо целевой точки относительно ta
        const Vec3 target = arm + poseA.position;
        out.residual.segment<3>(0) = poseB.position - target;
        out.jacobianA.middleRows<3>(0) = -pointJac(arm);
        out.jacobianB.middleRows<3>(0) = pointJac(Vec3::Zero());
        const Quat targetRot = poseA.rotation * rel.rotation;
        for (int k = 0; k < 2; ++k) {
            const Vec3 axis = k == 0 ? Vec3::UnitX() : Vec3::UnitY();
            const Vec3 eb = poseB.rotation * axis;
            const Vec3 et = targetRot * axis;
            const int row = 3 + 3 * k;
            out.residual.segment<3>(row) = eb - et;
            out.jacobianB.middleRows<3>(row) = dirJac(eb);
            out.jacobianA.middleRows<3>(row) = -dirJac(et);
        }
        return;
    }

    if (m.form == MateForm::Gear) {
        // wrap(θa − θa0) + σ·u·wrap(θb − θb0), σ = +s при внешнем зацеплении (оси сонаправлены —
        // вращение в разные стороны), −s при внутреннем.
        const WorldEntity A = toWorld(m.a.entity, poseA, true);
        const WorldEntity B = toWorld(m.b.entity, poseB, true);
        const CenterLine cl = centerLine(A, B);
        if (!cl.ok) {
            // Оси совпали: передача не определена — невязка 0 без вклада в якобиан
            // (диагностика покажет недоопределённость).
            out.residual(0) = 0.0;
            out.jacobianA.setZero();
            out.jacobianB.setZero();
            return;
        }
        const GearAngle ga = gearAngle(A.u, A.U, A.d, A.D, 0, cl);
        const GearAngle gb = gearAngle(B.u, B.U, B.d, B.D, 6, cl);
        const Eigen::Vector2d phase = m.gearPhase.value_or(Eigen::Vector2d::Zero());
        const double sigma = (m.internalTangency ? -1.0 : 1.0) * s;
        out.residual(0) = wrapAngle(ga.theta - phase(0)) + sigma * m.value * wrapAngle(gb.theta - phase(1));
        const Eigen::Matrix<double, 1, 12> g = ga.grad + sigma * m.value * gb.grad;
        out.jacobianA.row(0) = g.leftCols<6>();
        out.jacobianB.row(0) = g.rightCols<6>();
        return;
    }

    if (m.form == MateForm::SymmetricPoints || m.form == MateForm::SymmetricLines ||
        m.form == MateForm::SymmetricPlanes) {
        const bool lines = m.form == MateForm::SymmetricLines;
        const WorldEntity A = toWorld(m.a.entity, poseA, lines);
        const WorldEntity B = toWorld(m.b.entity, poseB, false);
        const WorldEntity C = toWorld(m.c->entity, poseC, false);
        const Mat3 H = householder(C.d);
        const Reflected R = reflectPoint(B.p, C);
        if (m.form == MateForm::SymmetricPoints) {
            out.residual = A.p - R.p;
            out.jacobianA = A.P;
            out.jacobianB = -(H * B.P);
            out.jacobianC = -R.viaPlane;
            return;
        }
        reflectedDirectionRows(A, B, C, s, 0, out);
        const Vec3 delta = A.p - R.p;
        if (lines) {
            for (int k = 0; k < 2; ++k) {
                const Vec3& u = k == 0 ? A.u : A.v;
                const Mat36& U = k == 0 ? A.U : A.V;
                out.residual(3 + k) = u.dot(delta);
                out.jacobianA.row(3 + k) = delta.transpose() * U + u.transpose() * A.P;
                out.jacobianB.row(3 + k) = -u.transpose() * H * B.P;
                out.jacobianC.row(3 + k) = -u.transpose() * R.viaPlane;
            }
        } else {
            out.residual(3) = A.d.dot(delta);
            out.jacobianA.row(3) = delta.transpose() * A.D + A.d.transpose() * A.P;
            out.jacobianB.row(3) = -A.d.transpose() * H * B.P;
            out.jacobianC.row(3) = -A.d.transpose() * R.viaPlane;
        }
        return;
    }

    if (m.form == MateForm::Width) {
        const WorldEntity A = toWorld(m.a.entity, poseA, false);
        const WorldEntity A2 = toWorld(m.a2->entity, poseA, false);
        const WorldEntity B = toWorld(m.b.entity, poseB, false);
        const WorldEntity B2 = toWorld(m.b2->entity, poseB, false);
        directionRows(A, B, s, 0, out);
        const double f = m.value;
        const Vec3 mid = 0.5 * (B.p + B2.p);
        const Vec3 w = mid - (1.0 - f) * A.p - f * A2.p;
        out.residual(3) = A.d.dot(w);
        out.jacobianA.row(3) = w.transpose() * A.D - A.d.transpose() * ((1.0 - f) * A.P + f * A2.P);
        out.jacobianB.row(3) = 0.5 * A.d.transpose() * (B.P + B2.P);
        return;
    }

    if (m.form == MateForm::AngleOriented) {
        const WorldEntity A = toWorld(m.a.entity, poseA, false);
        const WorldEntity B = toWorld(m.b.entity, poseB, false);
        const WorldEntity C = toWorld(m.c->entity, poseC, false);
        const Vec3 cross = A.d.cross(B.d);
        const double x = A.d.dot(B.d);
        const double y = C.d.dot(cross);
        const double r2 = x * x + y * y;
        out.jacobianA.setZero();
        out.jacobianB.setZero();
        if (r2 < 1e-18) {
            out.residual(0) = 0.0;  // da ∥ db ⟂ k или вырожденные направления: угол не определён
            return;
        }
        const double sigma = s;  // Aligned: +θ, AntiAligned: −θ
        out.residual(0) = wrapAngle(std::atan2(y, x) - sigma * m.value);
        // dx = db·dda + da·ddb; dy = (da × db)·dk + (db × k)·dda + (k × da)·ddb.
        const Eigen::Matrix<double, 1, 6> dxA = B.d.transpose() * A.D;
        const Eigen::Matrix<double, 1, 6> dxB = A.d.transpose() * B.D;
        const Eigen::Matrix<double, 1, 6> dyA = B.d.cross(C.d).transpose() * A.D;
        const Eigen::Matrix<double, 1, 6> dyB = C.d.cross(A.d).transpose() * B.D;
        const Eigen::Matrix<double, 1, 6> dyC = cross.transpose() * C.D;
        out.jacobianA.row(0) = (x * dyA - y * dxA) / r2;
        out.jacobianB.row(0) = (x * dyB - y * dxB) / r2;
        out.jacobianC.row(0) = (x * dyC) / r2;
        return;
    }

    if (isLimitForm(m.form)) {
        const bool basis = false;
        const WorldEntity A = toWorld(m.a.entity, poseA, basis);
        const WorldEntity B = toWorld(m.b.entity, poseB, basis);
        out.jacobianA.setZero();
        out.jacobianB.setZero();
        const int row = n - 1;
        const double bound = m.limit == LimitState::AtMax ? m.valueMax : m.value;
        if (m.form == MateForm::LimitPlanePlane) directionRows(A, B, s, 0, out);
        if (m.limit == LimitState::Inactive) {
            out.residual(row) = 0.0;  // неактивное неравенство исключено из системы
            return;
        }
        switch (m.form) {
            case MateForm::LimitPointPoint: {
                const Vec3 delta = A.p - B.p;
                out.residual(0) = (delta.squaredNorm() - bound * bound) / (2.0 * bound);
                out.jacobianA.row(0) = delta.transpose() * A.P / bound;
                out.jacobianB.row(0) = -delta.transpose() * B.P / bound;
                break;
            }
            case MateForm::LimitPointPlane:
                planeOffsetRow(A, B, bound, 0, out);
                break;
            case MateForm::LimitPlanePlane:
                planeOffsetRow(A, B, bound, 3, out);
                break;
            default: {  // LimitAngle
                out.residual(0) = A.d.dot(B.d) - std::cos(bound);
                out.jacobianA.row(0) = B.d.transpose() * A.D;
                out.jacobianB.row(0) = A.d.transpose() * B.D;
                break;
            }
        }
        return;
    }

    if (m.form == MateForm::LineLineLocked) {
        const WorldEntity A = toWorld(m.a.entity, poseA, true);
        const WorldEntity B = toWorld(m.b.entity, poseB, true);
        directionRows(A, B, s, 0, out);
        lineOffsetRows(A, B, 3, out);
        const double phi = m.lockPhase.value_or(0.0);
        const double c = std::cos(phi), sn = std::sin(phi);
        const Vec3 w = c * B.v - sn * B.u;
        out.residual(5) = A.u.dot(w);
        out.jacobianA.row(5) = w.transpose() * A.U;
        out.jacobianB.row(5) = A.u.transpose() * (c * B.V - sn * B.U);
        return;
    }

    const bool basisB = m.form == MateForm::PointLine || m.form == MateForm::LineLine;
    const WorldEntity A = toWorld(m.a.entity, poseA, false);
    const WorldEntity B = toWorld(m.b.entity, poseB, basisB);

    switch (m.form) {
        case MateForm::PointPoint:
            out.residual = A.p - B.p;
            out.jacobianA = A.P;
            out.jacobianB = -B.P;
            break;
        case MateForm::PointPlane:
            planeOffsetRow(A, B, m.value, 0, out);
            break;
        case MateForm::PointLine:
            lineOffsetRows(A, B, 0, out);
            break;
        case MateForm::PlanePlane:
            directionRows(A, B, s, 0, out);
            planeOffsetRow(A, B, m.value, 3, out);
            break;
        case MateForm::LineLine:
            directionRows(A, B, s, 0, out);
            lineOffsetRows(A, B, 3, out);
            break;
        case MateForm::PointPointDistance: {
            const Vec3 delta = A.p - B.p;
            const double dist = m.value;
            out.residual(0) = (delta.squaredNorm() - dist * dist) / (2.0 * dist);
            out.jacobianA.row(0) = delta.transpose() * A.P / dist;
            out.jacobianB.row(0) = -delta.transpose() * B.P / dist;
            break;
        }
        case MateForm::Angle:
        case MateForm::Perpendicular: {
            const double c = m.form == MateForm::Angle ? std::cos(m.value) : 0.0;
            out.residual(0) = A.d.dot(B.d) - c;
            out.jacobianA.row(0) = B.d.transpose() * A.D;
            out.jacobianB.row(0) = A.d.transpose() * B.D;
            break;
        }
        case MateForm::Parallel:
            directionRows(A, B, s, 0, out);
            break;
        case MateForm::TangentPlaneCylinder: {
            // a — плоскость (pa, na), b — цилиндр (pb, db, ρ).
            out.residual(0) = A.d.dot(B.d);
            out.jacobianA.row(0) = B.d.transpose() * A.D;
            out.jacobianB.row(0) = A.d.transpose() * B.D;
            const Vec3 delta = B.p - A.p;
            out.residual(1) = A.d.dot(delta) - s * B.radius;
            out.jacobianA.row(1) = delta.transpose() * A.D - A.d.transpose() * A.P;
            out.jacobianB.row(1) = A.d.transpose() * B.P;
            break;
        }
        case MateForm::TangentCylinderCylinder: {
            directionRows(A, B, s, 0, out);
            const double dist = m.internalTangency ? std::abs(A.radius - B.radius) : A.radius + B.radius;
            const Vec3 delta = A.p - B.p;
            const double axial = B.d.dot(delta);
            const Vec3 w = delta - B.d * axial;
            out.residual(3) = (w.squaredNorm() - dist * dist) / (2.0 * dist);
            out.jacobianA.row(3) = w.transpose() * A.P / dist;
            out.jacobianB.row(3) = (-w.transpose() * B.P - axial * delta.transpose() * B.D) / dist;
            break;
        }
        case MateForm::TangentPlaneSphere: {
            const Vec3 delta = B.p - A.p;
            out.residual(0) = A.d.dot(delta) - s * B.radius;
            out.jacobianA.row(0) = delta.transpose() * A.D - A.d.transpose() * A.P;
            out.jacobianB.row(0) = A.d.transpose() * B.P;
            break;
        }
        default:
            break;
    }
}

}  // namespace detail

kernel::Result<MateEvaluation> evaluateMate(const Mate& mate, const Transform& poseA, const Transform& poseB,
                                            const Transform& poseC) {
    if (mate.form == MateForm::Unprepared) {
        return kernel::Result<MateEvaluation>::failure(ErrorCode::InvalidInput,
                                                       "mate is not prepared (call prepareMate)");
    }
    const Mate resolved = resolveLimitState(resolveAlignment(mate, poseA, poseB, poseC), poseA, poseB);
    MateEvaluation ev;
    detail::evaluateResolved(resolved, poseA, poseB, poseC, ev);
    return ev;
}

kernel::Result<double> lockAngle(const Mate& m, const Transform& poseA, const Transform& poseB) {
    using R = kernel::Result<double>;
    if (m.form != MateForm::LineLineLocked) return R::failure(ErrorCode::InvalidInput, "lockAngle: not a locked concentric mate");
    const WorldEntity A = toWorld(m.a.entity, poseA, true);
    const WorldEntity B = toWorld(m.b.entity, poseB, true);
    return std::atan2(A.u.dot(B.v), A.u.dot(B.u));
}

}  // namespace bendcore::assembly_v2
