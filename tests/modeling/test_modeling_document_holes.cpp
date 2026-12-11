// Мастер отверстий в документе детали (этап A4): HoleWizard, SteppedHole, CosmeticThread.
// Каждая модель перестраивается при изменении размеров; объёмы сверяются с формулой по числам
// таблиц, введённым в тесте вручную. Именованные грани отверстия переживают перестроение
// (на них ссылается косметическая резьба), файл v11 читается и перестраивается, подавление,
// откат, конфигурации и ошибки.

#include "modeling_document_test_util.hpp"
#include "reference_parts.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <map>

using namespace bendcore::modeling;
using namespace bendcore::modeling::testutil;
using nlohmann::json;
using namespace bendcore::modeling::refparts;

namespace {

double cyl(double d, double h) { return kPi * d * d / 4.0 * h; }
double cone(double r0, double r1, double h) { return kPi * h / 3.0 * (r0 * r0 + r0 * r1 + r1 * r1); }

// Брусок L x W x H: переменные L, W, H.
struct Plate {
    PartDocument doc{partRegistry()};
    TopoReference top;

    Plate(double l = 60, double w = 50, double h = 20) {
        setVar(doc, "L", l);
        setVar(doc, "W", w);
        setVar(doc, "H", h);
        add(doc, {"Box", "Body", "", {{"length", "L"}, {"width", "W"}, {"height", "H"}}, {}, {}, false});
        NamedShape s = built(doc);
        top = refTo(s, planarFace(s.shape(), gp::DZ(), h));
    }
    double vol() const { return volume(doc.finalShape().shape()); }
    FeatureSpec wizard(const std::string& id, std::map<std::string, std::string> params, std::map<std::string, std::string> options) const {
        FeatureSpec s{"HoleWizard", id, "", std::move(params), {{"face", {top}}}, std::move(options), false};
        return s;
    }
};

}  // namespace

TEST(DocumentHoles, ClearanceCounterboreFollowsDimensionsAndKeepsReferences) {
    Plate p;
    // M8 ряд 2 ГОСТ 11284: Ø9; цековка M8 ГОСТ 12876: Ø15 x 9; сквозное по центру верхней грани.
    add(p.doc, p.wizard("Fix", {{"thread", "8"}, {"x", "L / 2"}, {"y", "W / 2"}, {"z", "H"}},
                        {{"kind", "clearance"}, {"head", "counterbore"}, {"clearanceRow", "2"}, {"end", "through"}}));
    NamedShape s = built(p.doc);
    ASSERT_EQ(info(p.doc, "Fix").state, FeatureState::Ok) << messages(info(p.doc, "Fix"));
    EXPECT_NEAR(p.vol(), 60.0 * 50 * 20 - kPi * (4.5 * 4.5 * 20 + (7.5 * 7.5 - 4.5 * 4.5) * 9), 1e-5);
    // Косметическая резьба M10 ссылается на стенку по её имени.
    const auto wall = s.find(ElementKind::Face, "Fix:Wall");
    ASSERT_TRUE(wall.has_value());
    add(p.doc, {"CosmeticThread", "Cosm", "", {{"thread", "10"}}, {{"faces", {refTo(s, s.element(ElementKind::Face, *wall))}}}, {}, false});

    const std::vector<std::map<std::string, double>> scenarios = {{{"L", 60}, {"W", 50}, {"H", 20}}, {{"L", 90}, {"W", 40}, {"H", 30}},
                                                                  {{"L", 50}, {"W", 70}, {"H", 25}}, {{"L", 60}, {"W", 50}, {"H", 20}}};
    for (const auto& v : scenarios) {
        for (const auto& [n, x] : v) setVar(p.doc, n, x);
        const NamedShape cur = built(p.doc);
        const double L = v.at("L"), W = v.at("W"), H = v.at("H");
        EXPECT_EQ(info(p.doc, "Fix").state, FeatureState::Ok);
        ASSERT_EQ(info(p.doc, "Cosm").state, FeatureState::Ok) << messages(info(p.doc, "Cosm"));
        EXPECT_NEAR(volume(cur.shape()), L * W * H - kPi * (4.5 * 4.5 * H + (7.5 * 7.5 - 4.5 * 4.5) * 9), 1e-5) << L << " " << W << " " << H;
        EXPECT_TRUE(hasCylinder(cur.shape(), 4.5, 2, L / 2, W / 2));
        EXPECT_TRUE(hasCylinder(cur.shape(), 7.5, 2, L / 2, W / 2));
        const auto threads = threadsOf(cur);
        ASSERT_EQ(threads.size(), 1u);
        EXPECT_EQ(threads.front().name, "Fix:Wall");
        EXPECT_EQ(threads.front().thread.designation, "M10");
        EXPECT_NEAR(threads.front().thread.length, H - 9, 1e-9) << "wall below the counterbore";
        EXPECT_NEAR(threads.front().thread.drill, 9.0, 1e-12);
        EXPECT_FALSE(threads.front().thread.internal == false);
    }
    // Другой размер крепежа: M12 ряд 3 -> Ø15, цековка Ø20 x 13 (параметры вводятся выражением).
    ASSERT_TRUE(p.doc.setParameter("Fix", "thread", "12").ok());
    ASSERT_TRUE(p.doc.setOption("Fix", "clearanceRow", "3").ok());
    ASSERT_TRUE(p.doc.setParameter("Cosm", "thread", "16").ok());  // стенка Ø15 теперь под резьбу M16
    built(p.doc);
    EXPECT_NEAR(p.vol(), 60.0 * 50 * 20 - kPi * (7.5 * 7.5 * 20 + (10.0 * 10.0 - 7.5 * 7.5) * 13), 1e-5);
    // Свободный ввод: те же размеры вручную.
    ASSERT_TRUE(p.doc.setOption("Fix", "source", "free").ok());
    ASSERT_TRUE(p.doc.setParameter("Fix", "diameter", "15").ok());
    ASSERT_TRUE(p.doc.setParameter("Fix", "cbDiameter", "20").ok());
    ASSERT_TRUE(p.doc.setParameter("Fix", "cbDepth", "13").ok());
    built(p.doc);
    EXPECT_NEAR(p.vol(), 60.0 * 50 * 20 - kPi * (7.5 * 7.5 * 20 + (10.0 * 10.0 - 7.5 * 7.5) * 13), 1e-5);
}

