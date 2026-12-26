#pragma once

// Стандартные изделия уровня 2 (docs/assembly/FASTENERS.md, разделы 10–13): двухрядные
// самоустанавливающиеся шариковые ГОСТ 5720 и двухрядные роликовые ISO 15 (NN30), игольчатые
// ГОСТ 4657 / ISO 1206, упорные шариковые ГОСТ 7872 / ISO 104, стопорные кольца ГОСТ 13942,
// 13943 / DIN 471, 472, кольца круглого сечения ISO 3601 и манжеты ГОСТ 8752. Общий реестр
// семейств включает и подшипники разделов 8 (шариковые ГОСТ 8338, роликовые ГОСТ 8328, 27365)
// — по нему изделие вставляется в сборку (WASM asmInsertStandardPart, панель «Стандартные
// изделия»).
//
// Модель — деталь с ролями граней «<Feature>:<роль>», ссылками сопряжений «Ось» и «Упор»,
// массой (объём × плотность) и свойствами для BOM и спецификации.
//
// Размеры записаны по памяти без доступа к текстам стандартов и ТРЕБУЮТ СВЕРКИ
// (standardFamilies()[i].verified == false, docs/qa/STANDARD_TABLES_CHECKLIST.md). Внутренняя
// геометрия подшипников, проушин колец и манжет стандартами здесь не задаётся — она условная.

#include <bendcore/assembly_v2/fasteners.hpp>
#include <bendcore/assembly_v2/roller_bearings.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::fasteners {

enum class StandardFamily {
    BallRadial,         // ГОСТ 8338 / ISO 15 (bearings.hpp)
    RollerCylindrical,  // ГОСТ 8328 / ISO 15 (roller_bearings.hpp)
    RollerTapered,      // ГОСТ 27365 / ISO 355 (roller_bearings.hpp)
    BallSelfAligning,   // ГОСТ 5720 / ISO 15: двухрядные сферические 12xx, 13xx
    RollerDoubleRow,    // ISO 15 серия 30: двухрядные цилиндрические NN30xx
    NeedleRoller,       // ГОСТ 4657 / ISO 1206: игольчатые NA49xx
    ThrustBall,         // ГОСТ 7872 / ISO 104: упорные одинарные 8100 (511xx), 8200 (512xx)
    CirclipShaftDin,    // DIN 471: кольцо стопорное наружное (на вал)
    CirclipShaftGost,   // ГОСТ 13942
    CirclipBoreDin,     // DIN 472: кольцо стопорное внутреннее (в отверстие)
    CirclipBoreGost,    // ГОСТ 13943
    ORing,              // ISO 3601: кольцо круглого сечения
    LipSeal,            // ГОСТ 8752: манжета армированная
    // Этап D1b.
    ORingGost,            // ГОСТ 9833: кольцо круглого сечения
    SplitPinGost,         // ГОСТ 397: шплинт
    SplitPinIso,          // ISO 1234: шплинт
    RivetRoundHead,       // ГОСТ 10299: заклёпка с полукруглой головкой
    RivetCountersunk,     // ГОСТ 10300: заклёпка с потайной головкой
    LockWasherTab,        // ГОСТ 13463: шайба стопорная с лапкой
    SetScrewCone,         // ГОСТ 1476: винт установочный с коническим концом
    SetScrewFlat,         // ГОСТ 1477: с плоским концом
    SetScrewDog,          // ГОСТ 1478: с цилиндрическим концом
    SetScrewCup,          // ГОСТ 1479: с засверленным концом
    CastleNut,            // ГОСТ 5918: гайка прорезная и корончатая
    CompressionSpring,    // ГОСТ 13765: пружина сжатия
    ExtensionSpring,      // ГОСТ 13765: пружина растяжения
    SplineShaftStraight,  // ГОСТ 1139: прямобочное шлицевое соединение, вал
    SplineHubStraight,    // ГОСТ 1139: то же, втулка
    SplineShaftInvolute,  // ГОСТ 6033: эвольвентное шлицевое соединение, вал
    SplineHubInvolute,    // ГОСТ 6033: то же, втулка
    WoodruffKey,          // ГОСТ 24071: шпонка сегментная
    // Этап F5b.
    SphericalRoller,      // ГОСТ 5721 / ISO 15: роликовый радиальный сферический двухрядный 222xx, 223xx
};

struct StandardFamilyInfo {
    StandardFamily family = StandardFamily::BallRadial;
    std::string id;        // «ball-self-aligning»
    std::string standard;  // «ГОСТ 5720-75 / ISO 15»
    std::string source;
    std::string verification;
    bool verified = false;
};
std::vector<StandardFamilyInfo> standardFamilies();
const StandardFamilyInfo& standardFamilyInfo(StandardFamily family);
std::optional<StandardFamily> standardFamilyFromId(const std::string& id);

// Обозначения типоразмеров семейства (ключи makeStandardPart).
std::vector<std::string> standardDesignations(StandardFamily family);

// Табличные размеры типоразмера (пары «обозначение размера — значение, мм»), без построения
// модели. Семейства разделов 8 тоже поддерживаются. Ошибки: Unsupported.
kernel::Result<std::vector<std::pair<std::string, double>>> standardDimensions(StandardFamily family,
                                                                               const std::string& designation);

