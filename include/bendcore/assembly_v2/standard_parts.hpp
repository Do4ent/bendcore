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

struct StandardPart {
    StandardFamily family = StandardFamily::BallRadial;
    std::string key;  // обозначение типоразмера в реестре
    TopoDS_Shape shape;
    std::shared_ptr<const modeling::NamedShape> elementMap;
    FastenerProperties properties;
    std::vector<PartMateReference> mateReferences;
    // Табличные размеры и условные размеры модели (Dw, Lw, Dpw, Z и т. п.).
    std::vector<std::pair<std::string, double>> dimensions;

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
kernel::Result<StandardPart> makeStandardPart(StandardFamily family, const std::string& designation);

PartData toPartData(const StandardPart& part);
// Наименование — полное обозначение (ГОСТ 2.106), материал и плотность; подшипники рассекаются
// в разрезах сборки, кольца, уплотнения и манжеты — по общему правилу.
PartProperties toPartProperties(const StandardPart& part);
kernel::Result<DefinitionId> addStandardPart(AssemblyDocument& document, const StandardPart& part);

}  // namespace bendcore::assembly_v2::fasteners