TEST(DocumentHoles, SizeOutsideTheSeriesIsAnError) {
    Plate p;
    add(p.doc, p.wizard("Bad", {{"thread", "7"}, {"x", "30"}, {"y", "25"}, {"z", "H"}}, {{"kind", "clearance"}}));
    p.doc.rebuild();
    const FeatureInfo f = info(p.doc, "Bad");
    ASSERT_EQ(f.state, FeatureState::Error);
    EXPECT_NE(messages(f).find("is not in GOST 11284"), std::string::npos) << messages(f);
    EXPECT_NE(messages(f).find("M6"), std::string::npos) << "the series is listed: " << messages(f);
    // Пин вне ряда, коническая резьба вне ряда.
    add(p.doc, p.wizard("Pin", {{"pinDiameter", "7"}, {"x", "30"}, {"y", "25"}, {"z", "H"}}, {{"kind", "pin"}}));
    add(p.doc, p.wizard("Rc", {{"x", "30"}, {"y", "25"}, {"z", "H"}}, {{"kind", "tapped"}, {"threadStandard", "pipeTaper"}, {"size", "5/8"}}));
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Pin").state, FeatureState::Error);
    EXPECT_NE(messages(info(p.doc, "Pin")).find("available"), std::string::npos);
    EXPECT_EQ(info(p.doc, "Rc").state, FeatureState::Error);
    EXPECT_NE(messages(info(p.doc, "Rc")).find("1/16"), std::string::npos);
}

