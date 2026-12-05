// Импорт внешнего корпуса STEP сторонних CAD (tests/corpus/external, docs/qa/CORPUS_EXTERNAL.md).
//
// Использование:
//   test_step_external --corpus <corpus.json> [--cache <каталог>] [--set committed|fetched|all]
//                      [--only <подстрока id>] [--known <known_issues.json>] [--list-systems]
//
// Эталон — данные самих файлов, извлечённые независимым разбором текста (step_extract.py, без
// OCCT): число тел и граней с учётом вхождений, валидационные свойства исходной CAD (объём,
// площадь, центр масс), структура сборки (NEXT_ASSEMBLY_USAGE_OCCURRENCE, положения). Проверяется
// читатель ядра bendcore (readStep, readStepAssembly, flattenAssembly, computeMassProperties):
//   read       импорт без ошибки и исключения (файл без B-Rep допускает чистый отказ);
//   counts     число тел и граней = ожидаемое по тексту файла с учётом вхождений;
//   valid      BRepCheck_Analyzer (Shape::checkValidity) для формы файла;
//   volume     объём = validation property 'volume' (допуск 0,1 %);
//   area       площадь = validation property 'surface area' (0,1 %);
//   centroid   центр масс = validation property 'centroid' (0,1 % диагонали габарита);
//   mass       масса при равномерной плотности (kg) = объём эталона * плотность (0,1 %), центр масс;
//   structure  имена, число вхождений, прототипы и положения (1e-6 мм) = NAUO файла.
// SHA-256 каждого файла сверяется с манифестом. Известные расхождения (known_issues.json) не
// дают отказа, но печатаются; файл, которого нет локально (нет сети, fetch.py), пропускается с
// явной причиной, а при отсутствии всех файлов набора код выхода 77 (ctest SKIP).

#include <bendcore/kernel/mass_properties.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/step_io.hpp>
#include <bendcore/kernel/xcaf_io.hpp>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Trsf.hxx>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace bk = bendcore::kernel;
using json = nlohmann::json;

