// Сопряжения уровня 2 в документе сборки (A1a): предельное расстояние, симметрия, ширина,
// ориентированный угол, блокировка поворота; формат версии 6, миграция v5 → v6, отмена и повтор.
// Эталоны — аналитические положения по размерам деталей.

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>

#include <algorithm>
#include <string>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

// Плоская грань, перпендикулярная оси axis (0 — x, 1 — y, 2 — z), на уровне level с наружной
// нормалью знака sign.
std::uint32_t planeFace(const TopoDS_Shape& shape, int axis, double level, double sign) {
    auto i = findFace(shape, [&](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
        if (s.GetType() != GeomAbs_Plane) return false;
        const gp_Ax3 a = s.Plane().Position();
        gp_Dir n = a.XDirection().Crossed(a.YDirection());
        if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
        const double comps[3] = {n.X(), n.Y(), n.Z()};
        const double loc[3] = {a.Location().X(), a.Location().Y(), a.Location().Z()};
        return std::abs(comps[axis] - sign) < 1e-9 && std::abs(loc[axis] - level) < 1e-9;
    });
    EXPECT_TRUE(i.has_value()) << "no plane face axis " << axis << " level " << level;
    return i.value_or(0);
}

// Стенка (x ∈ [0, 10]) и ползун на плите: ползун скользит по плите вдоль x с одной степенью
// свободы; между гранью ползуна и гранью стенки — предельное расстояние.
struct SliderWithLimit {
    AssemblyDocument doc{"Slider"};
    TopoDS_Shape wallShape = box(0, 0, 0, 10, 60, 40);
    TopoDS_Shape plateShape = box(0, 0, -10, 300, 60, 10);
    TopoDS_Shape sliderShape = box(0, 0, 0, 20, 30, 20);
    OccurrenceId wall = 0, plate = 0, slider = 0;
    MateId limit = 0;

    explicit SliderWithLimit(double min = 20, double max = 60, double startX = 40) {
        const DefinitionId wallDef = doc.addPart("Wall", {wallShape, nullptr}).value();
        const DefinitionId plateDef = doc.addPart("Plate", {plateShape, nullptr}).value();
        const DefinitionId sliderDef = doc.addPart("Slider", {sliderShape, nullptr}).value();
        wall = doc.addOccurrence(wallDef, Transform::identity()).value();
        plate = doc.addOccurrence(plateDef, Transform::identity()).value();
        slider = doc.addOccurrence(sliderDef, Transform::fromTranslation({startX, 0, 0})).value();
        EXPECT_TRUE(doc.setFixed(wall, true).ok());
        EXPECT_TRUE(doc.setFixed(plate, true).ok());
        // Ползун стоит на плите (z = 0) и прижат к её грани y = 0.
        EXPECT_TRUE(doc.addMate(MateSpec::coincident(faceRef(slider, planeFace(sliderShape, 2, 0, -1)),
                                                     faceRef(plate, planeFace(plateShape, 2, 0, 1))))
                        .ok());
        EXPECT_TRUE(doc.addMate(MateSpec::coincident(faceRef(slider, planeFace(sliderShape, 1, 0, -1)),
                                                     faceRef(plate, planeFace(plateShape, 1, 0, -1)),
                                                     Alignment::Aligned))
                        .ok());
        // Расстояние от левой грани ползуна до правой грани стенки (x = 10): [min, max].
        auto l = doc.addMate(MateSpec::limitDistance(faceRef(slider, planeFace(sliderShape, 0, 0, -1)),
                                                     faceRef(wall, planeFace(wallShape, 0, 10, 1)), min, max));
        EXPECT_TRUE(l.ok()) << (l ? "" : l.error().message);
        limit = l ? l.value() : 0;
    }
};

const DocumentMateLimit* limitOf(const DocumentSolveReport& rep, MateId id) {
    for (const DocumentSubsystem& s : rep.subsystems)
        for (const DocumentMateLimit& l : s.limits)
            if (l.mate == id) return &l;
    return nullptr;
}