TEST(DocumentHoles, SketchPointsMakeManyTappedHolesInOneOperation) {
    Plate p;
    SketchBuilder pts;
    pts.point("10", "10", true);
    pts.point("L - 10", "10", true);
    pts.point("L / 2", "W - 10", true);
    add(p.doc, faceSketch("Pts", p.top, "0", "0", "H", pts.build()));
    // Трубная резьба G1/4 (ГОСТ 6357): сверло d1 = 11,445, длина резьбы 8, глубина 8 + 3 P (P = 25,4 / 19).
    FeatureSpec tap = p.wizard("Tap", {{"threadLength", "8"}}, {{"kind", "tapped"}, {"threadStandard", "pipeG"}, {"size", "1/4"},
                                                                {"end", "blind"}, {"drillPoint", "false"}});
    tap.links = {{"sketch", "Pts"}};
    add(p.doc, tap);
    const double depth = 8 + 3 * 25.4 / 19.0;
    for (const auto& [l, w] : std::vector<std::pair<double, double>>{{60, 50}, {80, 40}, {70, 60}}) {
        setVar(p.doc, "L", l);
        setVar(p.doc, "W", w);
        const NamedShape s = built(p.doc);
        ASSERT_EQ(info(p.doc, "Tap").state, FeatureState::Ok) << messages(info(p.doc, "Tap"));
        EXPECT_NEAR(volume(s.shape()), l * w * 20 - 3 * cyl(11.445, depth), 1e-4) << l << "x" << w;
        const double r = 11.445 / 2;
        EXPECT_TRUE(hasCylinder(s.shape(), r, 2, 10, 10));
        EXPECT_TRUE(hasCylinder(s.shape(), r, 2, l - 10, 10));
        EXPECT_TRUE(hasCylinder(s.shape(), r, 2, l / 2, w - 10));
        const auto threads = threadsOf(s);
        ASSERT_EQ(threads.size(), 3u);
        for (const auto& t : threads) {
            EXPECT_EQ(t.thread.designation, "G1/4");
            EXPECT_EQ(t.thread.standard, "GOST 6357");
            EXPECT_NEAR(t.thread.length, 8.0, 1e-12);
        }
        EXPECT_TRUE(s.find(ElementKind::Face, "Tap:H1.Wall").has_value());
        EXPECT_TRUE(s.find(ElementKind::Face, "Tap:H3.Wall").has_value());
    }
}

TEST(DocumentHoles, TaperedThreadsOfEveryStandardAndAPattern) {
    struct Case {
        const char* standard;
        const char* size;
        const char* thread;
        const char* designation;
        const char* gost;
        double drill, taper, pitch;
    };
    // d1 у входа: G1/2 18,631; Rc1/2 18,631; MK12x1.5 10,376 (12 - 1,0825 * 1,5); K1/2 18,3205.
    const std::vector<Case> cases = {{"pipeG", "1/2", "10", "G1/2", "GOST 6357", 18.631, 0.0, 25.4 / 14},
                                     {"pipeTaper", "1/2", "10", "Rc1/2", "GOST 6211", 18.631, 1.0 / 16, 25.4 / 14},
                                     {"metricTaper", "1/2", "12", "MK12x1.5", "GOST 25229", 12 - 1.082532 * 1.5, 1.0 / 16, 1.5},
                                     {"inchTaper", "1/2", "10", "K1/2", "GOST 6111", 18.3205, 1.0 / 16, 25.4 / 14}};
    for (const Case& c : cases) {
        Plate p(100, 60, 40);
        add(p.doc, p.wizard("Port", {{"thread", c.thread}, {"threadLength", "12"}, {"x", "25"}, {"y", "30"}, {"z", "H"}},
                            {{"kind", "tapped"}, {"threadStandard", c.standard}, {"size", c.size}, {"end", "blind"}, {"drillPoint", "false"}}));
        add(p.doc, {"LinearPattern", "Row", "", {{"count1", "2"}, {"spacing1", "50"}}, {}, {{"direction1", "X"}}, false, {{"feature", "Port"}}});
        const NamedShape s = built(p.doc);
        ASSERT_EQ(info(p.doc, "Port").state, FeatureState::Ok) << c.standard << " " << messages(info(p.doc, "Port"));
        ASSERT_EQ(info(p.doc, "Row").state, FeatureState::Ok) << messages(info(p.doc, "Row"));
        const double d = 12 + 3 * c.pitch;
        const double r0 = c.drill / 2, r1 = r0 - c.taper * d / 2;
        const double one = c.taper == 0 ? cyl(c.drill, d) : cone(r0, r1, d);
        EXPECT_NEAR(volume(s.shape()), 100.0 * 60 * 40 - 2 * one, 2e-4 * one) << c.standard;
        const auto threads = threadsOf(s);
        ASSERT_EQ(threads.size(), 2u) << c.standard << ": thread attributes pass to the pattern copy";
        for (const auto& t : threads) {
            EXPECT_EQ(t.thread.designation, c.designation);
            EXPECT_EQ(t.thread.standard, c.gost);
            EXPECT_NEAR(t.thread.taper, c.taper, 1e-12);
            EXPECT_NEAR(t.thread.drill, c.drill, 5e-4);
        }
        std::vector<double> xs;
        for (const auto& t : threads) xs.push_back(t.thread.entry.X());
        std::sort(xs.begin(), xs.end());
        EXPECT_NEAR(xs[0], 25, 1e-9);
        EXPECT_NEAR(xs[1], 75, 1e-9);
    }
}

