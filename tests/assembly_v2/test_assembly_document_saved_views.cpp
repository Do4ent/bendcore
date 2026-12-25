// Сохранённые сечения и измерения сборки (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 15):
// измерение между гранями двух вхождений хранит путь и имя элемента, следует за перемещением
// компонента и за изменением размера детали (перезагрузка источника), при удалении компонента
// становится висячим с причиной и последним значением; сечения и измерения отменяются через
// AssemblyHistory::apply, сохраняются в файле v5 и читаются обратно; файл без этих полей
// (v4) читается как раньше, ссылка на исчезнувшее вхождение в файле — висячее измерение.

#include "assembly_document_helpers.hpp"
#include "../modeling/modeling_document_test_util.hpp"

#include <bendcore/assembly_v2/history.hpp>
#include <bendcore/modeling/part_features.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace bendcore::assembly_v2;
using namespace bendcore::assembly_v2::testing;
namespace fs = std::filesystem;
namespace m = bendcore::modeling;
namespace tu = bendcore::modeling::testutil;
using nlohmann::json;

namespace {

std::string plateText(double w) {
    m::PartDocument doc(m::partRegistry());
    tu::setVar(doc, "W", w);
    tu::add(doc, {"Box", "Body", "", {{"length", "W"}, {"width", "40"}, {"height", "20"}}, {}, {}, false});
    EXPECT_TRUE(doc.rebuild().failed.empty());
    return doc.toJson().value();
}

// Плоская грань с наружной нормалью (nx, 0, 0), лежащая в x = level.
std::uint32_t sideFace(const TopoDS_Shape& shape, double level, double nx) {
    auto i = findFace(shape, [&](const BRepAdaptor_Surface& s, const TopoDS_Face& f) {
        if (s.GetType() != GeomAbs_Plane) return false;
        const gp_Ax3 a = s.Plane().Position();
        gp_Dir n = a.XDirection().Crossed(a.YDirection());
        if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
        return std::abs(a.Location().X() - level) < 1e-9 && std::abs(n.X() - nx) < 1e-9;
    });
    EXPECT_TRUE(i.has_value()) << "no planar face x=" << level;
    return i.value_or(0);
}

struct Scene {
    fs::path dir;
    PartResolver resolver;
    AssemblyDocument doc{"Saved views"};
    DefinitionId plate = 0;
    OccurrenceId a = 0, b = 0;

    explicit Scene(const std::string& name) {
        dir = fs::path(BENDCORE_ASSEMBLY_TEST_TMP) / name;
        fs::remove_all(dir);
        fs::create_directories(dir);
        write(60);
        resolver = filePartResolver(m::partRegistry(), dir.string());
        plate = doc.addPartFromSource("Plate", "plate.json", resolver).value();
        a = doc.addOccurrence(plate, Transform::identity()).value();
        b = doc.addOccurrence(plate, Transform::fromTranslation(Vec3(100, 0, 0))).value();
    }
    ~Scene() { fs::remove_all(dir); }
    void write(double w) { std::ofstream(dir / "plate.json") << plateText(w); }
    const TopoDS_Shape& shape() const { return doc.definition(plate).shape; }
    // +X грань первого и -X грань второго вхождения: расстояние между ними — зазор.
    GeometryRef gapA() const { return faceRef(a, sideFace(shape(), 60, 1)); }
    GeometryRef gapB() const { return faceRef(b, sideFace(shape(), 0, -1)); }
    std::string path(const char* file) const { return (dir / file).string(); }
};

}  // namespace

