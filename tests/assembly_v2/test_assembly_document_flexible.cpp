// Гибкие подсборки (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 16): подсборка «цилиндр-шток» во
// внешнем механизме решается вместе с ним и даёт тот же закон движения, что плоская сборка из тех же
// деталей и сопряжений, и аналитический закон; положения хранит вхождение; отмена; сохранение;
// разнесённый вид вложенных вхождений. Эталоны — формулы геометрии механизма, а не результат решателя.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>

#include <BRepPrimAPI_MakeCylinder.hxx>

#include <map>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

// Механизм в плоскости XY (оси шарниров — Z). Основание G с пальцами A (0, 0) и B (150, 0);
// рычаг L длиной 60 на пальце B; цилиндр C на пальце A; шток R скользит в отверстии цилиндра и
// шарнирно соединён с концом рычага. Ось скольжения цилиндра и штока — локальная Z деталей,
// поэтому их положения повёрнуты на 90° вокруг Y: локальная Z → ось X мира, локальная X → −Z.
constexpr double kLever = 60.0;
constexpr double kPinB = 150.0;
constexpr double kHingeZ = 10.0;  // шарнир цилиндра на локальной оси Z
constexpr double kRodHole = 95.0; // шарнир штока на локальной оси Z
constexpr double kPlaneZ = 12.0;  // ось скольжения над основанием

TopoDS_Shape crossCylinder(double x, double y, double z, double r, double h) {
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp::DX()), r, h).Shape();
}

std::uint32_t xCylinderFace(const TopoDS_Shape& shape, double r) {
    auto i = findFace(shape, [r](const BRepAdaptor_Surface& s, const TopoDS_Face&) {
        if (s.GetType() != GeomAbs_Cylinder) return false;
        const gp_Cylinder c = s.Cylinder();
        return std::abs(c.Radius() - r) < 1e-9 && std::abs(std::abs(c.Axis().Direction().X()) - 1.0) < 1e-9;
    });
    EXPECT_TRUE(i.has_value());
    return i.value_or(0);
}

// Плоская грань с нормалью вдоль оси axis (0 — X, 1 — Y), координата plane, знак нормали sign.
std::uint32_t sideFace(const TopoDS_Shape& shape, int axis, double plane, double sign) {
    auto i = findFace(shape, [&](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
        if (s.GetType() != GeomAbs_Plane) return false;
        const gp_Ax3 a = s.Plane().Position();
        gp_Dir n = a.XDirection().Crossed(a.YDirection());
        if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
        const double c = axis == 0 ? n.X() : n.Y();
        const double loc = axis == 0 ? a.Location().X() : a.Location().Y();
        return std::abs(loc - plane) < 1e-9 && std::abs(c - sign) < 1e-9;
    });
    EXPECT_TRUE(i.has_value()) << "no planar face axis=" << axis << " at " << plane;
    return i.value_or(0);
}

struct Shapes {
    TopoDS_Shape ground, lever, body, rod;
    Shapes() {
        ground = fuse(fuse(box(-30, -30, -10, 220, 100, 10), cylinder(0, 0, 0, 3, 30)), cylinder(kPinB, 0, 0, 5, 30));
        lever = cut(cut(box(-10, -10, 0, 80, 20, 6), cylinder(0, 0, -1, 5, 8)), cylinder(kLever, 0, -1, 3, 8));
        body = cut(cut(box(-12, -12, 0, 24, 24, 80), cylinder(0, 0, -1, 4, 82)), crossCylinder(-13, 0, kHingeZ, 3, 26));
        rod = cut(cylinder(0, 0, 0, 3.5, 100), crossCylinder(-4, 0, kRodHole, 1.5, 8));
    }
};

// Аналитические положения при угле рычага phi (рад, против часовой от оси X): конец рычага
// T = B + l(cos, sin); цилиндр и шток лежат на прямой A → T, A = (0, 0).
struct Law {
    Transform lever, body, rod;
    Vec3 tip;
    double length;  // |T − A|
};