TEST(DocumentHoles, MetricTappedThroughWizardMatchesThreadedHole) {
    Plate p;
    add(p.doc, p.wizard("Tap", {{"thread", "10"}, {"pitch", "1.25"}, {"threadLength", "12"}, {"x", "20"}, {"y", "25"}, {"z", "H"}},
                        {{"kind", "tapped"}, {"end", "blind"}, {"drillPoint", "false"}, {"hand", "left"}}));
    p.doc.rebuild();
    ASSERT_EQ(info(p.doc, "Tap").state, FeatureState::Ok) << messages(info(p.doc, "Tap"));
    // Сверло D - P = 8,75, глубина 12 + 3 * 1,25.
    EXPECT_NEAR(p.vol(), 60.0 * 50 * 20 - cyl(8.75, 12 + 3.75), 1e-5);
    const auto t = threadsOf(p.doc.finalShape());
    ASSERT_EQ(t.size(), 1u);
    EXPECT_EQ(t.front().thread.designation, "M10x1.25LH");
    EXPECT_EQ(t.front().thread.standard, "ISO 261");
}

TEST(DocumentHoles, PinConicalAndSteppedHoles) {
    Plate p(80, 60, 40);
    // Штифт ISO 2338 Ø8: отверстие Ø8 глубиной 12 с плоским дном.
    add(p.doc, p.wizard("Pin", {{"pinDiameter", "8"}, {"depth", "12"}, {"x", "20"}, {"y", "20"}, {"z", "H"}},
                        {{"kind", "pin"}, {"pinStandard", "ISO 2338"}, {"end", "blind"}, {"drillPoint", "false"}}));
    // Коническое 1:50 тремя способами: по конусности, по диаметру на глубине, по углу.
    const double fullAngle = 2.0 * std::atan(0.01) * 180.0 / kPi;
    add(p.doc, p.wizard("ConeRatio", {{"diameter", "10"}, {"depth", "30"}, {"taperRatio", "0.02"}, {"x", "60"}, {"y", "15"}, {"z", "H"}},
                        {{"kind", "conical"}, {"end", "blind"}, {"drillPoint", "false"}, {"taperBy", "ratio"}}));
    add(p.doc, p.wizard("ConeEnd", {{"diameter", "10"}, {"depth", "30"}, {"endDiameter", "9.4"}, {"x", "60"}, {"y", "30"}, {"z", "H"}},
                        {{"kind", "conical"}, {"end", "blind"}, {"drillPoint", "false"}, {"taperBy", "endDiameter"}}));
    add(p.doc, p.wizard("ConeAngle", {{"diameter", "10"}, {"depth", "30"}, {"taperAngle", num(fullAngle)}, {"x", "60"}, {"y", "45"}, {"z", "H"}},
                        {{"kind", "conical"}, {"end", "blind"}, {"drillPoint", "false"}, {"taperBy", "angle"}}));
    FeatureSpec st{"SteppedHole", "Steps", "", {{"stepCount", "5"}, {"x", "30"}, {"y", "40"}, {"z", "H"},
                                                {"step1Diameter", "16"}, {"step1Length", "4"}, {"step2Diameter", "14"}, {"step2Length", "5"},
                                                {"step3Diameter", "12"}, {"step3Length", "6"}, {"step4Diameter", "8"}, {"step4Length", "7"},
                                                {"step5Diameter", "4"}, {"step5Length", "9"}},
                   {{"face", {p.top}}}, {{"end", "blind"}, {"drillPoint", "false"}}, false};
    add(p.doc, st);
    const NamedShape s = built(p.doc);
    for (const char* id : {"Pin", "ConeRatio", "ConeEnd", "ConeAngle", "Steps"})
        ASSERT_EQ(info(p.doc, id).state, FeatureState::Ok) << id << ": " << messages(info(p.doc, id));
    const double coneVolume = cone(5.0, 4.7, 30);
    const double steps = cyl(16, 4) + cyl(14, 5) + cyl(12, 6) + cyl(8, 7) + cyl(4, 9);
    EXPECT_NEAR(volume(s.shape()), 80.0 * 60 * 40 - cyl(8, 12) - 3 * coneVolume - steps, 1e-4);
    EXPECT_TRUE(s.find(ElementKind::Face, "Steps:Step5Wall").has_value());
    EXPECT_TRUE(s.find(ElementKind::Face, "Steps:Step3Floor").has_value());
    // Изменение числа ступеней и размера: три ступени, затем сквозное с последней ступенью насквозь.
    ASSERT_TRUE(p.doc.setParameter("Steps", "stepCount", "3").ok());
    built(p.doc);
    EXPECT_NEAR(p.vol(), 80.0 * 60 * 40 - cyl(8, 12) - 3 * coneVolume - (cyl(16, 4) + cyl(14, 5) + cyl(12, 6)), 1e-4);
    ASSERT_TRUE(p.doc.setOption("Steps", "end", "through").ok());
    ASSERT_TRUE(p.doc.setParameter("Steps", "stepCount", "2").ok());
    built(p.doc);
    EXPECT_NEAR(p.vol(), 80.0 * 60 * 40 - cyl(8, 12) - 3 * coneVolume - (cyl(16, 4) + cyl(14, 36)), 1e-4);
    // Число ступеней вне 1..16 и ступень нулевой длины - ошибки.
    ASSERT_TRUE(p.doc.setParameter("Steps", "stepCount", "17").ok());
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Steps").state, FeatureState::Error);
    ASSERT_TRUE(p.doc.setParameter("Steps", "stepCount", "3").ok());
    ASSERT_TRUE(p.doc.setOption("Steps", "end", "blind").ok());
    ASSERT_TRUE(p.doc.setParameter("Steps", "step2Length", "0").ok());
    p.doc.rebuild();
    EXPECT_EQ(info(p.doc, "Steps").state, FeatureState::Error);
}