TEST(AssemblySavedViews, MeasurementFollowsTheModel) {
    Scene s("saved_views_follow");
    ASSERT_NE(s.doc.definition(s.plate).elementMap, nullptr);
    auto id = s.doc.addMeasurement(m::MeasurementType::Distance, s.gapA(), s.gapB(), "Gap");
    ASSERT_TRUE(id.ok()) << id.error().message;
    ASSERT_TRUE(s.doc.addMeasurement(m::MeasurementType::Area, faceRef(s.a, sideFace(s.shape(), 60, 1))).ok());
    {
        auto list = s.doc.measurements();
        ASSERT_EQ(list.size(), 2u);
        EXPECT_EQ(list[0].saved.label, "Gap");
        EXPECT_FALSE(list[0].dangling) << list[0].reason;
        EXPECT_NEAR(list[0].value, 40.0, 1e-6);
        EXPECT_NEAR(list[1].value, 40.0 * 20.0, 1e-6);
        EXPECT_EQ(list[1].unit, "mm2");
        // Ссылка хранит имя элемента карты, а не индекс.
        EXPECT_FALSE(list[0].saved.a.element.name.empty());
        EXPECT_FALSE(list[0].saved.a.element.index.has_value());
        // Точки — в мировых координатах: вторая на грани второго вхождения (x = 100).
        ASSERT_EQ(list[0].points.size(), 2u);
        EXPECT_NEAR(list[0].points[1][0], 100.0, 1e-6);
    }
    // Компонент сдвинут.
    ASSERT_TRUE(s.doc.setPlacement(s.b, Transform::fromTranslation(Vec3(130, 0, 0))).ok());
    EXPECT_NEAR(s.doc.measurements()[0].value, 70.0, 1e-6);
    // Размер детали изменён в источнике: ширина 80, зазор 130 - 80, площадь грани 40 x 20 прежняя.
    s.write(80);
    auto rep = s.doc.reloadPart(s.plate, s.resolver);
    ASSERT_TRUE(rep.ok()) << rep.error().message;
    auto list = s.doc.measurements();
    EXPECT_FALSE(list[0].dangling) << list[0].reason;
    EXPECT_NEAR(list[0].value, 50.0, 1e-6);
    EXPECT_NEAR(list[1].value, 40.0 * 20.0, 1e-6);
    EXPECT_NEAR(list[0].points[0][0], 80.0, 1e-6);
}

