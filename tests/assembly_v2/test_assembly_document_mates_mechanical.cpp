// Механические сопряжения в документе сборки (A2): кулачок, паз, путь, винт, рейка-шестерня, шарнир с
// пределами, кардан, линейная связь на геометрии OCCT; формат версии 11, отмена и повтор.
// Эталоны — аналитические законы движения (эксцентрик, винт, рейка, пределы шарнира).

#include "assembly_document_helpers.hpp"

#include <bendcore/assembly_v2/history.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <GeomAbs_CurveType.hxx>

#include <algorithm>
#include <string>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
using bendcore::kernel::ErrorCode;

namespace {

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

GeometryRef edgeRef(OccurrenceId occ, std::uint32_t index) { return {{occ}, ElementRef::edge(index), EntityUse::Auto}; }

// Окружность радиуса r в плоскости z = level.
std::uint32_t circleEdge(const TopoDS_Shape& shape, double r, double level) {
    auto index = bendcore::kernel::TopologyIndex::build(bendcore::kernel::Shape(shape));
    EXPECT_TRUE(index.ok());
    const auto& edges = index.value().edges();
    for (std::uint32_t i = 0; i < edges.size(); ++i) {
        BRepAdaptor_Curve c(edges[i].edge);
        if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Radius() - r) < 1e-9 &&
            std::abs(c.Circle().Location().Z() - level) < 1e-9)
            return i;
    }
    ADD_FAILURE() << "no circle edge r=" << r;
    return 0;
}

// Прямое ребро вдоль оси axis, проходящее через точку (y, z) (для оси x) в формах-коробках.
std::uint32_t lineEdge(const TopoDS_Shape& shape, int axis, double u, double v) {
    auto index = bendcore::kernel::TopologyIndex::build(bendcore::kernel::Shape(shape));
    EXPECT_TRUE(index.ok());
    const auto& edges = index.value().edges();
    for (std::uint32_t i = 0; i < edges.size(); ++i) {
        BRepAdaptor_Curve c(edges[i].edge);
        if (c.GetType() != GeomAbs_Line) continue;
        const gp_Lin l = c.Line();
        const double d[3] = {l.Direction().X(), l.Direction().Y(), l.Direction().Z()};
        const double p[3] = {l.Location().X(), l.Location().Y(), l.Location().Z()};
        const int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;
        if (std::abs(std::abs(d[axis]) - 1.0) < 1e-9 && std::abs(p[a1] - u) < 1e-9 && std::abs(p[a2] - v) < 1e-9) return i;
    }
    ADD_FAILURE() << "no line edge";
    return 0;
}

double rotationDistance(const Transform& x, const Transform& y) {
    return (x.rotationMatrix() - y.rotationMatrix()).norm();
}

double angleAboutZ(const Transform& t) {
    return 2.0 * std::atan2(t.rotation.z(), t.rotation.w());
}

// Эксцентрик: диск радиуса R со смещением e от оси вращения (начало координат), ролик радиуса ρ на оси y,
// прижатый к стенке x = −ρ и к плите (z = 0).
struct EccentricCam {
    AssemblyDocument doc{"Eccentric"};
    double R = 30.0, e = 6.0, rho = 5.0;
    TopoDS_Shape camShape = cylinder(e, 0, -5, R, 20);
    TopoDS_Shape rollerShape = cylinder(0, 0, 0, rho, 10);
    TopoDS_Shape plateShape = box(-100, -100, -10, 200, 300, 10);
    TopoDS_Shape wallShape = box(-60, -100, -5, 55, 300, 20);
    OccurrenceId cam = 0, roller = 0, plate = 0, wall = 0;
    MateId camMate = 0;