Transform axisFrame(double alpha, const Vec3& p) {
    return Transform::fromAxisAngle(Vec3::UnitZ(), alpha, p) * Transform::fromAxisAngle(Vec3::UnitY(), kPi / 2);
}

Law analytic(double phi) {
    Law l;
    l.tip = Vec3(kPinB + kLever * std::cos(phi), kLever * std::sin(phi), 0);
    l.length = l.tip.norm();
    const Vec3 u = l.tip / l.length;
    const double alpha = std::atan2(u.y(), u.x());
    l.lever = Transform::fromAxisAngle(Vec3::UnitZ(), phi, Vec3(kPinB, 0, 0));
    l.body = axisFrame(alpha, Vec3(0, 0, kPlaneZ) - kHingeZ * u);
    l.rod = axisFrame(alpha, Vec3(l.tip.x(), l.tip.y(), kPlaneZ) - kRodHole * u);
    return l;
}

enum class Mode { Flat, Embedded, External };

struct Mechanism {
    Shapes shapes;
    AssemblyDocument doc{"Механизм"};
    LoadOptions options;
    std::string subText;
    DefinitionId subDef = 0;
    OccurrenceId ground = 0, lever = 0, sub = 0, body = 0, rod = 0;
    MateId drive = 0;
    // Пути к деталям цилиндра и штока.
    OccurrencePath bodyPath, rodPath;

    // Положение компонента в мире.
    Transform pose(const OccurrencePath& path) const { return doc.worldPlacement(path).value(); }
    Transform pose(OccurrenceId id) const { return pose(OccurrencePath{id}); }

    void build(Mode mode, double phi0) {
        const Law l0 = analytic(phi0);
        auto gD = doc.addPart("Основание", {shapes.ground, nullptr}).value();
        auto lD = doc.addPart("Рычаг", {shapes.lever, nullptr}).value();
        auto bD = doc.addPart("Цилиндр", {shapes.body, nullptr}).value();
        auto rD = doc.addPart("Шток", {shapes.rod, nullptr}).value();
        ground = doc.addOccurrence(gD, Transform::identity(), "Основание").value();
        ASSERT_TRUE(doc.setFixed(ground, true).ok());
        lever = doc.addOccurrence(lD, l0.lever, "Рычаг").value();
        if (mode == Mode::Flat) {
            body = doc.addOccurrence(bD, l0.body, "Цилиндр").value();
            rod = doc.addOccurrence(rD, l0.rod, "Шток").value();
            bodyPath = {body};
            rodPath = {rod};
            addSliding({}, bodyPath, rodPath, std::nullopt);
        } else if (mode == Mode::Embedded) {
            subDef = doc.addSubassembly("Цилиндр-шток").value();
            body = doc.addOccurrence(bD, l0.body, "Цилиндр", subDef).value();
            rod = doc.addOccurrence(rD, l0.rod, "Шток", subDef).value();
            sub = doc.addOccurrence(subDef, Transform::identity(), "Привод").value();
            bodyPath = {sub, body};
            rodPath = {sub, rod};
            addSliding({}, {body}, {rod}, subDef);
        } else {
            AssemblyDocument inner("Цилиндр-шток");
            auto ib = inner.addPart("Цилиндр", {shapes.body, nullptr}).value();
            auto ir = inner.addPart("Шток", {shapes.rod, nullptr}).value();
            auto ibo = inner.addOccurrence(ib, l0.body, "Цилиндр").value();
            auto iro = inner.addOccurrence(ir, l0.rod, "Шток").value();
            ASSERT_TRUE(inner.addMate(slidingSpec({ibo}, {iro})).ok());
            subText = inner.toJson().value();
            options.assemblies = [this](const std::string& source) -> bendcore::kernel::Result<std::string> {
                if (source == "actuator.json") return subText;
                return bendcore::kernel::Error{ErrorCode::IoError, "no such source " + source};
            };
            subDef = doc.addSubassemblyFromSource("Цилиндр-шток", "actuator.json", options).value();
            sub = doc.addOccurrence(subDef, Transform::identity(), "Привод").value();
            const Definition& d = doc.definition(subDef);
            for (const Occurrence& o : d.occurrences) (o.name == "Цилиндр" ? body : rod) = o.id;
            bodyPath = {sub, body};
            rodPath = {sub, rod};
        }
        addOuter();
        auto angle = doc.addMate(MateSpec::angle(faceRef(lever, sideFace(shapes.lever, 1, -10, -1)),
                                                 faceRef(ground, sideFace(shapes.ground, 1, -30, -1)), phi0));
        ASSERT_TRUE(angle.ok()) << angle.error().message;
        drive = angle.value();
    }