namespace {

// --- SHA-256 (FIPS 180-4) ---------------------------------------------------------------
std::string sha256Hex(const std::string& data) {
    static const std::uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                          0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::string msg = data;
    const std::uint64_t bitLen = static_cast<std::uint64_t>(data.size()) * 8;
    msg.push_back(static_cast<char>(0x80));
    while (msg.size() % 64 != 56) msg.push_back('\0');
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<char>((bitLen >> (8 * i)) & 0xff));
    auto rotr = [](std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    for (std::size_t off = 0; off < msg.size(); off += 64) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            const auto* p = reinterpret_cast<const unsigned char*>(msg.data() + off + 4 * i);
            w[i] = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (std::uint32_t v : h)
        for (int i = 7; i >= 0; --i) out.push_back(hex[(v >> (4 * i)) & 0xf]);
    return out;
}

// --- Отчёт --------------------------------------------------------------------------------
struct FileResult {
    std::vector<std::string> failed;   // проверки, не прошедшие и не известные
    std::vector<std::string> known;    // не прошедшие, но описанные в known_issues.json
    std::vector<std::string> notes;    // информация
    int checks = 0;
};

struct Ctx {
    FileResult res;
    std::set<std::string> knownChecks;
    std::map<std::string, std::string> knownReason;
};

void check(Ctx& c, const std::string& name, bool ok, const std::string& detail) {
    ++c.res.checks;
    if (ok) return;
    if (c.knownChecks.count(name))
        c.res.known.push_back(name + ": " + detail + " [известное: " + c.knownReason[name] + "]");
    else
        c.res.failed.push_back(name + ": " + detail);
}

bool relOk(double actual, double expected, double rel) {
    return std::fabs(actual - expected) <= rel * std::max(std::fabs(expected), 1e-12);
}

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string num(double v) {
    std::ostringstream s;
    s.precision(10);
    s << v;
    return s.str();
}

// Объём/площадь/центр масс формы без привязки к тому, как форма получена.
struct Measured {
    double volume = 0;
    std::array<double, 3> volCentroid{};
    double areaWhole = 0;
    double areaSolids = 0;
    // то же с адаптивным интегрированием (BRepGProp с заданной относительной погрешностью)
    double volumeAd = 0;
    std::array<double, 3> volCentroidAd{};
    double areaSolidsAd = 0;
    std::array<double, 3> areaCentroid{};
    double diag = 0;
    bool hasSolids = false;
};

Measured measure(const bk::Shape& s) {
    Measured m;
    if (auto v = s.volumeProperties(); v.ok()) {
        m.volume = v.value().volume;
        m.volCentroid = v.value().centerOfMass;
        m.hasSolids = true;
    }
    if (auto a = s.surfaceProperties(); a.ok()) {
        m.areaWhole = a.value().area;
        m.areaCentroid = a.value().centroid;
    }
    GProp_GProps vad;
    for (TopExp_Explorer ex(s.occt(), TopAbs_SOLID); ex.More(); ex.Next()) {
        GProp_GProps g;
        BRepGProp::SurfaceProperties(ex.Current(), g);
        m.areaSolids += g.Mass();
        GProp_GProps ga;
        BRepGProp::SurfaceProperties(ex.Current(), ga, 1e-7, true);
        m.areaSolidsAd += ga.Mass();
        GProp_GProps gv;
        BRepGProp::VolumeProperties(ex.Current(), gv, 1e-7, true);
        vad.Add(gv);
    }
    if (m.hasSolids && vad.Mass() != 0) {
        m.volumeAd = vad.Mass();
        const gp_Pnt cm = vad.CentreOfMass();
        m.volCentroidAd = {cm.X(), cm.Y(), cm.Z()};
    }
    if (auto b = s.boundingBox(); b.ok()) {
        double d2 = 0;
        for (int i = 0; i < 3; ++i) d2 += std::pow(b.value().max[i] - b.value().min[i], 2);
        m.diag = std::sqrt(d2);
    }
    return m;
}

double dist(const std::array<double, 3>& a, const std::vector<double>& b) {
    return std::sqrt(std::pow(a[0] - b[0], 2) + std::pow(a[1] - b[1], 2) + std::pow(a[2] - b[2], 2));
}

constexpr double kRel = 1e-3;          // допуск объёма, площади, массы: 0,1 %
constexpr double kDensity = 7850.0;    // кг/м3: масса = объём * плотность (плотности в файлах нет)

// Сверка с геометрическими проверочными свойствами изделия `name`.
void compareValidation(Ctx& c, const json& validation, const std::string& name, const std::string& label,
                       const Measured& m, const bk::Shape* shapeForMass) {
    std::vector<double> vols, areas;
    std::vector<std::vector<double>> cents;
    bool zeroRef = false;
    for (const auto& v : validation) {
        if (v["product"] != name) continue;
        if (v["kind"] == "volume") {
            if (v["value_mm"].get<double>() > 0) vols.push_back(v["value_mm"]);
            else zeroRef = true;
        } else if (v["kind"] == "area") {
            if (v["value_mm"].get<double>() > 0) areas.push_back(v["value_mm"]);
            else zeroRef = true;
        } else if (v["kind"] == "centroid") {
            cents.push_back(v["value_mm"].get<std::vector<double>>());
        }
    }
    if (vols.empty() && areas.empty() && cents.empty() && !zeroRef) return;
    if (zeroRef) {
        // нулевой объём или площадь в validation properties — дефект файла, остальные значения этого
        // изделия (центр масс) тоже не используются как эталон
        c.res.notes.push_back(label + ": в файле нулевое значение validation property (дефект эталона файла) — изделие не сверяется");
        return;
    }
    if (!m.hasSolids && m.areaWhole == 0) {
        c.res.notes.push_back(label + ": геометрии нет (внешняя ссылка на файл детали) — validation properties не сверяются");
        return;
    }
    if (!vols.empty() && m.hasSolids) {
        double best = 1e300;
        for (double e : vols) best = std::min(best, std::fabs(m.volume - e) / std::max(std::fabs(e), 1e-12));
        check(c, "volume", best <= kRel,
              label + ": объём " + num(m.volume) + " мм3, эталон файла " + num(vols[0]) + ", отклонение " + num(best));
        if (shapeForMass) {
            auto mp = bk::computeMassProperties(*shapeForMass, kDensity);
            if (!mp.ok()) {
                check(c, "mass", false, label + ": computeMassProperties: " + mp.error().message);
            } else {
                double bestMass = 1e300;
                for (double e : vols)
                    bestMass = std::min(bestMass, std::fabs(mp.value().mass - e * 1e-9 * kDensity) /
                                                      std::max(e * 1e-9 * kDensity, 1e-30));
                check(c, "mass", bestMass <= kRel,
                      label + ": масса " + num(mp.value().mass) + " кг при 7850 кг/м3, эталон " +
                          num(vols[0] * 1e-9 * kDensity) + ", отклонение " + num(bestMass));
            }
        }
    }
    if (!vols.empty() && m.hasSolids) {
        double bestAd = 1e300;
        for (double e : vols) bestAd = std::min(bestAd, std::fabs(m.volumeAd - e) / std::max(std::fabs(e), 1e-12));
        check(c, "volume_adaptive", bestAd <= kRel,
              label + ": объём при адаптивном интегрировании " + num(m.volumeAd) + " мм3, эталон файла " + num(vols[0]) +
                  ", отклонение " + num(bestAd) + " (стандартное интегрирование " + num(m.volume) + ")");
    }
    if (!areas.empty()) {
        double best = 1e300, bestAd = 1e300;
        for (double e : areas) {
            for (double a : {m.areaSolids, m.areaWhole})
                best = std::min(best, std::fabs(a - e) / std::max(std::fabs(e), 1e-12));
            bestAd = std::min(bestAd, std::fabs(m.areaSolidsAd - e) / std::max(std::fabs(e), 1e-12));
            bestAd = std::min(bestAd, std::fabs(m.areaWhole - e) / std::max(std::fabs(e), 1e-12));
        }
        check(c, "area", best <= kRel,
              label + ": площадь тел " + num(m.areaSolids) + ", формы " + num(m.areaWhole) +
                  " мм2, эталон файла " + num(areas[0]) + ", отклонение " + num(best));
        check(c, "area_adaptive", bestAd <= kRel,
              label + ": площадь тел при адаптивном интегрировании " + num(m.areaSolidsAd) + " мм2, эталон файла " +
                  num(areas[0]) + ", отклонение " + num(bestAd));
    }
    if (!cents.empty() && m.hasSolids) {
        double best = 1e300;
        for (const auto& e : cents) {
            best = std::min(best, dist(m.volCentroidAd, e));
            best = std::min(best, dist(m.areaCentroid, e));
        }
        const double tol = kRel * std::max(m.diag, 1.0);
        check(c, "centroid", best <= tol,
              label + ": ближайший центр масс на " + num(best) + " мм от эталона файла (допуск " + num(tol) + "); центр тел (" +
                  num(m.volCentroidAd[0]) + ", " + num(m.volCentroidAd[1]) + ", " + num(m.volCentroidAd[2]) + "), эталон (" +
                  num(cents[0][0]) + ", " + num(cents[0][1]) + ", " + num(cents[0][2]) + ")");
    }
}

std::string describe(const json& ex) {
    std::ostringstream s;
    s << "тел " << ex["instance_solids"] << ", граней " << ex["instance_faces"] << ", изделий "
      << ex["products"].size() << ", вхождений " << ex["nauo"].size();
    return s.str();
}

bool locEqual(const gp_Trsf& t, const json& loc, std::string& why) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) {
            const double got = t.Value(i + 1, j + 1);
            const double exp = loc[i][j].get<double>();
            if (std::fabs(got - exp) > 1e-6 + 1e-9 * std::fabs(exp)) {
                std::ostringstream s;
                s << "элемент [" << i << "][" << j << "]: " << got << " вместо " << exp;
                why = s.str();
                return false;
            }
        }
    return true;
}