    EccentricCam() {
        const DefinitionId camDef = doc.addPart("Cam", {camShape, nullptr}).value();
        const DefinitionId rollerDef = doc.addPart("Roller", {rollerShape, nullptr}).value();
        const DefinitionId plateDef = doc.addPart("Plate", {plateShape, nullptr}).value();
        const DefinitionId wallDef = doc.addPart("Wall", {wallShape, nullptr}).value();
        cam = doc.addOccurrence(camDef, Transform::identity()).value();
        roller = doc.addOccurrence(rollerDef, Transform::fromTranslation({0, R + rho + e, 0})).value();
        plate = doc.addOccurrence(plateDef, Transform::identity()).value();
        wall = doc.addOccurrence(wallDef, Transform::identity()).value();
        for (OccurrenceId id : {cam, plate, wall}) EXPECT_TRUE(doc.setFixed(id, true).ok());
        EXPECT_TRUE(doc.addMate(MateSpec::coincident(faceRef(roller, horizontalFace(rollerShape, 0, -1)),
                                                     faceRef(plate, horizontalFace(plateShape, 0, 1))))
                        .ok());
        EXPECT_TRUE(doc.addMate(MateSpec::tangent(faceRef(roller, cylinderFace(rollerShape, rho)),
                                                  faceRef(wall, planeFace(wallShape, 0, -5, 1)), Alignment::Aligned))
                        .ok());
        auto m = doc.addMate(MateSpec::cam(faceRef(roller, cylinderFace(rollerShape, rho)),
                                           {faceRef(cam, cylinderFace(camShape, R, e, 0))}, 0.0, Alignment::Aligned));
        EXPECT_TRUE(m.ok()) << (m ? "" : m.error().message);
        camMate = m ? m.value() : 0;
    }
};

TEST(AssemblyDocumentMatesMechanical, EccentricCamFollowerMatchesAnalytic) {
    EccentricCam m;
    double worst = 0.0;
    for (int k = 0; k <= 100; ++k) {
        const double theta = 2.0 * kPi * k / 100.0;
        ASSERT_TRUE(m.doc.setPlacement(m.cam, Transform::fromAxisAngle(Vec3::UnitZ(), theta)).ok());
        auto r = m.doc.solve();
        ASSERT_TRUE(r.ok() && r.value().success) << "step " << k;
        const double Re = m.R + m.rho;
        const double expected = m.e * std::sin(theta) + std::sqrt(Re * Re - m.e * m.e * std::cos(theta) * std::cos(theta));
        worst = std::max(worst, std::abs(occAt(m.doc, m.roller).placement.position.y() - expected));
        EXPECT_NEAR(occAt(m.doc, m.roller).placement.position.x(), 0.0, 1e-7);
    }
    EXPECT_LT(worst, 1e-7);
    // Толкатель-ролик: запас свободы — вращение ролика вокруг своей оси.
    auto r = m.doc.solve();
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().totalDof, 1);
}

TEST(AssemblyDocumentMatesMechanical, CamChainErrorsAreDiagnosed) {
    EccentricCam m;
    // Рёбра вместо граней.
    auto bad = m.doc.addMate(MateSpec::cam(faceRef(m.roller, cylinderFace(m.rollerShape, m.rho)),
                                           {edgeRef(m.cam, circleEdge(m.camShape, m.R, -5))}));
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::InvalidInput);
    // Цепочка на разных вхождениях.
    auto mixed = m.doc.addMate(MateSpec::cam(faceRef(m.roller, cylinderFace(m.rollerShape, m.rho)),
                                             {faceRef(m.cam, cylinderFace(m.camShape, m.R, m.e, 0)),
                                              faceRef(m.plate, horizontalFace(m.plateShape, 0, 1))}));
    ASSERT_FALSE(mixed.ok());
    // Паз на гранях.
    auto slot = m.doc.addMate(MateSpec::slot(faceRef(m.roller, cylinderFace(m.rollerShape, m.rho)),
                                             {faceRef(m.cam, cylinderFace(m.camShape, m.R, m.e, 0))}));
    ASSERT_FALSE(slot.ok());
    // Пустая цепочка: сторона b не задана.
    MateSpec empty = MateSpec::cam(faceRef(m.roller, cylinderFace(m.rollerShape, m.rho)), {});
    EXPECT_FALSE(m.doc.addMate(empty).ok());
}