// Длины (мм), которые принимает типоразмер (заклёпки, шплинты, установочные винты, шлицы); пусто —
// у семейства нет параметра длины.
std::vector<double> standardLengths(StandardFamily family, const std::string& designation);
// Длина, которая берётся без указания (0 — у семейства нет параметра длины).
double standardDefaultLength(StandardFamily family, const std::string& designation);

struct StandardPart {
    StandardFamily family = StandardFamily::BallRadial;
    std::string key;  // обозначение типоразмера в реестре
    TopoDS_Shape shape;
    std::shared_ptr<const modeling::NamedShape> elementMap;
    FastenerProperties properties;
    std::vector<PartMateReference> mateReferences;
    // Табличные размеры и условные размеры модели (Dw, Lw, Dpw, Z и т. п.).
    std::vector<std::pair<std::string, double>> dimensions;
    std::optional<StandardSource> standard;  // table row (F5a)

    std::optional<double> dimension(const std::string& key) const;
};

// Плотности (справочные, кг/м³): пружинная сталь 65Г, резина.
inline constexpr double kSpringSteelDensity = 7850.0;
inline constexpr double kRubberDensity = 1300.0;       // кольца круглого сечения (НБК)
inline constexpr double kLipSealDensity = 1400.0;      // манжета: условная усреднённая (резина + каркас)

// Имена ссылок сопряжений стандартных изделий (ASSEMBLY_DOCUMENT.md, раздел 18).
inline constexpr const char* kAxisReference = "Ось";
inline constexpr const char* kSeatReference = "Упор";

// Модель типоразмера. Ось — Z. Ошибки: Unsupported — нет в ряду (сообщение перечисляет ряд);
// InvalidInput — условная геометрия не помещается; OperationFailed — OCCT.
// length — из standardLengths (без значения — standardDefaultLength); у семейств без длины
// заданная длина — InvalidInput.
kernel::Result<StandardPart> makeStandardPart(StandardFamily family, const std::string& designation,
                                              std::optional<double> length = std::nullopt);

// Compression spring of GOST 13765 geometry (closed ground ends) with free parameters, for the
// generator: endCoils in total, `length` between the ground faces "Spring:End1" (z = 0) and "Spring:End2".
kernel::Result<StandardPart> makeCompressionSpring(double wire, double meanDiameter, double coils, double endCoils,
                                                   double length);

// ---- positions of springs (GOST 13766...13776, F5b, docs/assembly/FASTENERS.md, 15.1)

// Row of the table "spring-position" (data/standards/spring-position.json). The built-in table is empty:
// the positions are entered by a person from the text of the standards (user or project level).
struct SpringPosition {
    std::string designation;  // standard number and position: "13766-12"
    std::string classGrade;   // class and grade: "1-1"
    double F3 = 0;            // the largest force, N
    double d = 0;             // wire diameter, mm
    double D1 = 0;            // outer diameter of the spring, mm
    double c1 = 0;            // stiffness of one coil, N/mm
    double s3 = 0;            // deflection of one coil at F3, mm
    bool verified = false;
};
std::vector<SpringPosition> springPositions();
std::optional<SpringPosition> springPosition(const std::string& designation);

// Self-consistency of a position: c1 against G d^4 / (8 D^3), D = D1 - d, and s3 against F3 / c1
// (the standard prints rounded values, the tolerance is data::kSpringPositionTolerance).
struct SpringPositionCheck {
    double c1Formula = 0, s3Formula = 0;
    double c1Deviation = 0, s3Deviation = 0;  // relative
    std::vector<std::string> issues;          // empty: consistent
};
SpringPositionCheck checkSpringPosition(const SpringPosition& position);

// Key "d x D1 x n" of the spring of the position with n working coils (the key of makeStandardPart).
std::string springPositionKey(const SpringPosition& position, int coils);
// The spring of a position: makeStandardPart(family, springPositionKey(...)). Errors: Unsupported - the
// position is not in the table, or the spring with these d, D1 and n is not in the table of the family.
kernel::Result<StandardPart> makeSpringAtPosition(StandardFamily family, const std::string& position, int coils);

PartData toPartData(const StandardPart& part);
// Наименование — полное обозначение (ГОСТ 2.106), материал и плотность; подшипники рассекаются
// в разрезах сборки, кольца, уплотнения и манжеты — по общему правилу.
PartProperties toPartProperties(const StandardPart& part);
kernel::Result<DefinitionId> addStandardPart(AssemblyDocument& document, const StandardPart& part);

// ---- update of the inserted parts after a table changed (F5a, docs/assembly/STANDARD_DATA.md)

// Part definitions built from a table row (standard parts, fasteners, keys, bearings) whose table
// version or row data differ from the loaded tables.
std::vector<DefinitionId> outdatedStandardParts(const AssemblyDocument& document);

struct StandardUpdateReport {
    std::vector<DefinitionId> updated;
    // Outdated parts left as they are: "<name>: <reason>" (row removed, model cannot be built).
    std::vector<std::string> failed;
    std::vector<MateId> brokenMates;  // mates that lost their faces
};

// Rebuilds every outdated part with the current row and replaces its geometry: components and mates
// stay (mates are resolved again by element names). A name entered by the user stays; the generated
// designation follows the new model.
kernel::Result<StandardUpdateReport> updateStandardParts(AssemblyDocument& document);

}  // namespace bendcore::assembly_v2::fasteners
