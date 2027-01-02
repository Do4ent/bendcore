// Нагрузка: крупный STEP (ROADMAP_GENERAL_CAD.md, фаза 5, п. 1) — импорт, тесселяция, память.
//
// Файл строит генератор корпуса (generate_corpus --large <файл> <МБ>, ctest stress_step_generate)
// в каталоге сборки; в git он не хранится. Ожидаемые значения — из <файл>.json того же
// генератора, вычисленные по формулам (число тел и граней, объём, габариты).
//
//   test_stress_step <файл.step>
//
// Переменные окружения: BENDCORE_STRESS_STEP_ISECT=0 — без пересечений; BENDCORE_STRESS_STEP_SLAB=1 —
// добавить пересечение всей модели с пластиной (долго, много памяти).

#include "stress_util.hpp"

#include <bendcore/kernel/boolean.hpp>
#include <bendcore/kernel/step_io.hpp>
#include <bendcore/kernel/tessellation.hpp>

#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Pnt.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

using bendcore::qa::stress::peakRssMiB;
using bendcore::qa::stress::rssMiB;
using bendcore::qa::stress::timed;

namespace {

std::string g_file;

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}  // namespace

TEST(StressStep, LargeFileImportTessellationMemory) {
    ASSERT_FALSE(g_file.empty()) << "usage: test_stress_step <file.step>";
    ASSERT_TRUE(std::filesystem::exists(g_file + ".json")) << "run generate_corpus --large first";
    const nlohmann::json expect = nlohmann::json::parse(slurp(g_file + ".json"));
    const double mib = double(std::filesystem::file_size(g_file)) / (1024.0 * 1024.0);
    ASSERT_GE(mib, 50.0) << "phase 5 load test needs a STEP file of at least 50 MB";
    const std::string sizeTag = "\"file_mib\":" + std::to_string(mib);

    std::string text;
    timed("step_large", "read_file", 30 + mib, [&] { text = slurp(g_file); }, sizeTag);
    const double rssBefore = rssMiB();
    double importPeak = 0.0;

    bendcore::kernel::Shape shape;
    timed("step_large", "import_readStep", std::max(120.0, 2.5 * mib), [&] {
        auto r = bendcore::kernel::readStep(text);
        ASSERT_TRUE(r.ok()) << r.error().message;
        shape = std::move(r.value());
    }, sizeTag);
    text.clear();
    text.shrink_to_fit();
    importPeak = peakRssMiB();
    {
        // Память по этапам: после импорта (peak — пик чтения и разбора) и после тесселяции.
        char m[120];
        std::snprintf(m, sizeof(m), "\"rss_mib\":%.0f", rssMiB());
        bendcore::qa::stress::report("step_large", "memory_after_import", 0.0, 0.0, m);
        // Сброс пика (VmHWM): дальше peak_rss_mib этапа тесселяции — пик самой тесселяции.
        // Если запись не поддержана, пик остаётся накопленным.
        std::ofstream("/proc/self/clear_refs") << "5";
    }
    const auto c = shape.counts();
    EXPECT_EQ(c.solids, expect["solids"].get<std::size_t>());
    EXPECT_EQ(c.faces, expect["faces"].get<std::size_t>());

    GProp_GProps props;
    BRepGProp::VolumeProperties(shape.occt(), props);
    const double volume = expect["volume"].get<double>();
    EXPECT_NEAR(props.Mass(), volume, volume * expect["volume_rel_tol"].get<double>());
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape.occt(), box, false, false);
    double b[6];
    box.Get(b[0], b[1], b[2], b[3], b[4], b[5]);
    for (int k = 0; k < 3; ++k) {
        EXPECT_NEAR(b[k], expect["bbox_min"][k].get<double>(), 1e-4);
        EXPECT_NEAR(b[k + 3], expect["bbox_max"][k].get<double>(), 1e-4);
    }

    bendcore::kernel::Mesh mesh;
    bendcore::kernel::TessellationParams tp;
    tp.linearDeflection = 0.1;
    tp.angularDeflection = 0.5;
    // BENDCORE_STRESS_STEP_SERIAL=1 — тесселяция в одном потоке, как в WASM без pthreads.
    const char* serial = std::getenv("BENDCORE_STRESS_STEP_SERIAL");
    tp.inParallel = !(serial && std::string(serial) == "1");
    timed("step_large", "tessellate", std::max(60.0, 0.6 * mib), [&] {
        auto m = bendcore::kernel::tessellate(shape, tp);
        ASSERT_TRUE(m.ok()) << m.error().message;
        mesh = std::move(m.value());
    });
    EXPECT_TRUE(mesh.missingFaces.empty());
    EXPECT_EQ(mesh.faceSpans.size(), c.faces);
    const std::size_t triangles = mesh.indices.size() / 3;
    {
        char m[120];
        std::snprintf(m, sizeof(m), "\"rss_mib\":%.0f", rssMiB());
        bendcore::qa::stress::report("step_large", "memory_after_tessellate", 0.0, 0.0, m);
    }
    // Нижняя граница по топологии: брусок — 12 треугольников, у цилиндра торцы и боковая грань
    // при прогибе 0,1 мм на R5 дают не меньше 2·(n−2) + 2n при n ≥ 16 точках окружности.
    const std::size_t boxes = expect["boxes"].get<std::size_t>(), cyl = expect["cylinders"].get<std::size_t>();
    EXPECT_GE(triangles, 12 * boxes + (2 * 14 + 2 * 16) * cyl);

    // Память: прирост резидентной памяти от импорта и тесселяции и пик процесса.
    const double peak = peakRssMiB();
    const double grown = rssMiB() - rssBefore;
    char extra[160];
    std::snprintf(extra, sizeof(extra), "\"file_mib\":%.1f,\"rss_growth_mib\":%.0f,\"triangles\":%zu", mib, grown,
                  triangles);
    bendcore::qa::stress::report("step_large", "memory", 0.0, 0.0, extra);
    // Порог памяти с запасом ~2,5× к базовой линии (пик ≈ 10× размера файла): не больше
    // 25× размера файла и не больше 8 ГиБ.
    EXPECT_LT(std::max(peak, importPeak), std::min(25.0 * mib, 8192.0)) << "peak RSS " << peak << " MiB for a " << mib << " MiB file";

    // Пересечения (BENDCORE_STRESS_STEP_ISECT=0 — пропустить; по умолчанию выполняются).
    const char* skip = std::getenv("BENDCORE_STRESS_STEP_ISECT");
    if (skip && std::string(skip) == "0") return;
    const double pitch = expect["pitch"].get<double>();
    (void)pitch;
    const auto boxSize = expect["box_size"];
    const double bx = boxSize[0].get<double>(), by = boxSize[1].get<double>(), bz = boxSize[2].get<double>();
    const double cr = expect["cyl_radius"].get<double>(), ch = expect["cyl_height"].get<double>();
    const double kPi = 3.14159265358979323846;

    // (а) Выборка тел из импортированной модели: пересечение каждого с пробником, перекрывающим
    // часть тела. Тип и положение тела — по его объёму и габариту (не по порядку в файле).
    // Брусок: пробник сдвинут по X на половину длины — перекрытие bx/2 · by · bz. Цилиндр:
    // пробник — полупространство x ≥ ось — половина цилиндра, π·R²·H/2.
    std::vector<TopoDS_Shape> solids;
    for (TopExp_Explorer ex(shape.occt(), TopAbs_SOLID); ex.More(); ex.Next()) solids.push_back(ex.Current());
    ASSERT_EQ(solids.size(), c.solids);
    const std::size_t samples = std::min<std::size_t>(solids.size(), 300);
    // Нечётный шаг: тела сетки чередуются «брусок, цилиндр», чётный шаг дал бы только бруски.
    std::size_t stride = std::max<std::size_t>(1, solids.size() / samples);
    if (stride % 2 == 0 && stride > 1) --stride;  // не больше size/samples: выборка полная
    std::size_t done = 0, sampledBoxes = 0, sampledCyl = 0;
    double worstRel = 0.0;
    timed("step_large", "intersections_sampled_300", 120, [&] {
        for (std::size_t k = 0; k < solids.size() && done < samples; k += stride, ++done) {
            Bnd_Box bb;
            BRepBndLib::AddOptimal(solids[k], bb, false, false);
            double q[6];
            bb.Get(q[0], q[1], q[2], q[3], q[4], q[5]);
            const bool isBox = std::abs((q[3] - q[0]) - bx) < 1e-4 && std::abs((q[4] - q[1]) - by) < 1e-4;
            double lo[3], hi[3], expected;
            if (isBox) {
                lo[0] = q[0] + bx / 2; hi[0] = q[0] + 1.5 * bx;
                lo[1] = q[1] - by / 2; hi[1] = q[4] + by / 2;
                lo[2] = q[2] - 1;      hi[2] = q[5] + 1;
                expected = bx / 2 * by * bz;
                ++sampledBoxes;
            } else {
                ASSERT_NEAR(q[3] - q[0], 2 * cr, 1e-4) << "unexpected solid shape in sample " << k;
                const double cx = (q[0] + q[3]) / 2;
                lo[0] = cx;            hi[0] = cx + 4 * cr;
                lo[1] = q[1] - cr;     hi[1] = q[4] + cr;
                lo[2] = q[2] - 1;      hi[2] = q[5] + 1;
                expected = kPi * cr * cr * ch / 2;
                ++sampledCyl;
            }
            const TopoDS_Shape probe =
                BRepPrimAPI_MakeBox(gp_Pnt(lo[0], lo[1], lo[2]), gp_Pnt(hi[0], hi[1], hi[2])).Shape();
            auto r = bendcore::kernel::booleanOp(bendcore::kernel::BooleanType::Common, solids[k], probe);
            ASSERT_TRUE(r.ok()) << "sample " << k << ": " << r.error().message;
            worstRel = std::max(worstRel, std::abs(r.value().volume - expected) / expected);
        }
    });
    EXPECT_EQ(done, samples);
    EXPECT_LT(worstRel, 1e-6);
    EXPECT_GT(sampledBoxes, 0u);
    EXPECT_GT(sampledCyl, 0u);
    char ex1[200];
    std::snprintf(ex1, sizeof(ex1), "\"pairs\":%zu,\"boxes\":%zu,\"cylinders\":%zu,\"worst_rel_volume_error\":%.2e", done,
                  sampledBoxes, sampledCyl, worstRel);
    bendcore::qa::stress::report("step_large", "intersections_sampled_result", 0.0, 0.0, ex1);

    // (б) Одно пересечение всей модели (только BENDCORE_STRESS_STEP_SLAB=1: на 110 МиБ — ≈ 8 мин
    // и ≈ 2,4 ГиБ, docs/qa/PERFORMANCE.md, раздел 6).
    const char* slabOn = std::getenv("BENDCORE_STRESS_STEP_SLAB");
    if (!slabOn || std::string(slabOn) != "1") return;
    // Одно пересечение всей модели с пластиной z ∈ [0, slab_z] (все тела слоя 0 режутся
    // одной булевой операцией); объём — по формуле генератора.
    const double slabZ = expect["slab_z"].get<double>();
    const TopoDS_Shape slab = BRepPrimAPI_MakeBox(gp_Pnt(expect["bbox_min"][0].get<double>() - 10,
                                                          expect["bbox_min"][1].get<double>() - 10, 0.0),
                                                  gp_Pnt(expect["bbox_max"][0].get<double>() + 10,
                                                         expect["bbox_max"][1].get<double>() + 10, slabZ))
                                  .Shape();
    bendcore::kernel::BooleanOptions bo;
    bo.checkInputs = false;  // вход уже проверен импортом; BRepAlgoAPI_Check на 10⁴ телах — отдельная задача
    double common = 0.0;
    std::size_t resultSolids = 0;
    timed("step_large", "intersection_slab_all", std::max(900.0, 6.0 * mib), [&] {
        auto r = bendcore::kernel::booleanOp(bendcore::kernel::BooleanType::Common, shape.occt(), slab, bo);
        ASSERT_TRUE(r.ok()) << r.error().message;
        common = r.value().volume;
        resultSolids = bendcore::kernel::Shape(r.value().shape).counts().solids;
    });
    const double slabVolume = expect["slab_common_volume"].get<double>();
    EXPECT_NEAR(common, slabVolume, slabVolume * 1e-6);
    EXPECT_EQ(resultSolids, expect["slab_solids"].get<std::size_t>());
    char ex2[200];
    std::snprintf(ex2, sizeof(ex2), "\"slab_solids\":%zu,\"slab_volume\":%.3f,\"intersect_rss_mib\":%.0f", resultSolids, common,
                  rssMiB());
    bendcore::qa::stress::report("step_large", "intersections_slab_result", 0.0, 0.0, ex2);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    if (argc > 1) g_file = argv[1];
    return RUN_ALL_TESTS();
}