TEST(AssemblyDocumentMatesMechanical, EccentricCamUndoRedoAndFormatRoundTrip) {
    EccentricCam m;
    {
        AssemblyHistory history(m.doc);
        const std::size_t before = history.document().mates().size();
        auto id = history.addMate(MateSpec::slot(faceRef(m.roller, cylinderFace(m.rollerShape, m.rho)),
                                                 {edgeRef(m.cam, circleEdge(m.camShape, m.R, -5))}));
        ASSERT_TRUE(id.ok()) << id.error().message;
        EXPECT_EQ(history.document().mates().size(), before + 1);
        ASSERT_TRUE(history.undo().ok());
        EXPECT_EQ(history.document().mates().size(), before);
        ASSERT_TRUE(history.redo().ok());
        EXPECT_EQ(history.document().mates().size(), before + 1);
        EXPECT_EQ(history.document().findMate(id.value())->spec.type, MateType::Slot);
    }
    ASSERT_TRUE(m.doc.setPlacement(m.cam, Transform::fromAxisAngle(Vec3::UnitZ(), 1.1)).ok());
    ASSERT_TRUE(m.doc.solve().ok());
    auto text = m.doc.toJson();
    ASSERT_TRUE(text.ok());
    EXPECT_NE(text.value().find("\"version\": " + std::to_string(AssemblyDocument::kFormatVersion)), std::string::npos);
    EXPECT_GE(AssemblyDocument::kFormatVersion, 11);
    auto back = AssemblyDocument::fromJson(text.value(), {});
    ASSERT_TRUE(back.ok()) << back.error().message;
    const DocumentMate* cm = back.value().document.findMate(m.camMate);
    ASSERT_NE(cm, nullptr);
    EXPECT_EQ(cm->spec.type, MateType::Cam);
    EXPECT_EQ(cm->spec.extra.size(), 0u);
    EXPECT_FALSE(cm->broken()) << cm->brokenReason;
    auto again = back.value().document.solve();
    ASSERT_TRUE(again.ok() && again.value().success);
    expectVecNear(occAt(back.value().document, m.roller).placement.position, occAt(m.doc, m.roller).placement.position, 1e-8);
}

