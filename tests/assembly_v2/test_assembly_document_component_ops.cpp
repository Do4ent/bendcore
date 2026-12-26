// Операции с компонентами (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 19): формирование и растворение
// подсборки сохраняют мировые положения (до 1e-9) и число степеней свободы; перенос между уровнями
// дерева; копирование с сопряжениями даёт то же число степеней свободы, что ручные сопряжения;
// поворот на 90° вокруг оси по тройке точек — аналитическая матрица; выравнивание без сопряжения.
// Эталоны — явные матрицы и числа, а не результат того же кода.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/assembly_v2/tolerance_chains.hpp>
#include <bendcore/assembly_v2/trace.hpp>

#include <nlohmann/json.hpp>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

constexpr double kTol = 1e-9;
constexpr double kHoleR = 5.0;
constexpr double kStemR = 4.0;

// Плита с тремя отверстиями вдоль X (шаг 60), верхняя грань z = 0; болты с головкой; гайки.
struct Fixture {
    TopoDS_Shape plateShape, boltShape, nutShape;
    AssemblyDocument doc{"Плита с болтами"};
    DefinitionId plateDef = 0, boltDef = 0, nutDef = 0;
    OccurrenceId plate = 0;

    Fixture() {
        TopoDS_Shape p = box(-30, -30, -10, 150, 60, 10);
        for (double x : {0.0, 60.0, 120.0}) p = cut(p, cylinder(x, 0, -11, kHoleR, 12));
        plateShape = p;
        boltShape = bolt(kStemR, 20, 8, 4);
        nutShape = bushing(8, kStemR, 5);
        plateDef = doc.addPart("Плита", {plateShape, nullptr}).value();
        boltDef = doc.addPart("Болт", {boltShape, nullptr}).value();
        nutDef = doc.addPart("Гайка", {nutShape, nullptr}).value();
        plate = doc.addOccurrence(plateDef, Transform::identity(), "Плита").value();
        EXPECT_TRUE(doc.setFixed(plate, true).ok());
    }

    OccurrenceId addBolt(double x, const std::string& name) {
        return doc.addOccurrence(boltDef, Transform::fromTranslation(Vec3(x, 0, 0)), name).value();
    }

    static GeometryRef ref(const OccurrencePath& path, std::uint32_t face) { return {path, ElementRef::face(face), EntityUse::Auto}; }

    // Болт в отверстии x: соосность стержня и отверстия, головка на верхней грани плиты.
    std::vector<MateId> mateBolt(const OccurrencePath& boltPath, double x, const OccurrencePath& platePath, AssemblyDocument& d,
                                 std::optional<DefinitionId> container = {}) {
        auto a = d.addMate(MateSpec::concentric(ref(boltPath, cylinderFace(boltShape, kStemR)),
                                                ref(platePath, cylinderFace(plateShape, kHoleR, x, 0))),
                           container);
        EXPECT_TRUE(a.ok()) << (a.ok() ? "" : a.error().message);
        auto b = d.addMate(MateSpec::coincident(ref(boltPath, horizontalFace(boltShape, 0, -1)),
                                                ref(platePath, horizontalFace(plateShape, 0, 1)), Alignment::AntiAligned),
                           container);
        EXPECT_TRUE(b.ok()) << (b.ok() ? "" : b.error().message);
        return {a.value(), b.value()};
    }

    int dof() {
        auto r = doc.solve();
        EXPECT_TRUE(r.ok());
        return r.ok() ? r.value().totalDof : -1;
    }
};

Transform world(const AssemblyDocument& d, const OccurrencePath& path) { return d.worldPlacement(path).value(); }

void expectSame(const Transform& got, const Transform& want, const std::string& what) {
    EXPECT_NEAR((got.position - want.position).norm(), 0.0, kTol) << what << " position";
    EXPECT_NEAR(got.rotation.angularDistance(want.rotation), 0.0, kTol) << what << " rotation";
}

}  // namespace