    GeometryRef ref(const OccurrencePath& path, std::uint32_t face) const {
        return {path, ElementRef::face(face), EntityUse::Auto};
    }

    MateSpec slidingSpec(const OccurrencePath& bodyP, const OccurrencePath& rodP) const {
        return MateSpec::concentric(ref(rodP, cylinderFace(shapes.rod, 3.5)), ref(bodyP, cylinderFace(shapes.body, 4)));
    }

    void addSliding(const OccurrencePath&, const OccurrencePath& bodyP, const OccurrencePath& rodP,
                    std::optional<DefinitionId> container) {
        auto m = doc.addMate(slidingSpec(bodyP, rodP), container);
        ASSERT_TRUE(m.ok()) << m.error().message;
    }

    // Шарниры и посадка на основание — всегда на верхнем уровне.
    void addOuter() {
        auto add = [&](MateSpec spec) {
            auto r = doc.addMate(std::move(spec));
            ASSERT_TRUE(r.ok()) << r.error().message;
        };
        add(MateSpec::concentric(ref(bodyPath, xCylinderFace(shapes.body, 3)), ref({ground}, cylinderFace(shapes.ground, 3, 0, 0))));
        add(MateSpec::coincident(ref(bodyPath, sideFace(shapes.body, 0, 12, 1)),
                                 ref({ground}, horizontalFace(shapes.ground, 0, 1)), Alignment::AntiAligned));
        add(MateSpec::concentric(ref(rodPath, xCylinderFace(shapes.rod, 1.5)),
                                 ref({lever}, cylinderFace(shapes.lever, 3, kLever, 0))));
        add(MateSpec::concentric(ref({lever}, cylinderFace(shapes.lever, 5, 0, 0)),
                                 ref({ground}, cylinderFace(shapes.ground, 5, kPinB, 0))));
        add(MateSpec::coincident(ref({lever}, horizontalFace(shapes.lever, 0, -1)),
                                 ref({ground}, horizontalFace(shapes.ground, 0, 1)), Alignment::AntiAligned));
    }

    void setAngle(double phi) {
        MateSpec spec = doc.findMate(drive)->spec;
        spec.value = phi;
        ASSERT_TRUE(doc.editMate(drive, spec).ok());
    }
};

void expectPoseNear(const Transform& got, const Transform& want, double tol, const std::string& what) {
    EXPECT_NEAR((got.position - want.position).norm(), 0.0, tol) << what << " position";
    EXPECT_NEAR((got.applyToDirection(Vec3::UnitZ()) - want.applyToDirection(Vec3::UnitZ())).norm(), 0.0, tol) << what << " Z";
    EXPECT_NEAR((got.applyToDirection(Vec3::UnitX()) - want.applyToDirection(Vec3::UnitX())).norm(), 0.0, tol) << what << " X";
}

}  // namespace