void checkStructure(Ctx& c, const json& ex, const bk::AssemblyDocument& doc) {
    auto defName = [&](const bk::AssemblyDefinition& d) { return d.name; };
    auto findDef = [&](const std::string& name, const std::string& id) -> const bk::AssemblyDefinition* {
        for (const auto& d : doc.definitions)
            if (defName(d) == name || (d.productId && *d.productId == id)) return &d;
        return nullptr;
    };
    // корни
    std::set<std::string> docRoots;
    for (auto r : doc.roots) docRoots.insert(doc.definitions[r].name);
    for (const auto& r : ex["roots"]) {
        const std::string rn = r;
        // корень без геометрии и без вхождений (изделие-материал) в документ не попадает
        const bool hasGeometry = (ex["own_solids"].contains(rn) && ex["own_solids"][rn]["solids"].get<int>() > 0) ||
                                 std::any_of(ex["nauo"].begin(), ex["nauo"].end(), [&](const json& n) { return n["parent"] == rn; });
        if (!hasGeometry) continue;
        bool found = false;
        for (auto dr : docRoots) found = found || dr == rn;
        // корень без геометрии, как в файлах с внешними ссылками, читатель может не вернуть
        check(c, "structure", found, "корень '" + rn + "' из файла не найден среди корней документа");
    }
    // вхождения
    std::map<std::string, int> expectedPerParent;
    for (const auto& n : ex["nauo"])
        if (!n["parent"].is_null()) ++expectedPerParent[n["parent"]];
    int matched = 0, missingParent = 0;
    for (const auto& n : ex["nauo"]) {
        if (n["parent"].is_null() || n["child"].is_null()) continue;
        const std::string pname = n["parent"], cname = n["child"];
        const auto* pd = findDef(pname, n["parent_id"].get<std::string>());
        if (!pd || pd->kind != bk::DefinitionKind::Assembly) {
            ++missingParent;
            continue;
        }
        const std::string nid = n["id"], nname = n["name"];
        const bk::AssemblyComponent* comp = nullptr;
        for (const auto& cc : pd->components)
            if (cc.instanceId == nid && cc.name == nname) comp = &cc;
        if (!comp)
            for (const auto& cc : pd->components)
                if (cc.instanceId == nid) comp = &cc;
        if (!comp) {
            check(c, "structure", false, "вхождение id='" + nid + "' имя '" + nname + "' в '" + pname + "' не найдено");
            continue;
        }
        ++matched;
        // NAUO без имени: OCCT подставляет имя прототипа (с номером); сверяется только непустое имя
        if (!nname.empty()) check(c, "structure", comp->name == nname, "имя вхождения '" + comp->name + "' вместо '" + nname + "'");
        const auto& cd = doc.definitions[comp->definition];
        check(c, "structure", cd.name == cname || (cd.productId && *cd.productId == n["child_id"].get<std::string>()),
              "вхождение '" + nname + "' в '" + pname + "' ссылается на '" + cd.name + "', в файле '" + cname + "'");
        if (!n["location_mm"].is_null()) {
            std::string why;
            const bool ok = locEqual(comp->location.Transformation(), n["location_mm"], why);
            check(c, "structure", ok, "положение вхождения '" + nname + "' в '" + pname + "': " + why);
        }
    }
    for (const auto& [pname, cnt] : expectedPerParent) {
        for (const auto& d : doc.definitions)
            if (d.name == pname && d.kind == bk::DefinitionKind::Assembly)
                check(c, "structure", static_cast<int>(d.components.size()) == cnt,
                      "у '" + pname + "' вхождений " + std::to_string(d.components.size()) + " вместо " + std::to_string(cnt));
    }
    c.res.notes.push_back("вхождений сверено " + std::to_string(matched) + " из " + std::to_string(ex["nauo"].size()) +
                          (missingParent ? ", сборок нет в документе: " + std::to_string(missingParent) : ""));
}

