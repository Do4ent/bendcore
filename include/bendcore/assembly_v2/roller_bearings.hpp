#pragma once

// Роликовые подшипники библиотеки стандартных изделий (docs/assembly/FASTENERS.md, раздел 8.7):
//  • радиальные с короткими цилиндрическими роликами ГОСТ 8328-75 / ISO 15, серии 2 и 3
//    (ISO: серии размеров 02 и 03), d = 20…60 мм: N (без бортов на наружном кольце, ГОСТ 2000),
//    NF (один борт на наружном, ГОСТ 12000), NU (без бортов на внутреннем, ГОСТ 32000),
//    NJ (один борт на внутреннем, ГОСТ 42000), NUP (борт и приставное упорное кольцо на
//    внутреннем, ГОСТ 92000);
//  • конические однорядные ГОСТ 27365-87 / ISO 355, серии 7200А (ISO 302xx), 7300А (303xx),
//    7500А (322xx), d = 20…60 мм.
// Модель — кольца (тела вращения профиля со скруглениями r монтажных кромок, бортами и
// дорожками) и ролики отдельными телами одной детали, атрибуты «bearing.*» на всех гранях (для
// условного изображения ГОСТ 2.420), свойства для BOM и спецификации, именованные грани для
// сопряжений «Bearing:<роль>» — те же роли, что у шариковых (bearing_roles), плюс роли ниже.
//
// Размеры d, D, B (T, C), r записаны по памяти без доступа к официальному тексту стандартов и
// ТРЕБУЮТ СВЕРКИ (rollerBearingTableInfo(...).verified == false,
// docs/STANDARDS_VERIFICATION.md). Внутренняя геометрия (ролики, борта, угол контакта)
// стандартами не нормируется — она условная (RollerBearingInternals).

#include <bendcore/assembly_v2/bearings.hpp>

#include <string>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::fasteners {

enum class RollerBearingType {
    CylindricalN,   // ГОСТ 8328 тип 2000 / ISO N: внутреннее кольцо с двумя бортами
    CylindricalNU,  // ГОСТ 8328 тип 32000 / ISO NU: наружное кольцо с двумя бортами
    Tapered,        // ГОСТ 27365 тип 7000 / ISO 355: конический однорядный
    CylindricalNF,  // ГОСТ 8328 тип 12000 / ISO NF: внутреннее — два борта, наружное — один
    CylindricalNJ,  // ГОСТ 8328 тип 42000 / ISO NJ: наружное — два борта, внутреннее — один
    CylindricalNUP, // ГОСТ 8328 тип 92000 / ISO NUP: как NJ и приставное упорное кольцо
};

struct RollerBearingRow {
    RollerBearingType type = RollerBearingType::CylindricalNU;
    std::string number;  // условное обозначение ГОСТ: «32205», «2306», «7205А» (А — кириллица)
    std::string iso;     // обозначение ISO: «NU205», «N306», «30205»
    int series = 0;      // цилиндрические: 2, 3; конические: 302, 303, 322 (серия ISO)
    double d = 0;        // диаметр отверстия (внутреннего кольца)
    double D = 0;        // наружный диаметр (наружного кольца)
    double B = 0;        // ширина внутреннего кольца (цилиндрический — ширина подшипника)
    double C = 0;        // ширина наружного кольца (цилиндрический: = B)
    double T = 0;        // монтажная высота (цилиндрический: = B)
    double r = 0;        // координата монтажной фаски колец r_s min (одна на все кромки)
};

// Строка каталога по обозначению ГОСТ («32205», «2205», «7205А», также «7205A» латиницей) или
// ISO («NU205», «N205», «30205»). Ошибки: Unsupported — обозначения нет в каталоге (сообщение
// перечисляет ряд ГОСТ).
kernel::Result<RollerBearingRow> rollerBearingRow(const std::string& designation);
// Обозначения ГОСТ всего каталога: 2204…, 2304…, 12204…, 12304…, 32204…, 32304…, 42204…,
// 42304…, 92204…, 92304… (d = 20…60), 7204А…7212А, 7304А…, 7504А…7512А.
std::vector<std::string> rollerBearingNumbers();
BearingTableInfo rollerBearingTableInfo(RollerBearingType type);