// Закон движения: 24 положения привода рычага; шток и цилиндр гибкой подсборки (встроенной и внешней)
// стоят там же, где в плоской сборке и по геометрии механизма.
TEST(AssemblyDocumentFlexible, ActuatorMotionMatchesFlatAssemblyAndAnalyticLaw) {
    const double phi0 = 100.0 * kPi / 180.0;
    Mechanism flat, embedded, external;
    flat.build(Mode::Flat, phi0);
    embedded.build(Mode::Embedded, phi0);
    external.build(Mode::External, phi0);
    ASSERT_TRUE(embedded.doc.setOccurrenceFlexible(embedded.sub, true).ok());
    ASSERT_TRUE(external.doc.setOccurrenceFlexible(external.sub, true).ok());

    int dofFlat = -1;
    for (int k = 0; k < 24; ++k) {
        const double phi = phi0 + k * 3.0 * kPi / 180.0;
        const Law law = analytic(phi);
        std::map<std::string, DocumentSolveReport> reports;
        for (Mechanism* m : {&flat, &embedded, &external}) {
            m->setAngle(phi);
            auto r = m->doc.solve();
            ASSERT_TRUE(r.ok()) << r.error().message;
            ASSERT_TRUE(r.value().success) << "k=" << k;
            EXPECT_EQ(r.value().totalDof, 0) << "k=" << k;
            if (m == &flat) dofFlat = r.value().totalDof;
            expectPoseNear(m->pose(m->lever), law.lever, 1e-6, "lever");
            expectPoseNear(m->pose(m->bodyPath), law.body, 1e-6, "cylinder");
            expectPoseNear(m->pose(m->rodPath), law.rod, 1e-6, "rod");
            // Положение штока по оси цилиндра: вылет конца штока от шарнира цилиндра равен |T − A|.
            const Vec3 hole = m->pose(m->rodPath).applyToPoint(Vec3(0, 0, kRodHole));
            const Vec3 hinge = m->pose(m->bodyPath).applyToPoint(Vec3(0, 0, kHingeZ));
            EXPECT_NEAR((hole - hinge).norm(), law.length, 1e-6) << "k=" << k;
        }
        // Плоская и гибкие сборки — один закон движения.
        for (Mechanism* m : {&embedded, &external}) {
            expectPoseNear(m->pose(m->rodPath), flat.pose(flat.rodPath), 1e-8, "rod vs flat");
            expectPoseNear(m->pose(m->bodyPath), flat.pose(flat.bodyPath), 1e-8, "cylinder vs flat");
        }
    }
    EXPECT_EQ(dofFlat, 0);
    // Положения деталей — у вхождения, определение подсборки не тронуто: детали стоят там, где были вставлены.
    const Law start = analytic(phi0);
    for (const Occurrence& o : embedded.doc.definition(embedded.subDef).occurrences)
        expectPoseNear(o.placement, o.id == embedded.body ? start.body : start.rod, 1e-12, "definition");
}

// Без привода рычага у механизма одна степень свободы: гибкая и плоская сборки видят её одинаково.
TEST(AssemblyDocumentFlexible, DegreesOfFreedomMatchFlatAssembly) {
    const double phi0 = 120.0 * kPi / 180.0;
    Mechanism flat, flexible;
    flat.build(Mode::Flat, phi0);
    flexible.build(Mode::Embedded, phi0);
    ASSERT_TRUE(flexible.doc.setOccurrenceFlexible(flexible.sub, true).ok());
    for (Mechanism* m : {&flat, &flexible}) ASSERT_TRUE(m->doc.setMateSuppressed(m->drive, true).ok());
    auto a = flat.doc.solve();
    auto b = flexible.doc.solve();
    ASSERT_TRUE(a.ok() && b.ok());
    EXPECT_EQ(a.value().totalDof, 1);
    EXPECT_EQ(b.value().totalDof, 1);
    // Гибкая подсборка в той же подсистеме, что рычаг: компоненты — пути деталей.
    ASSERT_EQ(b.value().subsystems.size(), a.value().subsystems.size());
    bool found = false;
    for (const DocumentSubsystem& s : b.value().subsystems)
        for (const OccurrencePath& c : s.components)
            if (c == flexible.rodPath) found = true;
    EXPECT_TRUE(found);
    // Жёсткая подсборка (режим по умолчанию): подсборка — одно тело, её сопряжения не решаются.
    ASSERT_TRUE(flexible.doc.setOccurrenceFlexible(flexible.sub, false).ok());
    auto rigid = flexible.doc.solve();
    ASSERT_TRUE(rigid.ok());
    // Подсборка — одно тело: A, B и жёсткое звено A–T замыкают треугольник с рычагом, степеней свободы нет.
    EXPECT_EQ(rigid.value().totalDof, 0);
}