void runFile(Ctx& c, const json& file, const std::string& text) {
    const json& ex = file["extract"];
    bk::Shape whole;
    bool readOk = false;
    {
        auto r = bk::readStep(text);
        readOk = r.ok();
        if (readOk) whole = r.value();
        const int expSolids = ex["instance_solids"];
        if (expSolids == 0 && !readOk) {
            // файл без B-Rep (только внешние ссылки или тесселяция): чистый отказ допустим
            c.res.notes.push_back(std::string("readStep: отказ без падения (") + bk::toString(r.error().code) + ": " +
                                  r.error().message + ")");
            ++c.res.checks;
        } else {
            check(c, "read", readOk, readOk ? "" : std::string("readStep: ") + bk::toString(r.error().code) + ": " + r.error().message);
        }
    }
    if (readOk) {
        const auto cnt = whole.counts();
        const std::size_t es = ex["instance_solids"].get<std::size_t>(), ef = ex["instance_faces"].get<std::size_t>();
        if (es > 0) {
            // Граней не меньше, чем в файле: OCCT может разрезать замкнутые периодические грани, потеря
            // граней — ошибка; превышение печатается.
            check(c, "counts", cnt.solids == es && cnt.faces >= ef,
                  "тел " + std::to_string(cnt.solids) + " (ожидалось " + std::to_string(es) + "), граней " +
                      std::to_string(cnt.faces) + " (ожидалось не менее " + std::to_string(ef) + ")");
            if (cnt.faces > ef)
                c.res.notes.push_back("граней на " + std::to_string(cnt.faces - ef) + " больше, чем ADVANCED_FACE в файле (разрезание граней при чтении OCCT)");
        } else {
            c.res.notes.push_back("в файле нет MANIFOLD_SOLID_BREP; прочитано тел " + std::to_string(cnt.solids) + ", граней " +
                                  std::to_string(cnt.faces));
        }
        // объём формы файла целиком (readStep, как в интерфейсе) против свойства единственного корня
        if (ex["roots"].size() == 1 && cnt.solids > 0) {
            std::vector<double> rv;
            for (const auto& v : ex["validation"])
                if (v["product"] == ex["roots"][0] && v["kind"] == "volume" && v["value_mm"].get<double>() > 0)
                    rv.push_back(v["value_mm"]);
            if (!rv.empty()) {
                const Measured mw = measure(whole);
                double best = 1e300;
                for (double e : rv) best = std::min(best, std::fabs(mw.volume - e) / e);
                check(c, "volume_whole", best <= kRel,
                      "объём формы readStep (Shape::volumeProperties) " + num(mw.volume) + " мм3, эталон корня " + num(rv[0]) +
                          ", отклонение " + num(best) + "; по телам, адаптивно " + num(mw.volumeAd));
            }
        }
        if (cnt.solids + cnt.faces > 0) {
            auto v = whole.checkValidity();
            std::string detail = v.issues.empty() ? "" : v.issues.front() + " (всего " + std::to_string(v.issues.size()) + ")";
            check(c, "valid", v.valid, "BRepCheck: " + detail);
        }
    }
    // Сборка: структура и свойства по определениям
    auto docRes = bk::readStepAssembly(text);
    if (!docRes.ok()) {
        const int es = ex["instance_solids"];
        if (es > 0)
            check(c, "read", false, std::string("readStepAssembly: ") + bk::toString(docRes.error().code) + ": " + docRes.error().message);
        else
            c.res.notes.push_back(std::string("readStepAssembly: отказ без падения (") + bk::toString(docRes.error().code) + ": " +
                                  docRes.error().message + ")");
        return;
    }
    const bk::AssemblyDocument& doc = docRes.value();
    if (!ex["nauo"].empty()) checkStructure(c, ex, doc);
    // validation properties по прототипам-деталям
    const json& val = ex["validation"];
    std::set<std::string> done;
    for (const auto& d : doc.definitions) {
        if (d.kind == bk::DefinitionKind::Part && !d.shape.isNull() && !done.count(d.name)) {
            done.insert(d.name);
            compareValidation(c, val, d.name, "деталь '" + d.name + "'", measure(d.shape), &d.shape);
        }
    }
    // валидационные свойства корневой сборки: сумма объёмов вхождений
    for (auto r : doc.roots) {
        const auto& rd = doc.definitions[r];
        if (rd.kind != bk::DefinitionKind::Assembly) continue;
        bool has = false;
        for (const auto& v : val) has = has || (v["product"] == rd.name && v["kind"] == "volume");
        if (!has) continue;
        auto flat = bk::flattenAssembly(doc);
        if (!flat.ok()) {
            check(c, "structure", false, "flattenAssembly: " + flat.error().message);
            continue;
        }
        Measured sum;
        std::array<double, 3> mom{}, momAd{};
        for (const auto& pp : flat.value()) {
            if (doc.roots[pp.root] != r) continue;
            const Measured m = measure(pp.shape);
            sum.volume += m.volume;
            sum.volumeAd += m.volumeAd;
            sum.areaSolidsAd += m.areaSolidsAd;
            sum.areaSolids += m.areaSolids;
            sum.areaWhole += m.areaWhole;
            for (int i = 0; i < 3; ++i) momAd[i] += m.volumeAd * m.volCentroidAd[i];
            for (int i = 0; i < 3; ++i) mom[i] += m.volume * m.volCentroid[i];
            sum.hasSolids = sum.hasSolids || m.hasSolids;
        }
        if (sum.volume > 0)
            for (int i = 0; i < 3; ++i) sum.volCentroid[i] = mom[i] / sum.volume;
        if (sum.volumeAd > 0)
            for (int i = 0; i < 3; ++i) sum.volCentroidAd[i] = momAd[i] / sum.volumeAd;
        sum.areaCentroid = sum.volCentroid;
        sum.diag = whole.isNull() ? 0 : measure(whole).diag;
        compareValidation(c, val, rd.name, "сборка '" + rd.name + "'", sum, nullptr);
    }
}