// Условная внутренняя геометрия (docs/assembly/FASTENERS.md, 8.7.2).
// Цилиндрический: Dw = 0,25·(D − d), Lw = 0,6·B, Dpw = (d + D)/2, Z = ⌊π·Dpw / (1,25·Dw)⌋;
// дорожки на Dpw/2 ∓ (Dw/2 + clearance/2); борта — до Dpw/2 ∓ 0,25·Dw, торцы бортов на
// B/2 ∓ (Lw/2 + axialGap).
// Конический: ось ролика наклонена к оси подшипника на β = 12° и проходит через вершину apex
// на оси (z = apexZ) и точку (Dpw/2, T/2); средний диаметр ролика Dw = 0,22·(D − d), длина
// Lw = 0,7·C, половина угла конуса ролика γ = asin(Dw / (2·Lm)), Lm = Dpw / (2 sin β); дорожки —
// конусы с вершиной apex и половиной угла αo = β + γ (наружное кольцо, угол контакта α) и
// αi = β − γ (внутреннее); ролик — усечённый конус с половиной угла γ − δ, δ = asin(clearance /
// (2·l1)) — зазор clearance/2 у малого торца; торцы ролика на расстояниях l1, l2 = Lm ∓ Lw/2 от
// вершины по оси ролика; борта внутреннего кольца — z ∈ [0, zBigRib] (большой) и
// [zSmallRib, B] (малый), высота 0,35·Dw и 0,2·Dw над дорожкой.
struct RollerBearingInternals {
    double Dw = 0;          // диаметр ролика (конический — в середине длины)
    double Lw = 0;          // длина ролика
    double Dpw = 0;         // диаметр окружности центров роликов (в середине длины)
    int Z = 0;              // число роликов
    double clearance = 0;   // радиальный зазор (сумма по двум дорожкам)
    double axialGap = 0;    // зазор между торцом ролика и бортом
    // Цилиндрический.
    double innerRaceway = 0;  // диаметр дорожки внутреннего кольца
    double outerRaceway = 0;  // диаметр дорожки наружного кольца
    double ribDiameter = 0;   // диаметр бортов (N, NF — внутреннего; NU, NJ, NUP — наружного кольца)
    // NF: диаметр борта наружного кольца; NJ, NUP: диаметр борта внутреннего; иначе 0.
    double secondRibDiameter = 0;
    double looseRingGap = 0;  // NUP: зазор между внутренним кольцом и упорным кольцом (условный)
    // Конический (углы в радианах).
    double beta = 0;          // наклон оси ролика
    double gamma = 0;         // половина угла конуса ролика (до уменьшения на δ)
    double rollerHalfAngle = 0;  // γ − δ
    double cupAngle = 0;      // αo — угол контакта
    double coneAngle = 0;     // αi
    double apexZ = 0;
    double l1 = 0, l2 = 0;    // расстояния торцов ролика от вершины по его оси
    double zBigRib = 0;       // торец большого борта
    double zSmallRib = 0;     // торец малого борта
    double bigRibDiameter = 0;
    double smallRibDiameter = 0;
};
// Ошибки: InvalidInput — кольца или борта тоньше скругления r (в каталоге не встречается).
kernel::Result<RollerBearingInternals> rollerBearingInternals(const RollerBearingRow& row);

// Роли граней роликовых подшипников, кроме общих (Bore, Outer, InnerFace1/2, OuterFace1/2,
// InnerRaceway, OuterRaceway, InnerShoulder1/2, OuterShoulder1/2, BoreRound1/2, OuterRound1/2):
//  InnerRibFace1/2, OuterRibFace1/2 — торцы бортов, обращённые к роликам (по z);
//  Roller1…RollerZ — боковые поверхности роликов (по углу от +X).
// Торцы: цилиндрический — InnerFace1/OuterFace1 при z = 0, …2 при z = B; конический —
// InnerFace1 — широкий торец внутреннего кольца (z = 0), InnerFace2 — z = B, OuterFace1 —
// узкий торец наружного кольца (z = T − C), OuterFace2 — широкий (z = T).
namespace bearing_roles {
inline constexpr const char* kInnerRibFace = "InnerRibFace";
inline constexpr const char* kOuterRibFace = "OuterRibFace";
inline constexpr const char* kRoller = "Roller";
}  // namespace bearing_roles

// Модель в собственной СК: ось — Z; цилиндрический — z ∈ [0, B]; конический — внутреннее
// кольцо z ∈ [0, B] (широкий торец z = 0), наружное z ∈ [T − C, T]. Тела: наружное кольцо,
// внутреннее кольцо, Z роликов (не касаются колец и друг друга). Сепаратор не моделируется.
struct RollerBearing {
    RollerBearingRow row;
    RollerBearingInternals internals;
    TopoDS_Shape shape;
    std::shared_ptr<const modeling::NamedShape> elementMap;
    BearingAttributes attributes;
    // name «Подшипник», designation «Подшипник 32205 ГОСТ 8328-75» /
    // «Подшипник 7205А ГОСТ 27365-87», equivalentDesignation «Подшипник NU205 ISO 15» /
    // «Подшипник 30205 ISO 355».
    FastenerProperties properties;
    std::vector<std::pair<std::string, double>> dimensions;  // d, D, B, C, T, r, Dw, Lw, Dpw, Z (+ alpha, °)
    std::optional<StandardSource> standard;  // table row (F5a)

    std::optional<double> dimension(const std::string& key) const;
};

// Ошибки: Unsupported — нет в каталоге; InvalidInput — rollerBearingInternals; OperationFailed — OCCT.
kernel::Result<RollerBearing> makeRollerBearing(const std::string& designation);

PartData toPartData(const RollerBearing& bearing);
// Как у шариковых: наименование — полное обозначение, материал ШХ15, sectionCut = true.
PartProperties toPartProperties(const RollerBearing& bearing);
kernel::Result<DefinitionId> addBearingPart(AssemblyDocument& document, const RollerBearing& bearing);

}  // namespace bendcore::assembly_v2::fasteners