TEST(DocumentHoles, FileV10RoundTripAndOlderFiles) {
    Plate p(100, 60, 40);
    SketchBuilder pts;
    pts.point("20", "20", true);
    pts.point("50", "40", true);
    add(p.doc, faceSketch("Pts", p.top, "0", "0", "H", pts.build()));
    FeatureSpec rc = p.wizard("Rc", {{"threadLength", "10"}}, {{"kind", "tapped"}, {"threadStandard", "pipeTaper"}, {"size", "1/4"}, {"end", "blind"}});
    rc.links = {{"sketch", "Pts"}};
    add(p.doc, rc);
    add(p.doc, {"SteppedHole", "Steps", "", {{"stepCount", "2"}, {"x", "80"}, {"y", "30"}, {"z", "H"}, {"step1Diameter", "14"}, {"step1Length", "5"},
                                              {"step2Diameter", "6"}, {"step2Length", "10"}}, {{"face", {p.top}}}, {}, false});
    NamedShape s = built(p.doc);
    const double v0 = volume(s.shape());
    const auto threads0 = threadsOf(s);
    ASSERT_EQ(threads0.size(), 2u);
    // Косметическая резьба на цилиндрической ступени (наружная резьба на детали сложнее: проверяем внутреннюю).
    const auto wall = s.find(ElementKind::Face, "Steps:Step2Wall");
    ASSERT_TRUE(wall.has_value());
    add(p.doc, {"CosmeticThread", "Cosm", "", {{"thread", "6"}}, {{"faces", {refTo(s, s.element(ElementKind::Face, *wall))}}}, {}, false});
    s = built(p.doc);
    ASSERT_EQ(info(p.doc, "Cosm").state, FeatureState::Ok) << messages(info(p.doc, "Cosm"));
    const double v1 = volume(s.shape());
    EXPECT_NEAR(v1, v0, 1e-9) << "cosmetic thread does not change the volume";
    const std::size_t faces0 = s.count(ElementKind::Face);

    for (bool cache : {false, true}) {
        auto text = p.doc.toJson({.includeCache = cache});
        ASSERT_TRUE(text.ok()) << text.error().message;
        EXPECT_EQ(json::parse(text.value()).at("version"), 11) << "holes of level 2: format v11";
        auto loaded = PartDocument::fromJson(text.value(), partRegistry());
        ASSERT_TRUE(loaded.ok()) << loaded.error().message;
        PartDocument& d = loaded.value();
        d.rebuild();
        const NamedShape ls = d.finalShape();
        EXPECT_NEAR(volume(ls.shape()), v1, 1e-9) << "cache=" << cache;
        EXPECT_EQ(ls.count(ElementKind::Face), faces0);
        const auto lt = threadsOf(ls);
        ASSERT_EQ(lt.size(), 3u) << "cache=" << cache;
        int tapered = 0;
        for (const auto& t : lt) tapered += t.thread.taper > 0 ? 1 : 0;
        EXPECT_EQ(tapered, 2) << "thread.taper survives the file";
        // Размер меняется после чтения: объём перестраивается.
        ASSERT_TRUE(d.setParameter("Rc", "threadLength", "14").ok());
        d.rebuild();
        EXPECT_EQ(info(d, "Rc").state, FeatureState::Ok);
        EXPECT_LT(volume(d.finalShape().shape()), v1);
    }
    // Документ без отверстий уровня 2 остаётся v3; файл новее поддерживаемого отклоняется.
    PartDocument plain(partRegistry());
    add(plain, {"Box", "B", "", {{"length", "10"}, {"width", "10"}, {"height", "10"}}, {}, {}, false});
    EXPECT_EQ(json::parse(plain.toJson().value()).at("version"), 3);
    auto j = json::parse(p.doc.toJson().value());
    j["version"] = PartDocument::kFormatVersion + 1;
    auto newer = PartDocument::fromJson(j.dump(), partRegistry());
    ASSERT_FALSE(newer.ok());
    EXPECT_EQ(newer.error().code, ErrorCode::Unsupported);
    EXPECT_EQ(PartDocument::kFormatVersion, 11);
}