fs::path localPath(const fs::path& corpusDir, const fs::path& cache, const json& f) {
    const fs::path inGit = corpusDir / "files" / f["group"].get<std::string>() / f["member"].get<std::string>();
    if (fs::exists(inGit)) return inGit;
    return cache / f["group"].get<std::string>() / f["member"].get<std::string>();
}

}  // namespace

int main(int argc, char** argv) {
    fs::path corpusPath, cache, knownPath;
    std::string set = "all", only;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--corpus") corpusPath = next();
        else if (a == "--cache") cache = next();
        else if (a == "--set") set = next();
        else if (a == "--only") only = next();
        else if (a == "--known") knownPath = next();
    }
    if (corpusPath.empty()) {
        std::cerr << "использование: test_step_external --corpus corpus.json [--cache dir] [--set committed|fetched|all]\n";
        return 2;
    }
    if (cache.empty()) {
        if (const char* e = std::getenv("BENDCORE_CORPUS_CACHE")) cache = e;
        else if (const char* h = std::getenv("HOME")) cache = fs::path(h) / ".cache" / "bendcore-corpus";
    }
    json corpus = json::parse(readFile(corpusPath));
    json known = json::object();
    if (!knownPath.empty() && fs::exists(knownPath)) known = json::parse(readFile(knownPath));
    const fs::path corpusDir = corpusPath.parent_path();

    int total = 0, passed = 0, failedFiles = 0, knownFiles = 0, skipped = 0, bad = 0;
    std::map<std::string, int> bySystem;
    std::set<std::string> skipReasons;
    for (const auto& f : corpus["files"]) {
        const std::string id = f["id"];
        const bool committed = f["committed"];
        if (set == "committed" && !committed) continue;
        if (set == "fetched" && committed) continue;
        if (!only.empty() && id.find(only) == std::string::npos) continue;
        ++total;
        const fs::path p = localPath(corpusDir, cache, f);
        if (!fs::exists(p)) {
            ++skipped;
            std::cout << "SKIP  " << id << ": файла нет локально (" << p.string() << ")\n";
            skipReasons.insert("файлы не загружены в кэш " + cache.string() +
                               " (нет сети или не запущен tests/corpus/external/fetch.py sync)");
            continue;
        }
        const std::string text = readFile(p);
        if (sha256Hex(text) != f["sha256"].get<std::string>()) {
            ++bad;
            std::cout << "FAIL  " << id << ": SHA-256 не совпадает с манифестом\n";
            continue;
        }
        Ctx c;
        if (known.contains(id))
            for (const auto& k : known[id]) {
                c.knownChecks.insert(k["check"].get<std::string>());
                c.knownReason[k["check"].get<std::string>()] = k["reason"].get<std::string>();
            }
        runFile(c, f, text);
        ++bySystem[f["system"].get<std::string>()];
        const bool fail = !c.res.failed.empty();
        std::cout << (fail ? "FAIL  " : (c.res.known.empty() ? "PASS  " : "KNOWN ")) << id << " [" << f["system"].get<std::string>()
                  << "] " << describe(f["extract"]) << ", проверок " << c.res.checks << "\n";
        for (const auto& s : c.res.failed) std::cout << "        ОШИБКА " << s << "\n";
        for (const auto& s : c.res.known) std::cout << "        известное " << s << "\n";
        for (const auto& s : c.res.notes) std::cout << "        " << s << "\n";
        if (fail) ++failedFiles;
        else if (!c.res.known.empty()) ++knownFiles;
        else ++passed;
    }
    std::cout << "\nИтого: файлов " << total << ", прошло " << passed << ", с известными расхождениями " << knownFiles
              << ", с ошибками " << failedFiles + bad << ", пропущено " << skipped << "\n";
    std::cout << "По системам-источникам (проверено):\n";
    for (const auto& [k, v] : bySystem) std::cout << "  " << v << "  " << k << "\n";
    for (const auto& r : skipReasons) std::cout << "ПРОПУСК: " << r << "\n";
    if (failedFiles + bad > 0) return 1;
    if (total > 0 && skipped == total) return 77;
    if (total == 0) {
        std::cout << "нет файлов в выбранном наборе\n";
        return 1;
    }
    return 0;
}