TEST(AssemblyDocumentMatesLevel2, LimitDistanceStopsTheDragAtTheBoundary) {
    SliderWithLimit m;  // зазор 20..60 мм от стенки x = 10: левая грань ползуна x ∈ [30, 70]
    auto start = m.doc.solve();
    ASSERT_TRUE(start.ok() && start.value().success);
    EXPECT_EQ(start.value().totalDof, 1);
    EXPECT_EQ(limitOf(start.value(), m.limit)->state, LimitState::Inactive);
    EXPECT_NEAR(limitOf(start.value(), m.limit)->measure, 30.0, 1e-9);

    auto far = m.doc.drag(m.slider, Vec3(10, 15, 10), Vec3(500, 15, 10));
    ASSERT_TRUE(far.ok()) << far.error().message;
    ASSERT_TRUE(far.value().success);
    EXPECT_NEAR(occAt(m.doc, m.slider).placement.position.x(), 70.0, 1e-8);  // 10 + 60
    EXPECT_EQ(limitOf(far.value(), m.limit)->state, LimitState::AtMax);
    EXPECT_EQ(far.value().totalDof, 0);
    expectVecNear(Vec3(occAt(m.doc, m.slider).placement.position.y(), occAt(m.doc, m.slider).placement.position.z(), 0),
                  Vec3::Zero(), 1e-8);

    auto near = m.doc.drag(m.slider, Vec3(10, 15, 10), Vec3(-400, 15, 10));
    ASSERT_TRUE(near.ok());
    EXPECT_NEAR(occAt(m.doc, m.slider).placement.position.x(), 30.0, 1e-8);  // 10 + 20
    EXPECT_EQ(limitOf(near.value(), m.limit)->state, LimitState::AtMin);

    // Цель внутри интервала: предел неактивен, ползун доходит до цели.
    auto mid = m.doc.drag(m.slider, Vec3(10, 15, 10), Vec3(55, 15, 10));
    ASSERT_TRUE(mid.ok());
    EXPECT_NEAR(occAt(m.doc, m.slider).placement.position.x(), 45.0, 1e-6);
    EXPECT_EQ(limitOf(mid.value(), m.limit)->state, LimitState::Inactive);
}

TEST(AssemblyDocumentMatesLevel2, ViolatedLimitIsClampedBySolve) {
    SliderWithLimit m(20, 60, 200);  // исходное положение за верхним пределом
    auto r = m.doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    EXPECT_NEAR(occAt(m.doc, m.slider).placement.position.x(), 70.0, 1e-8);
}

TEST(AssemblyDocumentMatesLevel2, LimitMateEditUndoRedoAndSuppression) {
    SliderWithLimit m;
    AssemblyHistory history(m.doc);
    const MateSpec spec = history.document().findMate(m.limit)->spec;
    EXPECT_EQ(spec.type, MateType::LimitDistance);
    EXPECT_DOUBLE_EQ(spec.value, 20.0);
    EXPECT_DOUBLE_EQ(spec.valueMax, 60.0);

    // Верхний предел сужен до 25: исходное положение (30) нарушает его — ползун отходит на 25 + 10.
    MateSpec narrower = spec;
    narrower.valueMax = 25.0;
    ASSERT_TRUE(history.editMate(m.limit, narrower).ok());
    EXPECT_NEAR(occAt(history.document(), m.slider).placement.position.x(), 35.0, 1e-8);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_DOUBLE_EQ(history.document().findMate(m.limit)->spec.valueMax, 60.0);
    EXPECT_NEAR(occAt(history.document(), m.slider).placement.position.x(), 40.0, 1e-12);
    ASSERT_TRUE(history.redo().ok());
    EXPECT_DOUBLE_EQ(history.document().findMate(m.limit)->spec.valueMax, 25.0);
    EXPECT_NEAR(occAt(history.document(), m.slider).placement.position.x(), 35.0, 1e-8);

    // Подавленный предел не действует.
    ASSERT_TRUE(history.setMateSuppressed(m.limit, true).ok());
    auto r = history.solve();
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().suppressedMates, std::vector<MateId>{m.limit});

    // Некорректные пределы отвергаются с сообщением.
    MateSpec bad = spec;
    bad.valueMax = 5.0;  // max < min
    auto e = history.editMate(m.limit, bad);
    EXPECT_FALSE(e.ok());
}

// ---------------------------------------------------------------------------------------------
// Симметрия