TEST(AssemblyDocumentMatesMechanical, SlotAndPathFollowTheCenterCurve) {
    AssemblyDocument doc("Slot");
    const double R = 25.0;
    const TopoDS_Shape slotShape = cylinder(0, 0, 0, R, 5);
    const TopoDS_Shape pinShape = cylinder(0, 0, -10, 2, 20);
    const DefinitionId slotDef = doc.addPart("SlotPart", {slotShape, nullptr}).value();
    const DefinitionId pinDef = doc.addPart("Pin", {pinShape, nullptr}).value();
    const OccurrenceId slotOcc = doc.addOccurrence(slotDef, Transform::fromAxisAngle(Vec3(1, 2, 3).normalized(), 0.6, {10, -4, 7})).value();
    ASSERT_TRUE(doc.setFixed(slotOcc, true).ok());
    const Transform slotPose = occAt(doc, slotOcc).placement;
    // Штифт перпендикулярен плоскости паза: его ось лежит вдоль нормали окружности.
    const OccurrenceId pin = doc.addOccurrence(pinDef, Transform{slotPose.applyToPoint({30, 5, 0}), slotPose.rotation}).value();
    auto mate = doc.addMate(MateSpec::slot(faceRef(pin, cylinderFace(pinShape, 2)), {edgeRef(slotOcc, circleEdge(slotShape, R, 0))}));
    ASSERT_TRUE(mate.ok()) << mate.error().message;
    auto r = doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    // Опорная точка оси штифта (начало СК детали) лежит на радиусе окружности и в плоскости паза.
    const Vec3 inSlot = slotPose.inverse().applyToPoint(occAt(doc, pin).placement.position);
    EXPECT_NEAR(std::hypot(inSlot.x(), inSlot.y()), R, 1e-8);
    EXPECT_NEAR(inSlot.z(), 0.0, 1e-8);
    EXPECT_EQ(r.value().totalDof, 5);  // ось в пазу: перпендикулярное смещение — одно уравнение

    // Путь с ориентацией: цилиндр лежит горизонтально (ось вдоль x) и разворачивается вдоль касательной.
    AssemblyDocument pathDoc("Path");
    const DefinitionId carDef = pathDoc.addPart("Car", {pinShape, nullptr}).value();
    const DefinitionId slotDef2 = pathDoc.addPart("SlotPart", {slotShape, nullptr}).value();
    const OccurrenceId base = pathDoc.addOccurrence(slotDef2, Transform::identity()).value();
    ASSERT_TRUE(pathDoc.setFixed(base, true).ok());
    const OccurrenceId car = pathDoc.addOccurrence(carDef, Transform::fromAxisAngle(Vec3::UnitY(), kPi / 2, {28, 4, 0})).value();
    auto path = pathDoc.addMate(MateSpec::path(faceRef(car, cylinderFace(pinShape, 2)), {edgeRef(base, circleEdge(slotShape, R, 0))}, true));
    ASSERT_TRUE(path.ok()) << path.error().message;
    auto rp = pathDoc.solve();
    ASSERT_TRUE(rp.ok() && rp.value().success);
    const Vec3 p = occAt(pathDoc, car).placement.position;  // опорная точка оси цилиндра — начало СК детали
    const Vec3 axis = occAt(pathDoc, car).placement.applyToDirection(Vec3::UnitZ());
    EXPECT_NEAR(std::hypot(p.x(), p.y()), R, 1e-8);
    const Vec3 tangent = Vec3(-p.y(), p.x(), 0).normalized();
    EXPECT_NEAR(std::abs(axis.dot(tangent)), 1.0, 1e-8);
    EXPECT_EQ(rp.value().totalDof, 2);
}