// Два вхождения одной подсборки стоят в разных положениях; сохранение и загрузка побитно.
TEST(AssemblyDocumentFlexible, TwoInstancesKeepDifferentPlacementsBitwise) {
    const double phi0 = 110.0 * kPi / 180.0;
    Mechanism m;
    m.build(Mode::Embedded, phi0);
    ASSERT_TRUE(m.doc.setMateSuppressed(m.drive, true).ok());
    // Второе вхождение той же подсборки без внешних сопряжений.
    auto second = m.doc.addOccurrence(m.subDef, Transform::fromTranslation(Vec3(0, 200, 0)), "Привод 2").value();
    ASSERT_TRUE(m.doc.setOccurrenceFlexible(m.sub, true).ok());
    ASSERT_TRUE(m.doc.setOccurrenceFlexible(second, true).ok());
    // Шток второго вхождения выдвинут вдоль оси скольжения на 17 мм, первого — на 5.
    // Положение детали у вхождения: смещение вдоль оси штока в СК вхождения.
    const Transform base = m.doc.placementInTopLevel({m.sub, m.rod}).value();
    const Vec3 axis = base.applyToDirection(Vec3::UnitZ());
    ASSERT_TRUE(m.doc.setComponentPlacement({m.sub, m.rod}, Transform::fromTranslation(5 * axis) * base).ok());
    ASSERT_TRUE(m.doc.setComponentPlacement({second, m.rod}, Transform::fromTranslation(17 * axis) * base).ok());
    auto r = m.doc.solve();
    ASSERT_TRUE(r.ok()) << r.error().message;
    // Шток держит ось цилиндра (внутреннее сопряжение), скольжение каждого вхождения сохраняется.
    const double slide1 = (m.pose({m.sub, m.rod}).position - m.pose({m.sub, m.body}).position).dot(axis);
    const double slide2 = (m.pose({second, m.rod}).position - m.pose({second, m.body}).position).dot(axis);
    EXPECT_GT(std::abs(slide1 - slide2), 1.0);
    EXPECT_FALSE(m.pose({m.sub, m.rod}).position.isApprox(m.pose({second, m.rod}).position, 1e-3));
    // Определение подсборки не изменилось.
    EXPECT_EQ(m.doc.definition(m.subDef).occurrences[1].placement.position, analytic(phi0).rod.position);

    const std::string text = m.doc.toJson().value();
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().document.toJson().value(), text);
    for (OccurrenceId top : {m.sub, second}) {
        const Occurrence* a = m.doc.findOccurrence(top);
        const Occurrence* b = loaded.value().document.findOccurrence(top);
        ASSERT_NE(b, nullptr);
        EXPECT_TRUE(b->flexible);
        ASSERT_EQ(a->flexComponents.size(), b->flexComponents.size());
        for (const auto& [key, pose] : a->flexComponents) {
            const auto it = b->flexComponents.find(key);
            ASSERT_NE(it, b->flexComponents.end());
            EXPECT_EQ(it->second.placement.position, pose.placement.position);
            EXPECT_EQ(it->second.placement.rotation.coeffs(), pose.placement.rotation.coeffs());
        }
    }
    // Определение хранит сопряжения подсборки.
    EXPECT_EQ(loaded.value().document.definition(m.subDef).mates.size(), 1u);
}