TEST(AssemblyDocumentMatesLevel2, SymmetricCylindersMirrorAcrossAFace) {
    AssemblyDocument doc("Mirror");
    const TopoDS_Shape pinShape = cylinder(0, 0, 0, 5, 30);
    const TopoDS_Shape mirrorShape = box(-1, -50, 0, 2, 100, 40);  // грань x = 1 нормаль +x; плоскость симметрии x = 1
    const DefinitionId pinDef = doc.addPart("Pin", {pinShape, nullptr}).value();
    const DefinitionId mirrorDef = doc.addPart("Mirror", {mirrorShape, nullptr}).value();
    const OccurrenceId mirror = doc.addOccurrence(mirrorDef, Transform::identity()).value();
    const OccurrenceId left = doc.addOccurrence(pinDef, Transform::fromTranslation({30, 12, 0})).value();
    const OccurrenceId right = doc.addOccurrence(pinDef, Transform::fromTranslation({-80, 0, 7})).value();
    ASSERT_TRUE(doc.setFixed(mirror, true).ok());
    ASSERT_TRUE(doc.setFixed(left, true).ok());
    const std::uint32_t side = cylinderFace(pinShape, 5);
    auto id = doc.addMate(MateSpec::symmetric(faceRef(left, side), faceRef(right, side),
                                              faceRef(mirror, planeFace(mirrorShape, 0, 1, 1)), Alignment::Aligned));
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto r = doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    // Ось левого штифта: x = 30, y = 12. Плоскость симметрии x = 1 → ось правого: x = 1 − 29 = −28, y = 12.
    const Transform& p = occAt(doc, right).placement;
    EXPECT_NEAR(p.position.x(), -28.0, 1e-8);
    EXPECT_NEAR(p.position.y(), 12.0, 1e-8);
    expectVecNear(p.applyToDirection(Vec3::UnitZ()), Vec3::UnitZ(), 1e-8);  // H·z = z для плоскости x = const
    EXPECT_EQ(r.value().totalDof, 2);  // сдвиг вдоль оси и вращение вокруг неё
    const DocumentMate* mate = doc.findMate(id.value());
    ASSERT_NE(mate, nullptr);
    ASSERT_EQ(mate->spec.extra.size(), 1u);
    ASSERT_EQ(mate->extraBound.size(), 1u);
    EXPECT_TRUE(mate->extraBound[0].signature.valid);
}

// ---------------------------------------------------------------------------------------------
// Ширина

struct SlotAndTab {
    AssemblyDocument doc{"Slot"};
    TopoDS_Shape blockShape = cut(box(0, 0, 0, 100, 40, 20), box(40, -1, 5, 20, 42, 20));  // паз x ∈ [40, 60], дно z = 5
    TopoDS_Shape tabShape = box(0, 0, 0, 10, 40, 20);
    OccurrenceId block = 0, tab = 0;
    GeometryRef slotLeft, slotRight, tabLeft, tabRight;

    SlotAndTab() {
        const DefinitionId blockDef = doc.addPart("Block", {blockShape, nullptr}).value();
        const DefinitionId tabDef = doc.addPart("Tab", {tabShape, nullptr}).value();
        block = doc.addOccurrence(blockDef, Transform::identity()).value();
        tab = doc.addOccurrence(tabDef, Transform::fromTranslation({70, 5, 30})).value();
        EXPECT_TRUE(doc.setFixed(block, true).ok());
        slotLeft = faceRef(block, planeFace(blockShape, 0, 40, 1));    // x = 40, материал слева, нормаль +x
        slotRight = faceRef(block, planeFace(blockShape, 0, 60, -1));  // x = 60, нормаль −x
        tabLeft = faceRef(tab, planeFace(tabShape, 0, 0, -1));
        tabRight = faceRef(tab, planeFace(tabShape, 0, 10, 1));
    }
};