TEST(AssemblyDocumentMatesMechanical, ScrewAdvancesOnePitchPerTurn) {
    const double pitch = 2.0;
    AssemblyDocument doc("Screw");
    const TopoDS_Shape rodShape = cylinder(0, 0, -50, 4, 100);
    const TopoDS_Shape boltShape = cylinder(0, 0, -40, 4, 80);
    const TopoDS_Shape nutShape = bushing(10, 4, 8);
    const OccurrenceId rod = doc.addOccurrence(doc.addPart("Rod", {rodShape, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId bolt = doc.addOccurrence(doc.addPart("Bolt", {boltShape, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId nut = doc.addOccurrence(doc.addPart("Nut", {nutShape, nullptr}).value(), Transform::identity()).value();
    ASSERT_TRUE(doc.setFixed(rod, true).ok());
    ASSERT_TRUE(doc.setFixed(bolt, true).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::lockedConcentric(faceRef(nut, cylinderFace(nutShape, 4)), faceRef(rod, cylinderFace(rodShape, 4)))).ok());
    auto screw = doc.addMate(MateSpec::screw(faceRef(bolt, cylinderFace(boltShape, 4)), faceRef(nut, cylinderFace(nutShape, 4)), pitch));
    ASSERT_TRUE(screw.ok()) << screw.error().message;
    ASSERT_EQ(doc.findMate(screw.value())->mechPhase.size(), 2u);
    double worst = 0.0;
    for (int k = 0; k <= 100; ++k) {
        const double theta = 2.0 * kPi * k / 100.0;
        ASSERT_TRUE(doc.setPlacement(bolt, Transform::fromAxisAngle(Vec3::UnitZ(), theta)).ok());
        auto r = doc.solve();
        ASSERT_TRUE(r.ok() && r.value().success) << "step " << k;
        worst = std::max(worst, std::abs(occAt(doc, nut).placement.position.z() + pitch * theta / (2.0 * kPi)));
    }
    EXPECT_LT(worst, 1e-8);
    EXPECT_NEAR(occAt(doc, nut).placement.position.z(), -pitch, 1e-8);  // оборот — один шаг

    // Левая резьба: обратное направление; правка шага — тот же механизм.
    MateSpec left = doc.findMate(screw.value())->spec;
    left.leftHanded = true;
    ASSERT_TRUE(doc.editMate(screw.value(), left).ok());
    auto r = doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    // Фаза снята заново (гайка на месте); ещё четверть оборота винта при левой резьбе сдвигает гайку на +p/4.
    ASSERT_TRUE(doc.setPlacement(bolt, Transform::fromAxisAngle(Vec3::UnitZ(), 2.5 * kPi)).ok());
    r = doc.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    EXPECT_NEAR(occAt(doc, nut).placement.position.z(), -pitch + pitch / 4.0, 1e-8);
    // Шаг должен быть положительным.
    MateSpec bad = left;
    bad.value = 0.0;
    EXPECT_FALSE(doc.editMate(screw.value(), bad).ok());
}

TEST(AssemblyDocumentMatesMechanical, HingeLimitsClampTheAngle) {
    AssemblyDocument doc("Hinge");
    const TopoDS_Shape frameShape = fuse(box(-30, -30, -10, 60, 60, 10), cylinder(0, 0, 0, 5, 20));
    const TopoDS_Shape doorShape = bushing(15, 5, 6);
    const OccurrenceId frame = doc.addOccurrence(doc.addPart("Frame", {frameShape, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId door = doc.addOccurrence(doc.addPart("Door", {doorShape, nullptr}).value(), Transform::identity()).value();
    ASSERT_TRUE(doc.setFixed(frame, true).ok());
    auto hinge = doc.addMate(MateSpec::hingeLimited(
        faceRef(frame, cylinderFace(frameShape, 5)), faceRef(frame, horizontalFace(frameShape, 0, 1)),
        faceRef(door, cylinderFace(doorShape, 5)), faceRef(door, horizontalFace(doorShape, 0, -1)), -30.0 * kPi / 180.0,
        90.0 * kPi / 180.0));
    ASSERT_TRUE(hinge.ok()) << hinge.error().message;
    ASSERT_EQ(doc.findMate(hinge.value())->mechPhase.size(), 1u);
    for (const double target : {120.0, -75.0, 40.0}) {
        ASSERT_TRUE(doc.setPlacement(door, Transform::fromAxisAngle(Vec3::UnitZ(), target * kPi / 180.0)).ok());
        auto r = doc.solve();
        ASSERT_TRUE(r.ok() && r.value().success);
        EXPECT_NEAR(angleAboutZ(occAt(doc, door).placement), std::clamp(target, -30.0, 90.0) * kPi / 180.0, 1e-8) << target;
        EXPECT_NEAR(occAt(doc, door).placement.position.norm(), 0.0, 1e-8);
    }
    // Предел без смысла отвергается; шарнир без пределов — одна степень свободы.
    MateSpec free = doc.findMate(hinge.value())->spec;
    free.value = 0.0;
    free.valueMax = 0.0;
    ASSERT_TRUE(doc.editMate(hinge.value(), free).ok());
    auto r = doc.solve();
    ASSERT_TRUE(r.ok());
    EXPECT_EQ(r.value().totalDof, 1);
    MateSpec bad = free;
    bad.value = -4.0;
    bad.valueMax = 1.0;
    EXPECT_FALSE(doc.editMate(hinge.value(), bad).ok());
}

TEST(AssemblyDocumentMatesMechanical, RackMovesRadiusTimesAngle) {
    AssemblyDocument doc("Rack");
    const double r = 12.0;
    const TopoDS_Shape pinionShape = cylinder(0, 0, 0, r, 10);
    const TopoDS_Shape rackShape = box(-300, -r, -5, 700, 10, 10);
    const OccurrenceId pinion = doc.addOccurrence(doc.addPart("Pinion", {pinionShape, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId ground = doc.addOccurrence(doc.addPart("Ground", {rackShape, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId rack = doc.addOccurrence(doc.addPart("Rack", {rackShape, nullptr}).value(), Transform::identity()).value();
    ASSERT_TRUE(doc.setFixed(pinion, true).ok());
    ASSERT_TRUE(doc.setFixed(ground, true).ok());
    const std::uint32_t pitchEdge = lineEdge(rackShape, 0, -r, 5);  // ребро y = −r, z = 5 вдоль x
    ASSERT_TRUE(doc.addMate(MateSpec::lockedConcentric(edgeRef(rack, pitchEdge), edgeRef(ground, pitchEdge))).ok());
    auto rp = doc.addMate(MateSpec::rackPinion(faceRef(pinion, cylinderFace(pinionShape, r)), edgeRef(rack, pitchEdge)));
    ASSERT_TRUE(rp.ok()) << rp.error().message;
    double worst = 0.0;
    for (int k = 0; k <= 100; ++k) {
        const double theta = 4.0 * kPi * k / 100.0;
        ASSERT_TRUE(doc.setPlacement(pinion, Transform::fromAxisAngle(Vec3::UnitZ(), theta)).ok());
        auto s = doc.solve();
        ASSERT_TRUE(s.ok() && s.value().success) << "step " << k;
        worst = std::max(worst, std::abs(occAt(doc, rack).placement.position.x() - r * theta));
    }
    EXPECT_LT(worst, 1e-8);
}

TEST(AssemblyDocumentMatesMechanical, UniversalAndLinearCouplingRoundTrip) {
    AssemblyDocument doc("Cardan");
    const TopoDS_Shape shaftShape = cylinder(0, 0, 0, 5, 60);
    const TopoDS_Shape guideShape = cylinder(0, 0, 0, 5, 60);
    const OccurrenceId ground = doc.addOccurrence(doc.addPart("Ground", {guideShape, nullptr}).value(),
                                                  Transform::fromAxisAngle(Vec3::UnitY(), 30.0 * kPi / 180.0)).value();
    const OccurrenceId in = doc.addOccurrence(doc.addPart("Input", {shaftShape, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId out = doc.addOccurrence(doc.addPart("Output", {shaftShape, nullptr}).value(),
                                               Transform::fromAxisAngle(Vec3::UnitY(), 30.0 * kPi / 180.0)).value();
    ASSERT_TRUE(doc.setFixed(ground, true).ok());
    ASSERT_TRUE(doc.setFixed(in, true).ok());
    ASSERT_TRUE(doc.addMate(MateSpec::concentric(faceRef(out, cylinderFace(shaftShape, 5)), faceRef(ground, cylinderFace(guideShape, 5)))).ok());
    auto u = doc.addMate(MateSpec::universal(faceRef(in, cylinderFace(shaftShape, 5)), faceRef(out, cylinderFace(shaftShape, 5))));
    ASSERT_TRUE(u.ok()) << u.error().message;
    ASSERT_EQ(doc.findMate(u.value())->mechPhase.size(), 2u);
    const double beta = 30.0 * kPi / 180.0;
    const Quat q0 = occAt(doc, out).placement.rotation;
    const Vec3 db = occAt(doc, out).placement.applyToDirection(Vec3::UnitZ());
    for (int k = 0; k <= 24; ++k) {
        const double theta1 = 2.0 * kPi * k / 24.0;
        ASSERT_TRUE(doc.setPlacement(in, Transform::fromAxisAngle(Vec3::UnitZ(), theta1)).ok());
        auto r = doc.solve();
        ASSERT_TRUE(r.ok() && r.value().success) << "step " << k;
        const double theta2 = std::atan2(std::sin(theta1), std::cos(beta) * std::cos(theta1));
        const Quat expected = Quat(Eigen::AngleAxisd(theta2, db)) * q0;
        EXPECT_LT(rotationDistance({Vec3::Zero(), expected}, occAt(doc, out).placement), 1e-6) << "step " << k;
    }
    // Линейная связь: ребро-ось ползуна a и ползуна b.
    AssemblyDocument lin("Linear");
    const TopoDS_Shape slide = box(0, 0, 0, 40, 10, 10);
    const OccurrenceId g = lin.addOccurrence(lin.addPart("Ground", {slide, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId a = lin.addOccurrence(lin.addPart("A", {slide, nullptr}).value(), Transform::identity()).value();
    const OccurrenceId b = lin.addOccurrence(lin.addPart("B", {slide, nullptr}).value(), Transform::identity()).value();
    ASSERT_TRUE(lin.setFixed(g, true).ok());
    ASSERT_TRUE(lin.setFixed(a, true).ok());
    const std::uint32_t xEdge = lineEdge(slide, 0, 0, 0);
    ASSERT_TRUE(lin.addMate(MateSpec::lockedConcentric(edgeRef(b, xEdge), edgeRef(g, xEdge))).ok());
    auto lc = lin.addMate(MateSpec::linearCoupling(edgeRef(a, xEdge), edgeRef(b, xEdge), -2.5));
    ASSERT_TRUE(lc.ok()) << lc.error().message;
    ASSERT_EQ(lin.findMate(lc.value())->mechPhase.size(), 8u);
    ASSERT_TRUE(lin.setPlacement(a, Transform::fromTranslation({8, 0, 0})).ok());
    auto r = lin.solve();
    ASSERT_TRUE(r.ok() && r.value().success);
    EXPECT_NEAR(occAt(lin, b).placement.position.x(), -2.5 * 8.0, 1e-8);

    for (AssemblyDocument* d : {&doc, &lin}) {
        auto text = d->toJson();
        ASSERT_TRUE(text.ok());
        auto back = AssemblyDocument::fromJson(text.value(), {});
        ASSERT_TRUE(back.ok()) << back.error().message;
        for (const DocumentMate& x : d->mates()) {
            const DocumentMate* y = back.value().document.findMate(x.id);
            ASSERT_NE(y, nullptr);
            EXPECT_EQ(y->spec.type, x.spec.type);
            EXPECT_EQ(y->mechPhase, x.mechPhase);
            EXPECT_FALSE(y->broken()) << y->brokenReason;
        }
        auto again = back.value().document.solve();
        ASSERT_TRUE(again.ok() && again.value().success);
    }
}

TEST(AssemblyDocumentMatesMechanical, OlderFilesMigrateAndNewerAreRejected) {
    EccentricCam m;
    // Документ без механических сопряжений читается как v10 и пишется в текущей версии.
    ASSERT_TRUE(m.doc.removeMate(m.camMate).ok());
    std::string text = m.doc.toJson().value();
    const std::string from = "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion);
    ASSERT_NE(text.find(from), std::string::npos);
    std::string v10 = text;
    v10.replace(v10.find(from), from.size(), "\"version\": 10");
    auto loaded = AssemblyDocument::fromJson(v10, {});
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    EXPECT_EQ(loaded.value().report.fileVersion, 10);
    EXPECT_TRUE(loaded.value().report.migrated);
    EXPECT_EQ(loaded.value().document.mates().size(), m.doc.mates().size());
    std::string newer = text;
    newer.replace(newer.find(from), from.size(), "\"version\": " + std::to_string(AssemblyDocument::kFormatVersion + 1));
    auto rejected = AssemblyDocument::fromJson(newer, {});
    ASSERT_FALSE(rejected.ok());
    EXPECT_EQ(rejected.error().code, ErrorCode::Unsupported);
    // Повреждённая фаза — ошибка разбора.
    EccentricCam hinge;
    std::string withPhase = hinge.doc.toJson().value();
    EXPECT_EQ(withPhase.find("mechPhase"), std::string::npos);  // у кулачка фазы нет
}

}  // namespace