TEST(ComponentOps, FormAndDissolveKeepPositionsAndDof) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    const OccurrenceId b2 = f.addBolt(60, "Болт 2");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    f.mateBolt({b2}, 60, {f.plate}, f.doc);
    const int dof0 = f.dof();
    ASSERT_EQ(dof0, 2);  // у каждого болта свободно вращение вокруг оси
    const Transform p1 = world(f.doc, {b1}), p2 = world(f.doc, {b2}), pp = world(f.doc, {f.plate});

    // Плита и болт 1 образуют подсборку: сопряжения болта с плитой уходят внутрь, болт 2 — снаружи.
    auto formed = f.doc.formSubassembly({{{f.plate}, {b1}}, "Узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const FormSubassemblyReport& rep = formed.value();
    EXPECT_EQ(rep.internalMates.size(), 2u);
    EXPECT_EQ(rep.externalMates.size(), 2u);
    EXPECT_EQ(f.doc.mates().size(), 2u);
    const OccurrenceId node = rep.occurrence;
    expectSame(world(f.doc, {node, f.plate}), pp, "plate in node");
    expectSame(world(f.doc, {node, b1}), p1, "bolt1 in node");
    expectSame(world(f.doc, {b2}), p2, "bolt2");
    EXPECT_EQ(f.dof(), dof0);
    expectSame(world(f.doc, {node, f.plate}), pp, "plate after solve");
    expectSame(world(f.doc, {node, b1}), p1, "bolt1 after solve");
    expectSame(world(f.doc, {b2}), p2, "bolt2 after solve");
    // Внешние сопряжения идут через вхождение подсборки.
    for (MateId id : rep.externalMates) EXPECT_EQ(f.doc.findMate(id)->spec.a.path.size() + f.doc.findMate(id)->spec.b.path.size(), 3u);

    auto dissolved = f.doc.dissolveSubassembly({node});
    ASSERT_TRUE(dissolved.ok()) << dissolved.error().message;
    EXPECT_FALSE(dissolved.value().copied);
    EXPECT_EQ(f.doc.mates().size(), 4u);
    EXPECT_EQ(f.doc.findOccurrence(node), nullptr);
    expectSame(world(f.doc, {f.plate}), pp, "plate dissolved");
    expectSame(world(f.doc, {b1}), p1, "bolt1 dissolved");
    expectSame(world(f.doc, {b2}), p2, "bolt2 dissolved");
    EXPECT_EQ(f.dof(), dof0);
    for (const DocumentMate& m : f.doc.mates()) {
        EXPECT_EQ(m.spec.a.path.size(), 1u);
        EXPECT_EQ(m.spec.b.path.size(), 1u);
        EXPECT_TRUE(f.doc.worldEntity(m.spec.a).ok());
    }
    EXPECT_TRUE(f.doc.findOccurrence(f.plate)->fixed);
}

TEST(ComponentOps, FormRigidSubassemblyAndRejectedSelections) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    const OccurrenceId b2 = f.addBolt(60, "Болт 2");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    f.mateBolt({b2}, 60, {f.plate}, f.doc);
    EXPECT_EQ(f.doc.formSubassembly({{}, "", true}).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(f.doc.formSubassembly({{{b1}, {b1}}, "", true}).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(f.doc.formSubassembly({{{999}}, "", true}).error().code, ErrorCode::InvalidInput);
    const std::size_t occurrences = f.doc.topLevel().size();
    // Закреплённая плита в жёсткой подсборке теряла бы закрепление: отказ с откатом.
    EXPECT_EQ(f.doc.formSubassembly({{{f.plate}, {b1}}, "", false}).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(f.doc.topLevel().size(), occurrences);
    // Жёсткая подсборка из болтов: положения те же, сопряжения с плитой идут через вхождение.
    auto formed = f.doc.formSubassembly({{{b1}, {b2}}, "Жёсткий узел", false});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    EXPECT_FALSE(formed.value().flexible);
    EXPECT_EQ(f.doc.topLevel().size(), occurrences - 1);
    expectSame(world(f.doc, {formed.value().occurrence, b2}), Transform::fromTranslation(Vec3(60, 0, 0)), "bolt2");
    EXPECT_EQ(f.doc.definition(formed.value().definition).mates.size(), 0u);
    EXPECT_EQ(f.doc.definition(formed.value().definition).occurrences.size(), 2u);
    EXPECT_EQ(formed.value().externalMates.size(), 4u);
}

TEST(ComponentOps, MoveBetweenLevelsKeepsWorldAndMateGeometry) {
    Fixture f;
    const OccurrenceId b2 = f.addBolt(60, "Болт 2");
    f.mateBolt({b2}, 60, {f.plate}, f.doc);
    // Подсборка, повёрнутая на 90° вокруг Z и смещённая.
    const Transform at = Transform::fromAxisAngle(Vec3::UnitZ(), kPi / 2, Vec3(11, -7, 3));
    DefinitionId sub = f.doc.addSubassembly("Корпус").value();
    OccurrenceId node = f.doc.addOccurrence(sub, at, "Корпус").value();
    const Transform before = world(f.doc, {b2});
    std::vector<Entity> entities;
    for (const DocumentMate& m : f.doc.mates()) entities.push_back(f.doc.worldEntity(m.spec.a).value());

    auto moved = f.doc.moveOccurrenceTo({b2}, {node});
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    EXPECT_EQ(moved.value().path, (OccurrencePath{node, b2}));
    EXPECT_EQ(moved.value().rewritten.size(), 2u);
    expectSame(world(f.doc, {node, b2}), before, "bolt in node");
    // Аналитическая проверка локального положения: at⁻¹ · before.
    expectSame(f.doc.findOccurrence(b2)->placement, at.inverse() * before, "local placement");
    std::size_t k = 0;
    for (const DocumentMate& m : f.doc.mates()) {
        const Entity e = f.doc.worldEntity(m.spec.a).value();
        EXPECT_NEAR((e.point - entities[k].point).norm(), 0.0, kTol);
        EXPECT_NEAR((e.direction - entities[k].direction).norm(), 0.0, kTol);
        ++k;
    }
    // Обратно на верхний уровень.
    auto back = f.doc.moveOccurrenceTo({node, b2}, {});
    ASSERT_TRUE(back.ok()) << back.error().message;
    expectSame(f.doc.findOccurrence(b2)->placement, before, "back placement");
    for (const DocumentMate& m : f.doc.mates()) EXPECT_EQ(m.spec.a.path.size(), 1u);
    // Недопустимое: в себя, в то же место, цикл подсборок.
    EXPECT_FALSE(f.doc.moveOccurrenceTo({b2}, {b2}).ok());
    EXPECT_FALSE(f.doc.moveOccurrenceTo({b2}, {}).ok());
    DefinitionId inner = f.doc.addSubassembly("Внутренний").value();
    OccurrenceId innerOcc = f.doc.addOccurrence(inner, Transform::identity(), "Внутренний", sub).value();
    EXPECT_FALSE(f.doc.moveOccurrenceTo({node}, {node, innerOcc}).ok());
    expectSame(f.doc.findOccurrence(b2)->placement, before, "rollback of the refused moves");
}

TEST(ComponentOps, MoveOutOfFlexibleSubassemblyKeepsFlexiblePoses) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    const OccurrenceId b2 = f.addBolt(60, "Болт 2");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    f.mateBolt({b2}, 60, {f.plate}, f.doc);
    // Болт 2 повёрнут вокруг своей оси: сопряжения это допускают.
    ASSERT_TRUE(f.doc.setPlacement(b2, Transform::fromAxisAngle(Vec3::UnitZ(), 0.7, Vec3(60, 0, 0))).ok());
    auto formed = f.doc.formSubassembly({{{b1}, {b2}}, "Болты", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const Transform want = Transform::fromAxisAngle(Vec3::UnitZ(), 0.7, Vec3(60, 0, 0));
    expectSame(world(f.doc, {formed.value().occurrence, b2}), want, "bolt2 in flexible node");
    auto out = f.doc.moveOccurrenceTo({formed.value().occurrence, b2}, {});
    ASSERT_TRUE(out.ok()) << out.error().message;
    expectSame(world(f.doc, {b2}), want, "bolt2 out");
    EXPECT_EQ(f.dof(), 2);
}

TEST(ComponentOps, CopyWithMatesGivesTheDofOfManualMates) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    EXPECT_EQ(f.dof(), 1);

    CopyComponentsSpec spec;
    spec.components = {{b1}};
    spec.step = Transform::fromTranslation(Vec3(60, 0, 0));
    spec.count = 2;
    auto copied = f.doc.copyComponents(spec);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    ASSERT_EQ(copied.value().copies.size(), 2u);
    EXPECT_TRUE(copied.value().mates.empty());
    ASSERT_EQ(copied.value().pending.size(), 4u);  // по два сопряжения с плитой у каждой копии
    expectSame(world(f.doc, {copied.value().copies[0][0]}), Transform::fromTranslation(Vec3(60, 0, 0)), "copy 1");
    expectSame(world(f.doc, {copied.value().copies[1][0]}), Transform::fromTranslation(Vec3(120, 0, 0)), "copy 2");
    // Шаги выбора ссылок: свободная сторона — плита; новые ссылки — отверстие своей копии.
    for (PendingMate& p : copied.value().pending) {
        ASSERT_EQ(p.freeSides.size(), 1u);
        const std::size_t k = p.freeSides[0];
        EXPECT_EQ(p.spec.side(k).path, (OccurrencePath{f.plate}));
        if (p.spec.type == MateType::Concentric)
            p.spec.side(k).element = ElementRef::face(cylinderFace(f.plateShape, kHoleR, 60.0 * p.copy, 0));
        ASSERT_TRUE(f.doc.addMate(p.spec).ok());
    }
    const int copyDof = f.dof();

    // Ручные сопряжения тех же трёх болтов в независимо построенном документе.
    Fixture manual;
    for (double x : {0.0, 60.0, 120.0}) {
        const OccurrenceId b = manual.addBolt(x, "Болт");
        manual.mateBolt({b}, x, {manual.plate}, manual.doc);
    }
    EXPECT_EQ(copyDof, manual.dof());
    EXPECT_EQ(copyDof, 3);
    EXPECT_EQ(f.doc.mates().size(), manual.doc.mates().size());
}

TEST(ComponentOps, CopyKeepsInternalMatesAndExternalReferencesOnRequest) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    const OccurrenceId nut = f.doc.addOccurrence(f.nutDef, Transform::fromTranslation(Vec3(0, 0, -12)), "Гайка").value();
    ASSERT_TRUE(f.doc.addMate(MateSpec::concentric(Fixture::ref({nut}, cylinderFace(f.nutShape, kStemR)),
                                                    Fixture::ref({b1}, cylinderFace(f.boltShape, kStemR))))
                    .ok());
    EXPECT_EQ(f.dof(), 3);  // болт: 1; гайка на болте: вращение и сдвиг по оси + вращение болта

    CopyComponentsSpec spec;
    spec.components = {{b1}, {nut}};
    spec.step = Transform::fromTranslation(Vec3(60, 0, 0));
    auto copied = f.doc.copyComponents(spec);
    ASSERT_TRUE(copied.ok()) << copied.error().message;
    EXPECT_EQ(copied.value().mates.size(), 1u);  // соосность гайки и болта — между выбранными
    EXPECT_EQ(copied.value().pending.size(), 2u);
    const OccurrenceId nb = copied.value().copies[0][0], nn = copied.value().copies[0][1];
    const DocumentMate* inner = f.doc.findMate(copied.value().mates[0]);
    ASSERT_NE(inner, nullptr);
    EXPECT_EQ(inner->spec.a.path, (OccurrencePath{nn}));
    EXPECT_EQ(inner->spec.b.path, (OccurrencePath{nb}));
    EXPECT_EQ(f.doc.definition(f.nutDef).kind, DefinitionKind::Part);

    // Те же внешние ссылки: копия сопрягается с теми же элементами плиты.
    spec.keepExternalReferences = true;
    spec.components = {{b1}};
    spec.step = Transform::identity();
    auto again = f.doc.copyComponents(spec);
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_TRUE(again.value().pending.empty());
    EXPECT_EQ(again.value().mates.size(), 3u);  // два сопряжения с плитой и соосность с гайкой
}

TEST(ComponentOps, CopyRejectsPatternInstancesAndReadOnlyParents) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    LinearPatternSpec lin;
    lin.seed = b1;
    lin.direction = Vec3::UnitX();
    lin.spacing = 60;
    lin.count = 3;
    auto pattern = f.doc.addLinearPattern(lin);
    ASSERT_TRUE(pattern.ok()) << pattern.error().message;
    const OccurrenceId instance = f.doc.patterns()[0].instances[0];
    CopyComponentsSpec spec;
    spec.components = {{instance}};
    EXPECT_EQ(f.doc.copyComponents(spec).error().code, ErrorCode::InvalidInput);
    spec.components = {{b1}};
    spec.count = 0;
    EXPECT_EQ(f.doc.copyComponents(spec).error().code, ErrorCode::InvalidInput);
    // Размножаемый компонент нельзя вынести из верхнего уровня, не разбив массив.
    DefinitionId sub = f.doc.addSubassembly("Узел").value();
    OccurrenceId node = f.doc.addOccurrence(sub, Transform::identity(), "Узел").value();
    EXPECT_FALSE(f.doc.moveOccurrenceTo({b1}, {node}).ok());
}

TEST(ComponentOps, RotationAboutPointTripleIsTheAnalyticMatrix) {
    // Тройка (0,0,0), (1,0,0), (0,1,0): ось через (1,0,0), направление (p1−p2)×(p3−p2) = (0,0,−1).
    auto axis = axisFromPointTriple(Vec3(0, 0, 0), Vec3(1, 0, 0), Vec3(0, 1, 0));
    ASSERT_TRUE(axis.ok());
    EXPECT_NEAR((axis.value().direction - Vec3(0, 0, -1)).norm(), 0.0, kTol);
    EXPECT_NEAR((axis.value().point - Vec3(1, 0, 0)).norm(), 0.0, kTol);
    const Transform r = rotationAboutAxis(axis.value(), kPi / 2);
    // Поворот на +90° вокруг −Z есть поворот на −90° вокруг Z: (x, y) → (y, −x), центр (1, 0).
    Mat3 want;
    want << 0, 1, 0, -1, 0, 0, 0, 0, 1;
    EXPECT_NEAR((r.rotationMatrix() - want).norm(), 0.0, kTol);
    EXPECT_NEAR((r.position - Vec3(1, 1, 0)).norm(), 0.0, kTol);
    EXPECT_NEAR((r.applyToPoint(Vec3(2, 0, 0)) - Vec3(1, -1, 0)).norm(), 0.0, kTol);
    EXPECT_NEAR((r.applyToPoint(Vec3(1, 0, 5)) - Vec3(1, 0, 5)).norm(), 0.0, kTol);  // точки оси неподвижны

    EXPECT_EQ(axisFromPointTriple(Vec3(0, 0, 0), Vec3(1, 0, 0), Vec3(2, 0, 0)).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(axisFromPointTriple(Vec3(1, 1, 1), Vec3(1, 1, 1), Vec3(2, 0, 0)).error().code, ErrorCode::InvalidInput);

    // Применение к компоненту: матрица положения — произведение явной матрицы поворота и прежней.
    Fixture f;
    const OccurrenceId b = f.addBolt(0, "Болт");
    ASSERT_TRUE(f.doc.setPlacement(b, Transform::fromTranslation(Vec3(2, 0, 0))).ok());
    ASSERT_TRUE(f.doc.transformComponents({{b}}, r).ok());
    const Transform got = f.doc.findOccurrence(b)->placement;
    EXPECT_NEAR((got.position - Vec3(1, -1, 0)).norm(), 0.0, kTol);
    EXPECT_NEAR((got.rotationMatrix() - want).norm(), 0.0, kTol);
}

TEST(ComponentOps, TripleAlignmentAndSnapping) {
    const std::array<Vec3, 3> from{Vec3(0, 0, 0), Vec3(1, 0, 0), Vec3(0, 1, 0)};
    const std::array<Vec3, 3> to{Vec3(5, 5, 5), Vec3(5, 6, 5), Vec3(4, 5, 5)};
    auto t = tripleAlignment(from, to);
    ASSERT_TRUE(t.ok()) << t.error().message;
    // Тройка to получена поворотом на 90° вокруг Z и переносом (5, 5, 5).
    EXPECT_NEAR((t.value().applyToPoint(Vec3(1, 0, 0)) - Vec3(5, 6, 5)).norm(), 0.0, kTol);
    EXPECT_NEAR((t.value().applyToPoint(Vec3(0, 1, 0)) - Vec3(4, 5, 5)).norm(), 0.0, kTol);
    EXPECT_NEAR((t.value().applyToPoint(Vec3(0, 0, 1)) - Vec3(5, 5, 6)).norm(), 0.0, kTol);
    EXPECT_EQ(tripleAlignment(from, {Vec3(0, 0, 0), Vec3(2, 0, 0), Vec3(0, 1, 0)}).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(tripleAlignment({Vec3(0, 0, 0), Vec3(1, 0, 0), Vec3(2, 0, 0)}, to).error().code, ErrorCode::InvalidInput);

    EXPECT_NEAR(snapToStep(37.4, 5.0), 35.0, kTol);
    EXPECT_NEAR(snapToStep(-2.6, 5.0), -5.0, kTol);
    EXPECT_NEAR(snapToStep(1.234, 0.0), 1.234, kTol);
    ASSERT_TRUE(snapToCoordinateAxis(Vec3(10, 0.2, -0.1), 0.05).has_value());
    EXPECT_NEAR((*snapToCoordinateAxis(Vec3(10, 0.2, -0.1), 0.05) - Vec3(10, 0, 0)).norm(), 0.0, kTol);
    EXPECT_FALSE(snapToCoordinateAxis(Vec3(1, 1, 0), 0.05).has_value());
    EXPECT_NEAR((translationAlongAxis(Vec3(0, 3, 0), 7).position - Vec3(0, 7, 0)).norm(), 0.0, kTol);
}

TEST(ComponentOps, FreeMoveOfFlexibleComponentAndRigidRefusal) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    const OccurrenceId b2 = f.addBolt(60, "Болт 2");
    auto formed = f.doc.formSubassembly({{{b1}, {b2}}, "Болты", true});
    ASSERT_TRUE(formed.ok());
    const OccurrenceId node = formed.value().occurrence;
    const Transform delta = Transform::fromAxisAngle(Vec3::UnitZ(), kPi / 2, Vec3(0, 0, 0));
    ASSERT_TRUE(f.doc.transformComponents({{node, b2}}, delta).ok());
    expectSame(world(f.doc, {node, b2}), delta * Transform::fromTranslation(Vec3(60, 0, 0)), "b2");
    expectSame(world(f.doc, {node, b1}), Transform::identity(), "b1 untouched");
    ASSERT_TRUE(f.doc.setOccurrenceFlexible(node, false).ok());
    EXPECT_EQ(f.doc.transformComponents({{node, b2}}, delta).error().code, ErrorCode::InvalidInput);
    EXPECT_EQ(f.doc.transformComponents({}, delta).error().code, ErrorCode::InvalidInput);
}

TEST(ComponentOps, AlignWithoutMates) {
    Fixture f;
    const OccurrenceId b = f.doc.addOccurrence(f.boltDef, Transform::fromTranslation(Vec3(200, 80, 50)), "Болт").value();
    const std::size_t mates = f.doc.mates().size();
    auto placement = f.doc.alignComponent(
        b, {MateSpec::concentric(Fixture::ref({b}, cylinderFace(f.boltShape, kStemR)),
                                 Fixture::ref({f.plate}, cylinderFace(f.plateShape, kHoleR, 60, 0))),
            MateSpec::coincident(Fixture::ref({b}, horizontalFace(f.boltShape, 0, -1)),
                                 Fixture::ref({f.plate}, horizontalFace(f.plateShape, 0, 1)), Alignment::AntiAligned)});
    ASSERT_TRUE(placement.ok()) << placement.error().message;
    EXPECT_EQ(f.doc.mates().size(), mates);  // сопряжения не добавлены
    EXPECT_NEAR((placement.value().position - Vec3(60, 0, 0)).norm(), 0.0, 1e-6);
    EXPECT_NEAR((placement.value().applyToDirection(Vec3::UnitZ()) - Vec3::UnitZ()).norm(), 0.0, 1e-6);
    EXPECT_EQ(f.doc.alignComponent(b, {}).error().code, ErrorCode::InvalidInput);
}

TEST(ComponentOps, HistoryStepsUndoAndRedo) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    AssemblyHistory history(std::move(f.doc));
    const Transform before = world(history.document(), {b1});
    auto formed = history.formSubassembly({{{f.plate}, {b1}}, "Узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    EXPECT_EQ(history.document().topLevel().size(), 1u);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().topLevel().size(), 2u);
    expectSame(world(history.document(), {b1}), before, "after undo");
    EXPECT_EQ(history.document().mates().size(), 2u);
    ASSERT_TRUE(history.redo().ok());
    EXPECT_EQ(history.document().topLevel().size(), 1u);
    const OccurrenceId node = formed.value().occurrence;
    ASSERT_TRUE(history.dissolveSubassembly({node}).ok());
    EXPECT_EQ(history.document().topLevel().size(), 2u);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().topLevel().size(), 1u);
    CopyComponentsSpec spec;
    spec.components = {{node, b1}};
    ASSERT_TRUE(history.copyComponents(spec).ok());
    ASSERT_TRUE(history.undo().ok());
}

TEST(ComponentOps, DissolveSharedSubassemblyCopiesComponents) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    auto formed = f.doc.formSubassembly({{{b1}}, "Болт-узел", false});
    ASSERT_TRUE(formed.ok());
    // Второе вхождение той же подсборки: растворение первого не затрагивает второе.
    auto second = f.doc.addOccurrence(formed.value().definition, Transform::fromTranslation(Vec3(60, 0, 0)), "Второй");
    ASSERT_TRUE(second.ok());
    const Transform secondBolt = world(f.doc, {second.value(), b1});
    auto dissolved = f.doc.dissolveSubassembly({formed.value().occurrence});
    ASSERT_TRUE(dissolved.ok()) << dissolved.error().message;
    EXPECT_TRUE(dissolved.value().copied);
    ASSERT_EQ(dissolved.value().occurrences.size(), 1u);
    EXPECT_NE(dissolved.value().occurrences[0], b1);  // копия с новым ID
    expectSame(world(f.doc, {dissolved.value().occurrences[0]}), Transform::identity(), "copied bolt");
    expectSame(world(f.doc, {second.value(), b1}), secondBolt, "second occurrence");
    EXPECT_EQ(f.doc.definition(formed.value().definition).occurrences.size(), 1u);
}

TEST(ComponentOps, ReferencesOfSensorsViewsAndFileSurviveRestructuring) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    const OccurrenceId b2 = f.addBolt(60, "Болт 2");
    f.mateBolt({b1}, 0, {f.plate}, f.doc);
    f.mateBolt({b2}, 60, {f.plate}, f.doc);
    AssemblySensor sensor;
    sensor.kind = SensorKind::Mass;
    sensor.condition = SensorCondition::Greater;
    sensor.threshold = 1.0;
    sensor.a = {{b1}};
    ASSERT_TRUE(f.doc.addSensor(sensor).ok());
    ExplodedView view;
    view.name = "Разнос";
    ExplodeStep step;
    step.occurrences = {b1, b2};
    step.direction = Vec3::UnitZ();
    step.distance = 20;
    view.steps.push_back(step);
    f.doc.addExplodedView(view);
    auto m = f.doc.addMeasurement(bendcore::modeling::MeasurementType::Distance,
                                  Fixture::ref({b1}, horizontalFace(f.boltShape, 0, -1)),
                                  Fixture::ref({f.plate}, horizontalFace(f.plateShape, 0, 1)));
    ASSERT_TRUE(m.ok()) << m.error().message;

    auto formed = f.doc.formSubassembly({{{b1}}, "Болт-узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const OccurrenceId node = formed.value().occurrence;
    EXPECT_EQ(f.doc.sensors()[0].a[0], (OccurrencePath{node, b1}));
    ASSERT_EQ(f.doc.explodedViews()[0].steps[0].occurrences.size(), 1u);
    EXPECT_EQ(f.doc.explodedViews()[0].steps[0].occurrences[0], b2);
    ASSERT_EQ(f.doc.explodedViews()[0].steps[0].nested.size(), 1u);
    EXPECT_EQ(f.doc.explodedViews()[0].steps[0].nested[0], (OccurrencePath{node, b1}));
    EXPECT_EQ(f.doc.measurements()[0].saved.a.path, (OccurrencePath{node, b1}));
    EXPECT_FALSE(f.doc.measurements()[0].dangling);

    // Файл: подсборка с гибким вхождением и сопряжениями сохраняется и читается без потерь.
    auto text = f.doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument& back = loaded.value().document;
    EXPECT_TRUE(back.findOccurrence(node)->flexible);
    expectSame(world(back, {node, b1}), world(f.doc, {node, b1}), "bolt1 after reload");
    EXPECT_EQ(back.mates().size(), f.doc.mates().size());
    EXPECT_EQ(back.definition(formed.value().definition).mates.size(), 0u);
    EXPECT_EQ(back.solve().value().totalDof, 2);

    ASSERT_TRUE(f.doc.dissolveSubassembly({node}).ok());
    EXPECT_EQ(f.doc.sensors()[0].a[0], (OccurrencePath{b1}));
    EXPECT_EQ(f.doc.explodedViews()[0].steps[0].occurrences.size(), 2u);
    EXPECT_TRUE(f.doc.explodedViews()[0].steps[0].nested.empty());
    EXPECT_EQ(f.doc.measurements()[0].saved.a.path, (OccurrencePath{b1}));
}

// ---------------------------------------------------------------- dissolving leaves no empty definition

TEST(ComponentOps, DissolveRemovesTheDefinitionLeftWithoutOccurrences) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    auto formed = f.doc.formSubassembly({{{b1}}, "Болт-узел", false});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const std::size_t before = f.doc.liveDefinitionCount();
    AssemblyHistory history(std::move(f.doc));
    ASSERT_TRUE(history.dissolveSubassembly({formed.value().occurrence}).ok());
    EXPECT_EQ(history.document().liveDefinitionCount(), before - 1);
    EXPECT_FALSE(history.document().hasDefinition(formed.value().definition));
    auto text = history.document().toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().document.liveDefinitionCount(), before - 1);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().liveDefinitionCount(), before);
    EXPECT_TRUE(history.document().hasDefinition(formed.value().definition));
}