TEST(AssemblyDocumentMatesLevel2, WidthCentersTheTabAndHonoursTheFraction) {
    SlotAndTab m;
    auto id = m.doc.addMate(MateSpec::width(m.slotLeft, m.slotRight, m.tabLeft, m.tabRight, 0.5));
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto r = m.doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    // Паз 40..60, шип шириной 10: центр 50 → начало шипа x = 45.
    EXPECT_NEAR(occAt(m.doc, m.tab).placement.position.x(), 45.0, 1e-8);
    EXPECT_NEAR(occAt(m.doc, m.tab).placement.position.y(), 5.0, 1e-8);   // вдоль паза свободно
    EXPECT_EQ(r.value().totalDof, 3);

    MateSpec quarter = m.doc.findMate(id.value())->spec;
    quarter.value = 0.25;  // середина шипа на 40 + 0.25·20 = 45 → начало x = 40
    ASSERT_TRUE(m.doc.editMate(id.value(), quarter).ok());
    ASSERT_TRUE(m.doc.solve().ok());
    EXPECT_NEAR(occAt(m.doc, m.tab).placement.position.x(), 40.0, 1e-8);
}

TEST(AssemblyDocumentMatesLevel2, WidthRejectsFacesOfDifferentOccurrencesAndBadCounts) {
    SlotAndTab m;
    // Вторая грань пары паза взята с шипа.
    auto wrongOwner = m.doc.addMate(MateSpec::width(m.slotLeft, m.tabLeft, m.tabLeft, m.tabRight, 0.5));
    EXPECT_FALSE(wrongOwner.ok());
    EXPECT_EQ(wrongOwner.error().code, ErrorCode::InvalidInput);
    MateSpec missing = MateSpec::width(m.slotLeft, m.slotRight, m.tabLeft, m.tabRight, 0.5);
    missing.extra.pop_back();
    EXPECT_FALSE(m.doc.addMate(missing).ok());
    MateSpec extraOnCoincident = MateSpec::coincident(m.slotLeft, m.tabLeft);
    extraOnCoincident.extra.push_back(m.slotRight);
    EXPECT_FALSE(m.doc.addMate(extraOnCoincident).ok());
    EXPECT_TRUE(m.doc.mates().empty());
}

// ---------------------------------------------------------------------------------------------
// Ориентированный угол и блокировка поворота

struct ArmOnBase {
    AssemblyDocument doc{"Arm"};
    TopoDS_Shape baseShape;
    TopoDS_Shape armShape;
    OccurrenceId base = 0, arm = 0;
    GeometryRef baseSide, armSide, baseAxis;
    MateId hingeAxis = 0, hingeFace = 0;

    ArmOnBase() {
        baseShape = fuse(box(-20, -20, 0, 60, 40, 10), cylinder(0, 0, 10, 2.5, 20));
        armShape = cut(box(-5, -5, 0, 60, 10, 10), cylinder(0, 0, -1, 2.5, 12));
        const DefinitionId baseDef = doc.addPart("Base", {baseShape, nullptr}).value();
        const DefinitionId armDef = doc.addPart("Arm", {armShape, nullptr}).value();
        base = doc.addOccurrence(baseDef, Transform::identity()).value();
        arm = doc.addOccurrence(armDef, Transform::fromAxisAngle(Vec3::UnitZ(), 0.2, {1, 2, 10.5})).value();
        EXPECT_TRUE(doc.setFixed(base, true).ok());
        baseAxis = faceRef(base, cylinderFace(baseShape, 2.5));
        auto m1 = doc.addMate(MateSpec::concentric(faceRef(arm, cylinderFace(armShape, 2.5)), baseAxis));
        EXPECT_TRUE(m1.ok()) << (m1 ? "" : m1.error().message);
        auto m2 = doc.addMate(MateSpec::coincident(faceRef(arm, planeFace(armShape, 2, 0, -1)),
                                                   faceRef(base, planeFace(baseShape, 2, 10, 1)), Alignment::AntiAligned));
        EXPECT_TRUE(m2.ok()) << (m2 ? "" : m2.error().message);
        baseSide = faceRef(base, planeFace(baseShape, 1, 20, 1));  // нормаль +y стойки
        armSide = faceRef(arm, planeFace(armShape, 1, 5, 1));      // нормаль +y рычага
    }

    double yaw() const {
        const Vec3 x = occAt(doc, arm).placement.applyToDirection(Vec3::UnitX());
        return std::atan2(x.y(), x.x());
    }
};