TEST(AssemblySavedViews, DanglingWhenTheComponentIsGoneAndUndo) {
    Scene s("saved_views_dangling");
    const GeometryRef a = s.gapA(), b = s.gapB();
    AssemblyHistory history(std::move(s.doc));
    ASSERT_TRUE(history.apply("Measure", [&](AssemblyDocument& d) { return d.addMeasurement(m::MeasurementType::Distance, a, b, "Gap").ok() ? Status(std::monostate{}) : Status::failure(bendcore::kernel::ErrorCode::InvalidInput, "refused"); }).ok());
    EXPECT_EQ(history.undoLabel(), "Measure");
    ASSERT_TRUE(history.moveComponent(s.b, Transform::fromTranslation(Vec3(110, 0, 0))).ok());
    EXPECT_NEAR(history.document().measurements()[0].value, 50.0, 1e-6);  // the last value found is read here
    ASSERT_TRUE(history.removeComponent(s.b).ok());
    auto list = history.document().measurements();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_TRUE(list[0].dangling);
    EXPECT_NE(list[0].reason.find("element B"), std::string::npos) << list[0].reason;
    EXPECT_NEAR(list[0].value, 50.0, 1e-6) << "последнее найденное значение сохраняется";
    // Файл с висячим измерением читается, оно остаётся висячим.
    auto text = history.document().toJson({false, 1});
    ASSERT_TRUE(text.ok()) << text.error().message;
    std::ofstream(s.dir / "dangling.json") << text.value();
    auto loaded = AssemblyDocument::loadFile(s.path("dangling.json"), m::partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    auto l = loaded.value().document.measurements();
    ASSERT_EQ(l.size(), 1u);
    EXPECT_TRUE(l[0].dangling);
    EXPECT_NEAR(l[0].value, 50.0, 1e-6);
    // Отмена возвращает компонент, измерение снова найдено.
    ASSERT_TRUE(history.undo().ok());
    list = history.document().measurements();
    EXPECT_FALSE(list[0].dangling) << list[0].reason;
    EXPECT_NEAR(list[0].value, 50.0, 1e-6);
    ASSERT_TRUE(history.undo().ok());  // the move
    EXPECT_NEAR(history.document().measurements()[0].value, 40.0, 1e-6);
    ASSERT_TRUE(history.undo().ok());
    EXPECT_TRUE(history.document().measurements().empty());
    ASSERT_TRUE(history.redo().ok());
    EXPECT_EQ(history.document().measurements().size(), 1u);
}

TEST(AssemblySavedViews, InvalidMeasurementsAreRefused) {
    Scene s("saved_views_invalid");
    EXPECT_FALSE(s.doc.addMeasurement(m::MeasurementType::Distance, s.gapA()).ok());
    EXPECT_FALSE(s.doc.addMeasurement(m::MeasurementType::Length, s.gapA()).ok());  // у грани нет длины
    EXPECT_FALSE(s.doc.addMeasurement(m::MeasurementType::Area, faceRef(999, 0)).ok());
    EXPECT_FALSE(s.doc.addMeasurement(m::MeasurementType::Area, faceRef(s.a, 9999)).ok());
    EXPECT_TRUE(s.doc.measurements().empty());
    EXPECT_FALSE(s.doc.removeMeasurement("Measure001").ok());
}

TEST(AssemblySavedViews, SectionsEditUndoAndFile) {
    Scene s("saved_views_sections");
    AssemblyHistory history(std::move(s.doc));
    m::SavedSection x;
    x.axis = m::SectionAxis::X;
    x.offset = 45;
    std::string id;
    ASSERT_TRUE(history.apply("Section", [&](AssemblyDocument& d) -> Status {
        auto r = d.addSection(x);
        if (!r) return r.error();
        id = r.value();
        return std::monostate{};
    }).ok());
    EXPECT_EQ(id, "Section001");
    m::SavedSection bad;
    bad.axis = m::SectionAxis::Datum;
    AssemblyDocument scratch("scratch");
    EXPECT_FALSE(scratch.addSection(bad).ok()) << "a datum plane is a part feature: no such plane in an assembly";
    bad.axis = m::SectionAxis::Y;
    bad.offset = std::nan("");
    EXPECT_FALSE(scratch.addSection(bad).ok());
    auto plane = history.document().sectionPlane(id);
    ASSERT_TRUE(plane.ok());
    EXPECT_DOUBLE_EQ(plane.value().origin[0], 45.0);
    EXPECT_DOUBLE_EQ(plane.value().normal[0], 1.0);

    m::SavedSection e = x;
    e.axis = m::SectionAxis::Z;
    e.offset = 10;
    e.flip = true;
    e.visible = false;
    e.name = "Горизонтальный";
    ASSERT_TRUE(history.apply("Edit section", [&](AssemblyDocument& d) { return d.editSection(id, e); }).ok());
    EXPECT_DOUBLE_EQ(history.document().sectionPlane(id).value().normal[2], -1.0);

    auto text = history.document().toJson({false, 1});
    ASSERT_TRUE(text.ok());
    json j = json::parse(text.value());
    EXPECT_EQ(j.at("version"), AssemblyDocument::kFormatVersion);
    ASSERT_EQ(j.at("sections").size(), 1u);
    EXPECT_EQ(j.at("sections")[0].at("plane"), "Z");
    std::ofstream(s.dir / "sections.json") << text.value();
    auto loaded = AssemblyDocument::loadFile(s.path("sections.json"), m::partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    ASSERT_EQ(loaded.value().document.sections().size(), 1u);
    const m::SavedSection& l = loaded.value().document.sections()[0];
    EXPECT_EQ(l.name, "Горизонтальный");
    EXPECT_TRUE(l.flip);
    EXPECT_FALSE(l.visible);
    EXPECT_DOUBLE_EQ(l.offset, 10.0);

    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().sections()[0].axis, m::SectionAxis::X);
    ASSERT_TRUE(history.apply("Remove section", [&](AssemblyDocument& d) { return d.removeSection(id); }).ok());
    EXPECT_TRUE(history.document().sections().empty());
    ASSERT_TRUE(history.undo().ok());
    EXPECT_EQ(history.document().sections().size(), 1u);
}

TEST(AssemblySavedViews, FileRoundTripAndOldFile) {
    Scene s("saved_views_file");
    // Без сохранённого — текущая версия всё равно (kFormatVersion), полей нет.
    {
        json j = json::parse(s.doc.toJson({false, 1}).value());
        EXPECT_FALSE(j.contains("sections"));
        EXPECT_FALSE(j.contains("measurements"));
    }
    ASSERT_TRUE(s.doc.addMeasurement(m::MeasurementType::Distance, s.gapA(), s.gapB(), "Gap").ok());
    ASSERT_TRUE(s.doc.addMeasurement(m::MeasurementType::Area, faceRef(s.a, sideFace(s.shape(), 60, 1)), {}, "Side").ok());
    const std::string text = s.doc.toJson({false, 1}).value();
    json j = json::parse(text);
    ASSERT_EQ(j.at("measurements").size(), 2u);
    EXPECT_EQ(j.at("measurements")[0].at("type"), "distance");
    EXPECT_EQ(j.at("measurements")[0].at("a").at("path"), json::array({s.a}));
    std::ofstream(s.dir / "asm.json") << text;
    auto loaded = AssemblyDocument::loadFile(s.path("asm.json"), m::partRegistry());
    ASSERT_TRUE(loaded.ok()) << loaded.error().message;
    AssemblyDocument& d = loaded.value().document;
    EXPECT_EQ(loaded.value().report.fileVersion, AssemblyDocument::kFormatVersion);
    auto list = d.measurements();
    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(list[0].saved.label, "Gap");
    EXPECT_NEAR(list[0].value, 40.0, 1e-6);
    EXPECT_NEAR(list[1].value, 800.0, 1e-6);
    EXPECT_FALSE(list[0].dangling) << list[0].reason;
    // Файл записывается тем же текстом.
    EXPECT_EQ(d.toJson({false, 1}).value(), text);

    // Файл v4 без полей читается как раньше.
    json old = j;
    old.erase("measurements");
    // A file of that age has none of the keys of later formats (the hash of the source of a part, v36).
    for (auto& d : old["definitions"]) d.erase("sourceHash");
    old["version"] = 4;
    std::ofstream(s.dir / "old.json") << old.dump();
    auto o = AssemblyDocument::loadFile(s.path("old.json"), m::partRegistry());
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().report.migrated);
    EXPECT_TRUE(o.value().document.measurements().empty());
    EXPECT_TRUE(o.value().document.sections().empty());

    // Путь к вхождению, которого нет в файле: измерение висячее, файл читается.
    json lost = j;
    lost["measurements"][0]["a"]["path"] = json::array({777});
    std::ofstream(s.dir / "lost.json") << lost.dump();
    auto l = AssemblyDocument::loadFile(s.path("lost.json"), m::partRegistry());
    ASSERT_TRUE(l.ok()) << l.error().message;
    auto ll = l.value().document.measurements();
    ASSERT_EQ(ll.size(), 2u);
    EXPECT_TRUE(ll[0].dangling);
    EXPECT_NEAR(ll[0].value, 40.0, 1e-6);
    EXPECT_FALSE(ll[1].dangling);

    // Неверный тип — ошибка загрузки с именем.
    json broken = j;
    broken["measurements"][0]["type"] = "perimeter";
    std::ofstream(s.dir / "broken.json") << broken.dump();
    auto b = AssemblyDocument::loadFile(s.path("broken.json"), m::partRegistry());
    ASSERT_FALSE(b.ok());
    EXPECT_NE(b.error().message.find("perimeter"), std::string::npos);
}