TEST(ComponentOps, DissolveSharedSubassemblyKeepsTheDefinitionCount) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "Болт 1");
    auto formed = f.doc.formSubassembly({{{b1}}, "Болт-узел", false});
    ASSERT_TRUE(formed.ok());
    ASSERT_TRUE(f.doc.addOccurrence(formed.value().definition, Transform::fromTranslation(Vec3(60, 0, 0)), "Второй").ok());
    const std::size_t before = f.doc.liveDefinitionCount();
    ASSERT_TRUE(f.doc.dissolveSubassembly({formed.value().occurrence}).ok());
    // The original stays for the second occurrence; the copy made for dissolving is removed.
    EXPECT_EQ(f.doc.liveDefinitionCount(), before);
    EXPECT_TRUE(f.doc.hasDefinition(formed.value().definition));
}

// ---------------------------------------------------------------- positions of inactive configurations

namespace {

// Rows "01" and "02" without columns; the free bolt stands at x = 0 (base), 50 ("01"), 120 ("02").
struct ConfiguredBolt {
    Fixture f;
    OccurrenceId bolt = 0;

    ConfiguredBolt() {
        bolt = f.addBolt(0, "Болт");
        AssemblyConfigurationTable t;
        t.rows = {{"01", "", {}}, {"02", "", {}}};
        EXPECT_TRUE(f.doc.setConfigurationTable(t).ok());
        at("01", 50);
        at("02", 120);
        activate("");
    }
    void activate(const std::string& name) {
        auto r = f.doc.activateConfiguration(name);
        ASSERT_TRUE(r.ok()) << r.error().message;
    }
    void at(const std::string& name, double x) {
        activate(name);
        EXPECT_TRUE(f.doc.setPlacement(bolt, Transform::fromTranslation(Vec3(x, 0, 0))).ok());
    }
};

double boltX(AssemblyDocument& d, const OccurrencePath& path, const std::string& configuration) {
    auto r = d.activateConfiguration(configuration);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return world(d, path).position.x();
}

void expectPositions(AssemblyDocument& d, const OccurrencePath& path, const std::string& what) {
    EXPECT_NEAR(boltX(d, path, "01"), 50.0, kTol) << what;
    EXPECT_NEAR(boltX(d, path, "02"), 120.0, kTol) << what;
    EXPECT_NEAR(boltX(d, path, ""), 0.0, kTol) << what;
}

}  // namespace