TEST(AssemblyDocumentMatesLevel2, OrientedAngleSetsTheSignedRotationAndFlipReverses) {
    ArmOnBase m;
    ASSERT_TRUE(m.doc.solve().ok());
    EXPECT_EQ(m.doc.solve().value().totalDof, 1);  // шарнир
    auto id = m.doc.addMate(MateSpec::orientedAngle(m.baseSide, m.armSide, m.baseAxis, kPi / 4));
    ASSERT_TRUE(id.ok()) << id.error().message;
    auto r = m.doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    EXPECT_EQ(r.value().totalDof, 0);
    EXPECT_NEAR(m.yaw(), kPi / 4, 1e-8);
    // Переворот: угол −45 градусов.
    MateSpec flipped = m.doc.findMate(id.value())->spec;
    flipped.alignment = Alignment::AntiAligned;
    ASSERT_TRUE(m.doc.editMate(id.value(), flipped).ok());
    ASSERT_TRUE(m.doc.solve().ok());
    EXPECT_NEAR(m.yaw(), -kPi / 4, 1e-8);
    // Без опорного направления угол неориентированный: оба знака удовлетворяют.
    MateSpec unsignedAngle = flipped;
    unsignedAngle.extra.clear();
    unsignedAngle.alignment = Alignment::Closest;
    ASSERT_TRUE(m.doc.editMate(id.value(), unsignedAngle).ok());
    ASSERT_TRUE(m.doc.solve().ok());
    EXPECT_NEAR(std::abs(m.yaw()), kPi / 4, 1e-8);
}

TEST(AssemblyDocumentMatesLevel2, LockedConcentricRemovesTheRotationDof) {
    ArmOnBase m;
    // Заменяем соосность на соосность с блокировкой поворота: шарнир превращается в ползун.
    const DocumentMate* concentric = &m.doc.mates()[0];
    ASSERT_EQ(concentric->spec.type, MateType::Concentric);
    const MateId id = concentric->id;
    MateSpec locked = concentric->spec;
    locked.lockRotation = true;
    ASSERT_TRUE(m.doc.editMate(id, locked).ok());
    ASSERT_TRUE(m.doc.findMate(id)->lockPhase.has_value());
    // Торец-сопряжение подавляем: остаётся только соосность с блокировкой — одна степень (сдвиг вдоль оси).
    ASSERT_TRUE(m.doc.setMateSuppressed(m.doc.mates()[1].id, true).ok());
    auto r = m.doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    EXPECT_EQ(r.value().totalDof, 1);
    // Блокировка держит угол: возмущённое вращение возвращается к рабочему.
    const double yawBefore = m.yaw();
    ASSERT_TRUE(m.doc.setPlacement(m.arm, Transform::fromAxisAngle(Vec3::UnitZ(), yawBefore + 0.6, {1, 2, 10.5})).ok());
    ASSERT_TRUE(m.doc.solve().ok());
    EXPECT_NEAR(m.yaw(), yawBefore, 1e-7);
}

// ---------------------------------------------------------------------------------------------
// Формат версии 6