// Внешняя подсборка: гибкая вставка читает сопряжения её файла; сохранение и загрузка побитно.
TEST(AssemblyDocumentFlexible, ExternalSubassemblyRoundTrip) {
    const double phi0 = 130.0 * kPi / 180.0;
    Mechanism m;
    m.build(Mode::External, phi0);
    ASSERT_TRUE(m.doc.setOccurrenceFlexible(m.sub, true).ok());
    EXPECT_EQ(m.doc.definition(m.subDef).mates.size(), 1u);
    EXPECT_TRUE(m.doc.isReadOnlyAssembly(m.subDef));
    // Сопряжения внешней подсборки — только для чтения.
    const MateId inner = m.doc.definition(m.subDef).mates[0].id;
    EXPECT_FALSE(m.doc.setMateSuppressed(inner, true).ok());
    EXPECT_FALSE(m.doc.removeMate(inner).ok());
    m.setAngle(phi0 + 0.2);
    auto first = m.doc.solve();
    ASSERT_TRUE(first.ok()) << first.error().message;
    ASSERT_TRUE(first.value().success);
    const std::string text = m.doc.toJson().value();
    auto loaded = AssemblyDocument::fromJson(text, m.options);
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument& d = loaded.value().document;
    // Номера вхождений внешней подсборки назначаются при чтении файла (счётчик next.occurrence растёт
    // с каждым чтением, как и до гибких подсборок), поэтому текст сравнивается без него: положения
    // деталей у вхождения совпадают побитно.
    const Occurrence* before = m.doc.findOccurrence(m.sub);
    const Occurrence* after = d.findOccurrence(m.sub);
    ASSERT_EQ(before->flexComponents.size(), after->flexComponents.size());
    EXPECT_EQ(before->flexComponents.size(), 2u);
    std::vector<Transform> a, b;
    for (const auto& [k, v] : before->flexComponents) a.push_back(v.placement);
    for (const auto& [k, v] : after->flexComponents) b.push_back(v.placement);
    std::sort(a.begin(), a.end(), [](const Transform& x, const Transform& y) { return x.position.x() < y.position.x(); });
    std::sort(b.begin(), b.end(), [](const Transform& x, const Transform& y) { return x.position.x() < y.position.x(); });
    for (std::size_t i = 0; i < a.size(); ++i) {
        EXPECT_EQ(a[i].position, b[i].position);
        EXPECT_EQ(a[i].rotation.coeffs(), b[i].rotation.coeffs());
    }
    EXPECT_TRUE(d.findOccurrence(m.sub)->flexible);
    EXPECT_EQ(d.definition(m.subDef).mates.size(), 1u);
    // Загруженный документ решается в те же положения.
    // Внутри файла подсборки вхождения нумеруются заново: путь штока ищется по имени.
    OccurrencePath loadedRod{m.sub, 0};
    for (const Occurrence& o : d.definition(m.subDef).occurrences)
        if (o.name == "Шток") loadedRod[1] = o.id;
    expectPoseNear(d.worldPlacement(loadedRod).value(), m.pose(m.rodPath), 1e-12, "rod after load");
    auto again = d.solve();
    ASSERT_TRUE(again.ok() && again.value().success);
    expectPoseNear(d.worldPlacement(loadedRod).value(), analytic(phi0 + 0.2).rod, 1e-6, "rod law after load");
}

// Отмена и повтор: переключатель режима и положение детали — шаги истории.
TEST(AssemblyDocumentFlexible, HistoryUndoRedoOfModeAndPlacement) {
    const double phi0 = 105.0 * kPi / 180.0;
    Mechanism m;
    m.build(Mode::Embedded, phi0);
    AssemblyHistory history(std::move(m.doc));
    ASSERT_TRUE(history.setFlexible(m.sub, true).ok());
    EXPECT_TRUE(history.document().findOccurrence(m.sub)->flexible);
    const Transform before = history.document().worldPlacement({m.sub, m.rod}).value();
    ASSERT_TRUE(history.moveFlexibleComponent({m.sub, m.rod}, Transform::fromTranslation(Vec3(0, 0, 40)) * before).ok());
    EXPECT_NE(history.document().worldPlacement({m.sub, m.rod}).value().position, before.position);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().worldPlacement({m.sub, m.rod}).value().position, before.position);
    EXPECT_EQ(history.document().worldPlacement({m.sub, m.rod}).value().rotation.coeffs(), before.rotation.coeffs());
    ASSERT_TRUE(history.undo().ok());
    EXPECT_FALSE(history.document().findOccurrence(m.sub)->flexible);
    EXPECT_TRUE(history.document().findOccurrence(m.sub)->flexComponents.empty());
    ASSERT_TRUE(history.redo().ok());
    EXPECT_TRUE(history.document().findOccurrence(m.sub)->flexible);
    EXPECT_EQ(history.undoLabel(), "Flexible subassembly");
    // Положение детали жёсткой подсборки не правится по частям.
    ASSERT_TRUE(history.setFlexible(m.sub, false).ok());
    EXPECT_FALSE(history.moveFlexibleComponent({m.sub, m.rod}, before).ok());
}