TEST(ComponentOps, InactiveConfigurationPositionsSurviveAFlexibleMoveAndDissolve) {
    ConfiguredBolt c;
    expectPositions(c.f.doc, {c.bolt}, "before");
    auto formed = c.f.doc.formSubassembly({{{c.bolt}}, "Узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    EXPECT_TRUE(formed.value().lostConfigurations.empty());
    const OccurrenceId node = formed.value().occurrence;
    expectPositions(c.f.doc, {node, c.bolt}, "in the flexible subassembly");
    auto text = c.f.doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    expectPositions(loaded.value().document, {node, c.bolt}, "reloaded");
    ASSERT_TRUE(c.f.doc.dissolveSubassembly({node}).ok());
    expectPositions(c.f.doc, {c.bolt}, "dissolved");
}

TEST(ComponentOps, InactiveConfigurationPositionsOfASharedFlexibleSubassemblyAreCopied) {
    ConfiguredBolt c;
    auto formed = c.f.doc.formSubassembly({{{c.bolt}}, "Узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    ASSERT_TRUE(c.f.doc.addOccurrence(formed.value().definition, Transform::fromTranslation(Vec3(0, 200, 0)), "Второй").ok());
    auto dissolved = c.f.doc.dissolveSubassembly({formed.value().occurrence});
    ASSERT_TRUE(dissolved.ok()) << dissolved.error().message;
    ASSERT_EQ(dissolved.value().occurrences.size(), 1u);
    expectPositions(c.f.doc, {dissolved.value().occurrences[0]}, "copy");
}

TEST(ComponentOps, MoveIntoARigidSubassemblyNamesTheConfigurationsItCannotKeep) {
    ConfiguredBolt c;
    const OccurrenceId other = c.f.addBolt(200, "Другой");
    auto formed = c.f.doc.formSubassembly({{{other}}, "Жёсткий", false});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    auto moved = c.f.doc.moveOccurrenceTo({c.bolt}, {formed.value().occurrence});
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    EXPECT_EQ(moved.value().lostConfigurations, (std::vector<std::string>{"01", "02"}));
}

TEST(ComponentOps, PlacementAndFixedColumnsOfAMovedComponentBecomePositions) {
    Fixture f;
    const OccurrenceId bolt = f.addBolt(0, "Болт");
    AssemblyConfigurationTable t;
    t.columns = {{AssemblyColumnKind::Placement, bolt}, {AssemblyColumnKind::Fixed, bolt}};
    t.rows = {{"01", "", {"50 0 0 0 0 0", "1"}}, {"02", "", {"120 0 0 0 0 0", "0"}}};
    ASSERT_TRUE(f.doc.setConfigurationTable(t).ok());
    auto formed = f.doc.formSubassembly({{{bolt}}, "Узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const OccurrenceId node = formed.value().occurrence;
    EXPECT_TRUE(f.doc.configurationTable().columns.empty());
    auto text = f.doc.toJson();
    ASSERT_TRUE(text.ok()) << text.error().message;
    auto loaded = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument& back = loaded.value().document;
    expectPositions(back, {node, bolt}, "reloaded");
    const auto fixedIn = [&](const std::string& name) {
        EXPECT_TRUE(back.activateConfiguration(name).ok());
        const auto& poses = back.findOccurrence(node)->flexComponents;
        auto it = poses.find({bolt});
        return it != poses.end() && it->second.fixed;
    };
    EXPECT_TRUE(fixedIn("01"));
    EXPECT_FALSE(fixedIn("02"));
    EXPECT_FALSE(fixedIn(""));
}

// ---------------------------------------------------------------- assembly features and hole series

TEST(ComponentOps, AssemblyFeatureTargetsFollowAMovedComponent) {
    Fixture f;
    AssemblyFeature cutFeature;
    cutFeature.kind = AssemblyFeatureKind::Cut;
    cutFeature.targets = {{f.plate}};
    cutFeature.placement.origin = Vec3(30, 0, 0);
    cutFeature.width = 8;
    cutFeature.height = 8;
    auto id = f.doc.addAssemblyFeature(cutFeature);
    ASSERT_TRUE(id.ok()) << id.error().message;
    ASSERT_EQ(f.doc.assemblyFeatureStatus().value()[0].machined, 1);
    auto formed = f.doc.formSubassembly({{{f.plate}}, "Узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const OccurrenceId node = formed.value().occurrence;
    EXPECT_EQ(f.doc.assemblyFeatures()[0].targets, (std::vector<OccurrencePath>{{node, f.plate}}));
    EXPECT_EQ(f.doc.assemblyFeatureStatus().value()[0].machined, 1);
    ASSERT_TRUE(f.doc.dissolveSubassembly({node}).ok());
    EXPECT_EQ(f.doc.assemblyFeatures()[0].targets, (std::vector<OccurrencePath>{{f.plate}}));
    EXPECT_EQ(f.doc.assemblyFeatureStatus().value()[0].machined, 1);
}

namespace {

// A pipeline and a harness record whose ports and support points name the component `path`.
void addRoutes(AssemblyDocument& d, OccurrenceId anchor, const OccurrencePath& path) {
    const nlohmann::json port = {{"component", path}, {"face", 0}};
    ASSERT_TRUE(d.setPipeRoute({0, "Труба", anchor, nlohmann::json{{"from", port}}.dump()}).ok());
    ASSERT_TRUE(d.setHarness({0, "Жгут", anchor, nlohmann::json{{"nodes", {{{"name", "n"}, {"at", port}}}}}.dump()}).ok());
}

std::vector<OccurrencePath> routePaths(const AssemblyDocument& d) {
    return {nlohmann::json::parse(d.pipeRoutes().at(0).params).at("from").at("component").get<OccurrencePath>(),
            nlohmann::json::parse(d.harnesses().at(0).params).at("nodes").at(0).at("at").at("component").get<OccurrencePath>()};
}

}  // namespace

TEST(ComponentOps, RouteAndHarnessReferencesFollowTheMovedComponent) {
    Fixture f;
    const OccurrenceId b = f.addBolt(60.0, "Болт 1");
    addRoutes(f.doc, f.plate, {b});
    const auto before = trace::resolvePort(f.doc, {std::nullopt, std::nullopt, {b}, horizontalFace(f.boltShape, 0, -1), ""});
    ASSERT_TRUE(before.ok()) << before.error().message;
    auto formed = f.doc.formSubassembly({{{b}}, "Узел", false});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const OccurrencePath nested{formed.value().occurrence, b};
    for (const OccurrencePath& p : routePaths(f.doc)) EXPECT_EQ(p, nested);
    const auto after = trace::resolvePort(f.doc, {std::nullopt, std::nullopt, nested, horizontalFace(f.boltShape, 0, -1), ""});
    ASSERT_TRUE(after.ok()) << after.error().message;
    EXPECT_NEAR((after.value().first - before.value().first).norm(), 0.0, kTol);
    // A path that was not rewritten (an old file) is refused with a message, not resolved silently.
    const auto stale = trace::resolvePort(f.doc, {std::nullopt, std::nullopt, {b}, horizontalFace(f.boltShape, 0, -1), ""});
    ASSERT_FALSE(stale.ok());
    EXPECT_NE(stale.error().message.find("another level"), std::string::npos) << stale.error().message;
    ASSERT_TRUE(f.doc.dissolveSubassembly({formed.value().occurrence}).ok());
    for (const OccurrencePath& p : routePaths(f.doc)) EXPECT_EQ(p, OccurrencePath{b});
}

TEST(ComponentOps, DissolvingASharedSubassemblyRebindsTheReferencesToTheCopies) {
    Fixture f;
    const OccurrenceId b = f.addBolt(60.0, "Болт 1");
    auto formed = f.doc.formSubassembly({{{b}}, "Узел", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    const OccurrenceId first = formed.value().occurrence;
    ASSERT_TRUE(f.doc.addOccurrence(formed.value().definition, Transform::fromTranslation(Vec3(0, 100, 0)), "Узел 2").ok());
    addRoutes(f.doc, f.plate, {first, b});
    f.mateBolt({first, b}, 60.0, {f.plate}, f.doc);
    const Transform want = world(f.doc, {first, b});
    auto dissolved = f.doc.dissolveSubassembly({first});
    ASSERT_TRUE(dissolved.ok()) << dissolved.error().message;
    ASSERT_TRUE(dissolved.value().copied);
    ASSERT_EQ(dissolved.value().occurrences.size(), 1u);
    const OccurrencePath copy{dissolved.value().occurrences.front()};
    for (const OccurrencePath& p : routePaths(f.doc)) EXPECT_EQ(p, copy);
    for (const DocumentMate& m : f.doc.mates()) EXPECT_EQ(m.spec.a.path, copy) << "mate " << m.id;
    expectSame(world(f.doc, copy), want, "copy");
}

TEST(ComponentOps, AConnectorOfTheWiringStaysAtTheTopLevel) {
    Fixture f;
    const OccurrenceId b = f.addBolt(60.0, "Разъём");
    ASSERT_TRUE(f.doc.setConnector({0, "X1", "xlr3", b}).ok());
    auto formed = f.doc.formSubassembly({{{b}}, "Узел", false});
    ASSERT_FALSE(formed.ok());
    EXPECT_NE(formed.error().message.find("connector"), std::string::npos) << formed.error().message;
    EXPECT_EQ(f.doc.connectors().size(), 1u);
}

// F10: dimension chains are stored paths of the document: a chain of three bolts counts the same before and after
// the middle bolt is moved into a subassembly (turned and shifted) and after the subassembly is dissolved.
TEST(ComponentOps, DimensionChainFollowsTheMovedComponent) {
    Fixture f;
    const OccurrenceId b1 = f.addBolt(0, "B1"), b2 = f.addBolt(60, "B2"), b3 = f.addBolt(120, "B3");
    const auto stem = [&](OccurrenceId o) { return Fixture::ref({o}, cylinderFace(f.boltShape, kStemR)); };
    const auto link = [&](OccurrenceId from, OccurrenceId to, double upper, double lower) {
        ChainLink l = manualChainLink(f.doc, stem(from), stem(to)).value();
        l.tolerance = {ChainToleranceKind::Limits, "", upper, lower};
        return l;
    };
    ToleranceChain chain;
    chain.type = ChainType::Planar;
    chain.a = stem(b1);
    chain.b = stem(b3);
    chain.links = {link(b1, b2, 0.05, -0.05), link(b2, b3, 0.1, -0.1)};
    ASSERT_TRUE(f.doc.addToleranceChain(chain).ok());
    const auto count = [&]() { return evaluateToleranceChain(f.doc, f.doc.toleranceChains()[0]); };
    const ChainEvaluation before = count();
    ASSERT_TRUE(before.ok());
    EXPECT_NEAR(before.nominal, 120.0, kTol);
    EXPECT_NEAR(before.calculation.maxMin.tolerance, 0.3, 1e-12);

    const Transform at = Transform::fromAxisAngle(Vec3::UnitZ(), kPi / 2, Vec3(11, -7, 3));
    const DefinitionId sub = f.doc.addSubassembly("Node").value();
    const OccurrenceId node = f.doc.addOccurrence(sub, at, "Node").value();
    auto moved = f.doc.moveOccurrenceTo({b2}, {node});
    ASSERT_TRUE(moved.ok()) << moved.error().message;
    // The links name the moved bolt by its new path from the root.
    EXPECT_EQ(f.doc.toleranceChains()[0].links[0].to.path, (OccurrencePath{node, b2}));
    EXPECT_EQ(f.doc.toleranceChains()[0].links[1].from.path, (OccurrencePath{node, b2}));
    const ChainEvaluation inside = count();
    ASSERT_TRUE(inside.ok()) << (inside.problems.empty() ? "" : inside.problems[0].detail);
    EXPECT_NEAR(inside.nominal, before.nominal, kTol);
    EXPECT_NEAR(inside.links[0].nominal, before.links[0].nominal, kTol);
    EXPECT_NEAR(inside.calculation.maxMin.tolerance, before.calculation.maxMin.tolerance, 1e-12);
    EXPECT_NEAR(inside.calculation.probabilistic.tolerance, before.calculation.probabilistic.tolerance, 1e-12);

    // Forming a subassembly of the outer bolts and dissolving it again also keeps the chain.
    auto formed = f.doc.formSubassembly({{{b3}}, "Group", true});
    ASSERT_TRUE(formed.ok()) << formed.error().message;
    EXPECT_EQ(f.doc.toleranceChains()[0].b.path.front(), formed.value().occurrence);
    ASSERT_TRUE(count().ok());
    ASSERT_TRUE(f.doc.dissolveSubassembly({formed.value().occurrence}).ok());
    const ChainEvaluation after = count();
    ASSERT_TRUE(after.ok());
    EXPECT_NEAR(after.nominal, before.nominal, kTol);
}