TEST(AssemblyDocumentMatesLevel2, FormatVersionSixRoundTripKeepsLevel2Mates) {
    EXPECT_GE(AssemblyDocument::kFormatVersion, 6);
    SliderWithLimit s;
    auto limitText = s.doc.toJson();
    ASSERT_TRUE(limitText.ok());
    auto loadedLimit = AssemblyDocument::fromJson(limitText.value(), {});
    ASSERT_TRUE(loadedLimit.ok()) << loadedLimit.error().message;
    EXPECT_EQ(loadedLimit.value().report.fileVersion, AssemblyDocument::kFormatVersion);
    EXPECT_FALSE(loadedLimit.value().report.migrated);
    const DocumentMate* l = loadedLimit.value().document.findMate(s.limit);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(l->spec.type, MateType::LimitDistance);
    EXPECT_EQ(l->spec.value, 20.0);
    EXPECT_EQ(l->spec.valueMax, 60.0);
    EXPECT_FALSE(l->broken());

    SlotAndTab slot;
    auto w = slot.doc.addMate(MateSpec::width(slot.slotLeft, slot.slotRight, slot.tabLeft, slot.tabRight, 0.3));
    ASSERT_TRUE(w.ok());
    ArmOnBase arm;
    auto o = arm.doc.addMate(MateSpec::orientedAngle(arm.baseSide, arm.armSide, arm.baseAxis, 1.0, Alignment::AntiAligned));
    ASSERT_TRUE(o.ok());
    ArmOnBase lockedArm;
    MateSpec locked = lockedArm.doc.mates()[0].spec;
    locked.lockRotation = true;
    ASSERT_TRUE(lockedArm.doc.editMate(lockedArm.doc.mates()[0].id, locked).ok());

    for (AssemblyDocument* d : {&slot.doc, &arm.doc, &lockedArm.doc}) {
        auto text = d->toJson();
        ASSERT_TRUE(text.ok());
        auto back = AssemblyDocument::fromJson(text.value(), {});
        ASSERT_TRUE(back.ok()) << back.error().message;
        ASSERT_EQ(back.value().document.mates().size(), d->mates().size());
        for (std::size_t i = 0; i < d->mates().size(); ++i) {
            const DocumentMate& x = d->mates()[i];
            const DocumentMate& y = back.value().document.mates()[i];
            EXPECT_EQ(y.spec.type, x.spec.type);
            EXPECT_EQ(y.spec.extra.size(), x.spec.extra.size());
            EXPECT_EQ(y.extraBound.size(), x.extraBound.size());
            EXPECT_EQ(y.spec.lockRotation, x.spec.lockRotation);
            EXPECT_EQ(y.lockPhase.has_value(), x.lockPhase.has_value());
            if (x.lockPhase) EXPECT_EQ(*y.lockPhase, *x.lockPhase);
            EXPECT_EQ(y.spec.value, x.spec.value);
            EXPECT_EQ(y.spec.alignment, x.spec.alignment);
            EXPECT_FALSE(y.broken()) << y.brokenReason;
        }
        // Загруженный документ решается в те же положения.
        auto a = d->solve();
        auto b = back.value().document.solve();
        ASSERT_TRUE(a.ok() && b.ok());
        for (const Occurrence& oc : d->topLevel())
            expectVecNear(oc.placement.position, back.value().document.findOccurrence(oc.id)->placement.position, 1e-8);
    }
}

TEST(AssemblyDocumentMatesLevel2, VersionFiveFileMigratesWithoutLevel2Fields) {
    // Документ без новых сопряжений, записанный как v5: миграция к v6 ничего не теряет.
    ArmOnBase m;
    auto text = m.doc.toJson();
    ASSERT_TRUE(text.ok());
    std::string v5 = text.value();
    const std::string from = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    const auto pos = v5.find(from);
    ASSERT_NE(pos, std::string::npos);
    v5.replace(pos, from.size(), "\"version\": 5");
    auto loaded = AssemblyDocument::fromJson(v5, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().report.fileVersion, 5);
    EXPECT_TRUE(loaded.value().report.migrated);
    ASSERT_EQ(loaded.value().document.mates().size(), 2u);
    for (const DocumentMate& mt : loaded.value().document.mates()) {
        EXPECT_TRUE(mt.spec.extra.empty());
        EXPECT_FALSE(mt.spec.lockRotation);
        EXPECT_FALSE(mt.broken());
    }
    auto resaved = loaded.value().document.toJson();
    ASSERT_TRUE(resaved.ok());
    EXPECT_NE(resaved.value().find("\"version\": " + std::to_string(AssemblyDocument::kFormatVersion)), std::string::npos);
    // Версия новее текущей отвергается.
    std::string v7 = text.value();
    v7.replace(v7.find(from), from.size(), "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion + 1));
    auto newer = AssemblyDocument::fromJson(v7, {});
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
}

TEST(AssemblyDocumentMatesLevel2, CorruptLevel2FieldsAreParseErrors) {
    SlotAndTab m;
    ASSERT_TRUE(m.doc.addMate(MateSpec::width(m.slotLeft, m.slotRight, m.tabLeft, m.tabRight)).ok());
    std::string text = m.doc.toJson().value();
    const std::string key = "\"extraBound\"";
    ASSERT_NE(text.find(key), std::string::npos);
    std::string broken = text;
    broken.replace(broken.find(key), key.size(), "\"extraBoundX\"");
    auto r = AssemblyDocument::fromJson(broken, {});
    EXPECT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::ParseError);
}

}  // namespace