// Ограничения режима: только верхний уровень и подсборки; жёсткое сопряжение и массив несовместимы.
TEST(AssemblyDocumentFlexible, ModeRestrictions) {
    Mechanism m;
    m.build(Mode::Embedded, 100.0 * kPi / 180.0);
    EXPECT_EQ(m.doc.setOccurrenceFlexible(m.lever, true).error().code, ErrorCode::InvalidInput);  // деталь
    EXPECT_EQ(m.doc.setOccurrenceFlexible(m.body, true).error().code, ErrorCode::InvalidInput);   // вложенное
    ASSERT_TRUE(m.doc.setOccurrenceFlexible(m.sub, true).ok());
    EXPECT_EQ(m.doc.addMate(MateSpec::rigid(m.sub, m.lever)).error().code, ErrorCode::InvalidInput);
    CircularPatternSpec spec;
    spec.seed = m.sub;
    spec.angleStep = 1.0;
    spec.count = 3;
    EXPECT_FALSE(m.doc.addCircularPattern(spec).ok());
    // Сопряжение в чужое определение и в деталь не пишется.
    EXPECT_FALSE(m.doc.addMate(MateSpec::concentric(m.ref({m.lever}, 0), m.ref({m.ground}, 0)), DefinitionId(1)).ok());
    // Удаление детали подсборки убирает её положение у вхождения и сопряжения определения.
    ASSERT_TRUE(m.doc.removeOccurrence(m.rod).ok());
    EXPECT_TRUE(m.doc.definition(m.subDef).mates.empty());
    for (const auto& [key, pose] : m.doc.findOccurrence(m.sub)->flexComponents) EXPECT_NE(key.back(), m.rod);
}

// Сопряжения определения подсборки несут поля уровня 2 (блокировка поворота): запись, чтение, решение.
TEST(AssemblyDocumentFlexible, DefinitionMateKeepsLevel2Fields) {
    Mechanism m;
    m.build(Mode::Embedded, 100.0 * kPi / 180.0);
    ASSERT_TRUE(m.doc.setOccurrenceFlexible(m.sub, true).ok());
    const auto& mates = m.doc.definition(m.subDef).mates;
    auto it = std::find_if(mates.begin(), mates.end(), [](const DocumentMate& x) { return x.spec.type == MateType::Concentric; });
    ASSERT_NE(it, mates.end());
    const MateId id = it->id;
    MateSpec spec = it->spec;
    spec.lockRotation = true;
    ASSERT_TRUE(m.doc.editMate(id, spec).ok());
    const auto& edited = m.doc.definition(m.subDef).mates;
    auto e = std::find_if(edited.begin(), edited.end(), [&](const DocumentMate& x) { return x.id == id; });
    ASSERT_NE(e, edited.end());
    EXPECT_TRUE(e->spec.lockRotation);
    EXPECT_TRUE(e->lockPhase.has_value());
    const std::string text = m.doc.toJson().value();
    EXPECT_NE(text.find("\"lockRotation\": true"), std::string::npos);
    auto loaded = AssemblyDocument::fromJson(text, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().document.toJson().value(), text);
    auto r = loaded.value().document.solve();
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().success);
}

