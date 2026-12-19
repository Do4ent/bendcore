#pragma once

// Анализ сборки уровня 2 (docs/assembly/ANALYSIS.md): масса, центр масс и тензор инерции с учётом
// вложенных подсборок, исполнений и подавления; зазоры между компонентами и группами;
// соосность отверстий разных деталей. Проверка пересечений уровня 2 — interference.hpp.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/kernel/mass_properties.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

// ---- масса (раздел 1)

// Узел отчёта: деталь-вхождение или подсборка-вхождение, свойства — в мировой СК.
struct MassNode {
    OccurrencePath path;      // путь вхождения; у подсборки — путь самой подсборки
    std::string pathName;     // имена вхождений через '/'
    DefinitionId definition = 0;
    DefinitionKind kind = DefinitionKind::Part;
    int level = 0;            // 0 — вхождение верхнего уровня
    std::size_t parts = 0;    // деталей в узле (у детали — 1)
    bool overridden = false;  // масса детали задана (покупное изделие)
    double volume = 0.0;      // мм³ (у подсборки — сумма деталей; покупное изделие — объём формы)
    // Масса, центр масс, тензор инерции; пусто, если у какой-либо детали узла нет ни плотности,
    // ни заданной массы (missing).
    std::optional<kernel::MassProperties> mass;
    std::vector<std::string> missing;  // детали без массы: pathName
};

struct AssemblyMassReport {
    // Сумма по деталям с известной массой (теорема Штейнера); пусто — таких деталей нет.
    std::optional<kernel::MassProperties> total;
    bool complete = true;      // масса известна у каждой детали
    double volume = 0.0;       // мм³, все детали
    double area = 0.0;         // мм²
    std::size_t parts = 0;
    std::vector<std::string> missing;  // pathName деталей без массы
    // Узлы в порядке обхода: подсборка, затем её состав. Подавленные вхождения не входят.
    std::vector<MassNode> nodes;
};

// Развёртка документа (placedParts) даёт вложенные подсборки, подавление и активное исполнение;
// деталь без плотности и без заданной массы попадает в missing. Масса детали с massOverride —
// заданная, форма тензора — однородного тела той же формы, центр масс — centerOfMassOverride
// (СК детали) или центр объёма. Единицы: кг, мм, кг·мм².
// Ошибки: InvalidInput (деталь без тела, плотность <= 0), InvalidShape, OperationFailed.
kernel::Result<AssemblyMassReport> computeAssemblyMass(const AssemblyDocument& document);

// ---- зазоры (раздел 2)

// Группа компонентов: вхождения (путь любой длины; подсборка — все её детали).
struct ClearanceGroup {
    std::string name;
    std::vector<OccurrencePath> members;
};

struct ClearanceOptions {
    double threshold = 1.0;        // мм: расстояние меньше — нарушение
    // Пустой список: каждая деталь — своя группа. Иначе — только перечисленные группы; деталь
    // не может входить в две группы.
    std::vector<ClearanceGroup> groups;
    bool includeSameTopLevel = true;  // без групп: пары деталей одной подсборки верхнего уровня
    // Пары с нулевым расстоянием (касание или пересечение) — вид Contact; false — не в списке.
    bool includeContacts = false;
    double contactTolerance = 1e-6;   // мм: расстояние не больше — Contact
    bool parallelPairs = true;
};

enum class ClearanceKind { Violation, Contact };
const char* toString(ClearanceKind kind) noexcept;

struct ClearanceBody {
    std::string name;                  // имя группы или pathName детали
    std::vector<OccurrencePath> paths; // детали тела
};

struct ClearancePair {
    std::size_t a = 0;  // индексы в ClearanceReport::bodies
    std::size_t b = 0;
    ClearanceKind kind = ClearanceKind::Violation;
    double distance = 0.0;  // мм
    Vec3 pointA = Vec3::Zero();  // ближайшие точки, мировая СК
    Vec3 pointB = Vec3::Zero();
};

struct ClearanceReport {
    std::vector<ClearanceBody> bodies;
    std::vector<ClearancePair> pairs;  // по возрастанию расстояния
    std::size_t totalPairs = 0;        // n(n−1)/2 с учётом includeSameTopLevel
    std::size_t candidatePairs = 0;    // габариты ближе порога
    std::size_t violations = 0;
    std::size_t contacts = 0;
    // Наименьшее расстояние среди проверенных пар; пусто, если проверять было нечего.
    std::optional<double> minimum;
};

// Ошибки: InvalidInput (порог < 0, группа пуста, путь не найден, деталь в двух группах), ошибки
// развёртки и OCCT.
kernel::Result<ClearanceReport> checkClearance(const AssemblyDocument& document, const ClearanceOptions& options = {});

struct MinimumDistance {
    double distance = 0.0;  // мм; 0 — касание или пересечение
    Vec3 pointA = Vec3::Zero();
    Vec3 pointB = Vec3::Zero();
};

// Наименьшее расстояние между двумя группами (без порога). Ошибки — как у checkClearance.
kernel::Result<MinimumDistance> minimumDistance(const AssemblyDocument& document, const ClearanceGroup& a,
                                                const ClearanceGroup& b);

// ---- соосность отверстий (раздел 3)

struct CoaxialityOptions {
    double tolerance = 0.1;          // мм: смещение осей больше — отклонение
    double angleTolerance = 0.5;     // градусы: непараллельность больше — отклонение
    double diameterTolerance = 1e-3; // мм: разность диаметров больше — разные диаметры
    // Пара отверстий — кандидат, если оси составляют угол не больше matchAngle (градусы) и
    // смещение не больше searchDistance (мм; 0 — наибольший из радиусов).
    double matchAngle = 5.0;
    double searchDistance = 0.0;
    // Отверстие — цилиндрические грани с материалом снаружи и угловым охватом не меньше minCoverage
    // (радианы; прочие — скругления и концы пазов — не отверстия).
    double minCoverage = 3.1;
    bool includeSameTopLevel = true;  // пары деталей одной подсборки верхнего уровня
    bool reportAligned = true;        // в отчёте и пары в допуске (status Ok)
};

struct Hole {
    OccurrencePath path;     // деталь
    std::string pathName;
    std::vector<std::uint32_t> faces;  // индексы граней детали (TopExp::MapShapes)
    Vec3 point = Vec3::Zero();         // точка оси, мировая СК (середина отверстия по оси)
    Vec3 direction = Vec3::UnitZ();    // ось, единичный вектор
    double radius = 0.0;
    double length = 0.0;               // протяжённость по оси, мм
};

struct CoaxialPair {
    std::size_t a = 0;  // индексы в CoaxialityReport::holes
    std::size_t b = 0;
    double offset = 0.0;       // мм: смещение осей
    double angle = 0.0;        // градусы: угол между осями (0..90)
    double diameterA = 0.0;
    double diameterB = 0.0;
    bool offsetExceeded = false;
    bool angleExceeded = false;
    bool diameterDiffers = false;
    bool ok() const { return !offsetExceeded && !angleExceeded && !diameterDiffers; }
};

struct CoaxialityReport {
    std::vector<Hole> holes;
    std::vector<CoaxialPair> pairs;  // порядок: по убыванию смещения
    std::size_t deviations = 0;      // пар с отклонением
};

kernel::Result<CoaxialityReport> checkCoaxiality(const AssemblyDocument& document, const CoaxialityOptions& options = {});

}  // namespace bendcore::assembly_v2