TEST(DocumentHoles, SuppressRollbackAndConfigurations) {
    Plate p;
    add(p.doc, p.wizard("Fix", {{"thread", "6"}, {"x", "20"}, {"y", "25"}, {"z", "H"}}, {{"kind", "clearance"}}));
    add(p.doc, p.wizard("Pin", {{"pinDiameter", "5"}, {"depth", "10"}, {"x", "40"}, {"y", "25"}, {"z", "H"}},
                        {{"kind", "pin"}, {"end", "blind"}, {"drillPoint", "false"}}));
    built(p.doc);
    const double box = 60.0 * 50 * 20;
    const double full = box - cyl(6.4, 20) - cyl(5, 10);  // M6 ряд 1: Ø6,4
    EXPECT_NEAR(p.vol(), full, 1e-5);
    ASSERT_TRUE(p.doc.setSuppressed("Fix", true).ok());
    built(p.doc);
    EXPECT_EQ(info(p.doc, "Fix").state, FeatureState::Suppressed);
    EXPECT_NEAR(p.vol(), box - cyl(5, 10), 1e-5);
    ASSERT_TRUE(p.doc.setSuppressed("Fix", false).ok());
    // Откат до отверстия Fix: штифт после маркера не вычисляется.
    ASSERT_TRUE(p.doc.setRollback(2).ok());
    built(p.doc);
    EXPECT_EQ(info(p.doc, "Pin").state, FeatureState::RolledBack);
    EXPECT_NEAR(p.vol(), box - cyl(6.4, 20), 1e-5);
    ASSERT_TRUE(p.doc.setRollback(std::nullopt).ok());
    // Конфигурации: размер крепежа и подавление штифта по исполнениям; M6 / M10.
    setVar(p.doc, "T", 6);
    ASSERT_TRUE(p.doc.setParameter("Fix", "thread", "T").ok());
    ConfigurationTable t;
    t.columns = {{ConfigurationColumnKind::Variable, "T"}, {ConfigurationColumnKind::Suppression, "Pin"}, {ConfigurationColumnKind::Material, ""}};
    t.rows = {{"A.001", "M6", {"6", "0", ""}}, {"-01", "M10 без штифта", {"10", "1", ""}}};
    ASSERT_TRUE(p.doc.setConfigurationTable(t).ok());
    ASSERT_TRUE(p.doc.activateConfiguration("-01").ok());
    built(p.doc);
    EXPECT_NEAR(p.vol(), box - cyl(10.5, 20), 1e-5) << "M10, ряд 1: Ø10,5; штифт подавлен";
    EXPECT_EQ(info(p.doc, "Pin").state, FeatureState::Suppressed);
    ASSERT_TRUE(p.doc.activateConfiguration("A.001").ok());
    built(p.doc);
    EXPECT_NEAR(p.vol(), full, 1e-5);
    EXPECT_EQ(info(p.doc, "Fix").state, FeatureState::Ok);
}