// Разнесённый вид смещает вложенные вхождения: шток — на шаг вдоль оси, цилиндр остаётся.
TEST(AssemblyDocumentFlexible, ExplodedViewMovesNestedOccurrences) {
    const double phi0 = 100.0 * kPi / 180.0;
    for (bool flexible : {false, true}) {
        Mechanism m;
        m.build(Mode::Embedded, phi0);
        if (flexible) ASSERT_TRUE(m.doc.setOccurrenceFlexible(m.sub, true).ok());
        ExplodedView view;
        view.name = "Привод";
        ExplodeStep step;
        step.nested = {{m.sub, m.rod}};
        step.direction = Vec3(0, 0, 1);
        step.distance = 50.0;
        view.steps.push_back(step);
        ExplodeStep second;
        second.occurrences = {m.lever};
        second.direction = Vec3(1, 0, 0);
        second.distance = 30.0;
        view.steps.push_back(second);
        m.doc.addExplodedView(view);
        const auto base = m.doc.placedParts().value();
        for (double progress : {0.0, 0.5, 1.0, 2.0}) {
            auto nested = explodedNestedOffsets(m.doc, view, progress);
            ASSERT_TRUE(nested.ok());
            auto top = explodedPlacements(m.doc, view, progress);
            ASSERT_TRUE(top.ok());
            const auto moved = m.doc.placedParts(&top.value(), &nested.value()).value();
            ASSERT_EQ(moved.size(), base.size());
            for (std::size_t i = 0; i < base.size(); ++i) {
                Vec3 expected = base[i].world.position;
                if (base[i].path == OccurrencePath{m.sub, m.rod}) expected += Vec3(0, 0, 50.0 * std::clamp(progress, 0.0, 1.0));
                if (base[i].path == OccurrencePath{m.lever}) expected += Vec3(30.0 * std::clamp(progress - 1.0, 0.0, 1.0), 0, 0);
                EXPECT_NEAR((moved[i].world.position - expected).norm(), 0.0, 1e-12)
                    << base[i].pathName << " progress " << progress << " flexible " << flexible;
                EXPECT_NEAR((moved[i].world.rotation.coeffs() - base[i].world.rotation.coeffs()).norm(), 0.0, 1e-15);
            }
        }
        // Сохранение шага с вложенным вхождением.
        const std::string text = m.doc.toJson().value();
        auto loaded = AssemblyDocument::fromJson(text, {});
        ASSERT_TRUE(loaded.ok()) << loaded.error().message;
        ASSERT_EQ(loaded.value().document.explodedViews().size(), 1u);
        EXPECT_EQ(loaded.value().document.explodedViews()[0].steps[0].nested, step.nested);
        EXPECT_EQ(loaded.value().document.toJson().value(), text);
        // Шаг с несуществующим вложенным путём отклоняется.
        view.steps[0].nested = {{m.sub}};
        EXPECT_FALSE(explodedNestedOffsets(m.doc, view, 1.0).ok());
    }
}

// Перетаскивание детали гибкой подсборки идёт по сопряжениям всей системы.
TEST(AssemblyDocumentFlexible, DragRodOfFlexibleSubassembly) {
    const double phi0 = 120.0 * kPi / 180.0;
    Mechanism m;
    m.build(Mode::Embedded, phi0);
    ASSERT_TRUE(m.doc.setOccurrenceFlexible(m.sub, true).ok());
    ASSERT_TRUE(m.doc.setMateSuppressed(m.drive, true).ok());
    ASSERT_TRUE(m.doc.solve().ok());
    // Перетаскивание вхождения гибкой подсборки целиком — ошибка: тянут её детали.
    EXPECT_FALSE(m.doc.drag(m.sub, Vec3::Zero(), Vec3(10, 10, 0)).ok());
    const Vec3 hole = m.pose(m.rodPath).applyToPoint(Vec3(0, 0, kRodHole));
    const double phi = 140.0 * kPi / 180.0;
    const Vec3 target(kPinB + kLever * std::cos(phi), kLever * std::sin(phi), kPlaneZ);
    auto r = m.doc.dragComponent(m.rodPath, Vec3(0, 0, kRodHole), target);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const Vec3 after = m.pose(m.rodPath).applyToPoint(Vec3(0, 0, kRodHole));
    // Конец штока остаётся на окружности рычага вокруг пальца B (шарнир со штоком не рвётся).
    EXPECT_NEAR((after - Vec3(kPinB, 0, kPlaneZ)).head<2>().norm(), kLever, 1e-6);
    EXPECT_LT((after - target).norm(), (hole - target).norm());
}
