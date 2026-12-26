#pragma once

// Библиотека стандартного крепежа ГОСТ/ISO (фаза 3, п. 5 docs/ROADMAP_GENERAL_CAD.md;
// docs/assembly/FASTENERS.md): таблицы размеров, параметрические твердотельные модели OCCT
// (резьба условная: стержень номинального диаметра + атрибуты резьбы), свойства для BOM и
// спецификации, именованные грани для сопряжений и постановка пакета «болт — шайбы — гайка»
// в отверстия детали документа сборки.
//
// Размеры таблиц взяты по памяти из стандартов без доступа к их официальному тексту и
// ТРЕБУЮТ СВЕРКИ С ОФИЦИАЛЬНЫМ ИЗДАНИЕМ (tableInfo().verified == false).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/naming.hpp>

#include <TopoDS_Shape.hxx>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::fasteners {

enum class FastenerKind {
    HexBolt,          // болт с шестигранной головкой
    SocketHeadScrew,  // винт с цилиндрической головкой и шестигранным углублением
    HexNut,           // гайка шестигранная
    PlainWasher,      // шайба плоская
    SpringWasher,     // шайба пружинная
    ParallelPin,      // штифт цилиндрический
};

enum class FastenerStandard {
    Gost7798,   // Болт ГОСТ 7798-70
    Iso4014,    // Болт ISO 4014 (резьба на части стержня)
    Iso4017,    // Болт ISO 4017 (резьба на всю длину)
    Gost11738,  // Винт ГОСТ 11738-84
    Iso4762,    // Винт ISO 4762
    Gost5915,   // Гайка ГОСТ 5915-70
    Iso4032,    // Гайка ISO 4032
    Gost11371,  // Шайба ГОСТ 11371-78 (исполнение 1)
    Iso7089,    // Шайба ISO 7089
    Gost6402,   // Шайба пружинная ГОСТ 6402-70 (нормальная, Н)
    Gost3128,   // Штифт ГОСТ 3128-70
    Iso2338,    // Штифт ISO 2338
};

const char* toString(FastenerKind kind) noexcept;
// Обозначение стандарта: «ГОСТ 7798-70», «ISO 4014».
const char* toString(FastenerStandard standard) noexcept;
FastenerKind kindOf(FastenerStandard standard) noexcept;
bool isGost(FastenerStandard standard) noexcept;
// Стандарт другой системы с той же конструкцией (ГОСТ 7798 ↔ ISO 4014 и т. п.); у
// ГОСТ 6402 соответствия в ISO нет.
std::optional<FastenerStandard> counterpart(FastenerStandard standard) noexcept;
std::vector<FastenerStandard> allStandards();

// ---- таблицы размеров (мм)

// Шаг крупной резьбы по номинальному диаметру (ISO 261 / ГОСТ 8724).
std::optional<double> coarsePitch(int nominalDiameter) noexcept;
// Внутренний диаметр наружной резьбы d3 = d − 1,226869·P (ISO 68-1 / ГОСТ 9150, H = 0,866025·P).
double externalMinorDiameter(double d, double pitch) noexcept;
// Ряд мелких шагов для крепежа с мелкой резьбой по номинальному диаметру, мм (ISO 261 /
// ГОСТ 8724, ГОСТ 24705; размеры болтов ISO 8765/8676, гаек ISO 8673): М8×1, М10×1,25 и ×1,
// М12×1,5 и ×1,25, М14×1,5, М16×1,5, М20×2 и ×1,5, М24×2; для других диаметров — пусто.
// Требует сверки (docs/STANDARDS_VERIFICATION.md).
std::vector<double> finePitches(int nominalDiameter);
// Стандарт, по которому записывается обозначение крепежа с мелким шагом: ISO 4014 → ISO 8765,
// ISO 4017 → ISO 8676, ISO 4762 → ISO 12474, ISO 4032 → ISO 8673; стандарты ГОСТ охватывают
// оба шага (ГОСТ 7798, 11738, 5915) — тот же стандарт; шайбы и штифты — nullopt.
std::optional<std::string> finePitchStandard(FastenerStandard standard);

// Классы прочности (docs/assembly/FASTENERS.md, раздел «Классы прочности»):
// болты и винты — ГОСТ 1759.4 / ISO 898-1 («4.6» … «12.9», «9.8» — только до М16);
// гайки — ГОСТ 1759.5 / ISO 898-2 («5», «6», «8», «10», «12»). Ряд по стандарту изделия:
// ГОСТ 7798 — весь ряд ISO 898-1; ISO 4014/4017 — 5.6, 8.8, 9.8, 10.9; винты ГОСТ 11738 и
// ISO 4762 — 8.8, 10.9, 12.9; ГОСТ 5915 — 5, 6, 8, 10, 12; ISO 4032 — 6, 8, 10. Шайбы и
// штифты — пусто (классов прочности нет). Требует сверки.
std::vector<std::string> strengthClasses(FastenerStandard standard, int nominalDiameter);
// Стандарт класса прочности: «ГОСТ 1759.4-87» / «ISO 898-1» (болты, винты),
// «ГОСТ 1759.5-87» / «ISO 898-2» (гайки); иначе nullptr.
const char* strengthClassStandard(FastenerStandard standard) noexcept;

struct HexBoltRow {
    int d = 0;
    double pitch = 0;
    double s = 0;                  // размер под ключ
    double k = 0;                  // высота головки (номинальная)
    std::optional<double> eMin;    // наименьший диаметр описанной окружности (если указан в таблице)
};

struct SocketScrewRow {
    int d = 0;
    double pitch = 0;
    double dk = 0;  // диаметр головки (наибольший)
    double k = 0;   // высота головки (= d)
    double s = 0;   // размер шестигранного углубления под ключ
    double t = 0;   // глубина углубления (наименьшая)
};

struct HexNutRow {
    int d = 0;
    double pitch = 0;
    double s = 0;
    double m = 0;  // высота гайки
    std::optional<double> eMin;
};

struct WasherRow {
    int d = 0;      // номинальный диаметр резьбы крепежа
    double d1 = 0;  // внутренний диаметр
    double d2 = 0;  // наружный диаметр
    double h = 0;   // толщина
};

struct SpringWasherRow {
    int d = 0;
    double d1 = 0;  // внутренний диаметр
    double s = 0;   // толщина
    double b = 0;   // ширина сечения
};

struct PinRow {
    int d = 0;
    double c = 0;  // фаска на торцах (≈)
};

// Таблица стандарта: сведения об источнике и статус сверки.
struct TableInfo {
    FastenerStandard standard{};
    std::string source;        // откуда взяты значения
    std::string verification;  // статус сверки
    bool verified = false;     // сверено с официальным изданием
    std::vector<int> sizes;    // номинальные диаметры в таблице
};

TableInfo tableInfo(FastenerStandard standard);

// Ошибки: InvalidInput — стандарт другого вида; Unsupported — размера нет в таблице
// (сообщение перечисляет доступный ряд).
kernel::Result<HexBoltRow> hexBoltRow(FastenerStandard standard, int d);
kernel::Result<SocketScrewRow> socketScrewRow(FastenerStandard standard, int d);
kernel::Result<HexNutRow> hexNutRow(FastenerStandard standard, int d);
kernel::Result<WasherRow> washerRow(FastenerStandard standard, int d);
kernel::Result<SpringWasherRow> springWasherRow(FastenerStandard standard, int d);
kernel::Result<PinRow> pinRow(FastenerStandard standard, int d);

// ---- модели

struct FastenerSpec {
    FastenerStandard standard = FastenerStandard::Iso4014;
    int size = 0;         // номинальный диаметр резьбы (штифт — диаметр), мм
    double length = 0.0;  // болт, винт: длина стержня l без головки; штифт: длина; иначе не используется
    // Шаг резьбы болта, винта, гайки, мм: 0 — крупный (coarsePitch); иначе — мелкий из
    // finePitches(size) (шаг, равный крупному, — тоже крупный).
    double pitch = 0.0;
    // Класс прочности: пусто — не указан (в обозначение не входит); иначе — из strengthClasses.
    std::string strengthClass;
};

// Условная резьба: геометрия — цилиндр номинального диаметра (наружная) или отверстие
// номинального диаметра (внутренняя); параметры — для чертежа и спецификации.
struct ThreadAttributes {
    bool present = false;
    bool internal = false;
    double nominalDiameter = 0.0;
    double pitch = 0.0;
    double minorDiameter = 0.0;  // наружная: d3; внутренняя: D1 = D − 1,082532·P
    double length = 0.0;         // длина резьбы от торца стержня (гайка — высота)
    std::string designation;     // «M10» (крупный шаг), «M12×1,25» (мелкий)
    bool fine = false;           // мелкий шаг
};

inline constexpr const char* kSpecificationSection = "Стандартные изделия";
inline constexpr double kSteelDensity = 7850.0;  // кг/м³

struct FastenerProperties {
    std::string name;            // «Болт», «Гайка», «Шайба», «Шайба пружинная», «Винт», «Штифт»
    std::string designation;     // по своему стандарту: «Болт М10×40 ГОСТ 7798-70», «ISO 4032 - M10»
    // По стандарту-соответствию, если его таблица даёт те же размеры для этого типоразмера;
    // иначе пусто (размеры различаются — изделия не взаимозаменяемы).
    std::string equivalentDesignation;
    std::string section = kSpecificationSection;
    // «Сталь»; с классом прочности — «Сталь, класс прочности 8.8 ГОСТ 1759.4-87».
    std::string material = "Сталь";
    std::string strengthClass;  // как в FastenerSpec
    double density = kSteelDensity;
    double volume = 0.0;  // мм³ (BRepGProp)
    double mass = 0.0;    // кг: volume·1e-9·density
};

// Роли граней: имя в карте элементов — "Fastener:<роль>".
namespace roles {
inline constexpr const char* kFeature = "Fastener";
inline constexpr const char* kBearing = "Bearing";      // опорная поверхность (под головкой, торец гайки/шайбы z = 0)
inline constexpr const char* kTop = "Top";              // противоположный торец (головка, гайка, шайба)
inline constexpr const char* kShank = "Shank";          // цилиндр стержня (ось), болт/винт/штифт
inline constexpr const char* kBore = "Bore";            // отверстие гайки и шайбы
inline constexpr const char* kTip = "Tip";              // торец стержня
inline constexpr const char* kTipChamfer = "TipChamfer";
inline constexpr const char* kHeadChamfer = "HeadChamfer";
inline constexpr const char* kTopChamfer = "TopChamfer";      // гайка: фаска со стороны Top
inline constexpr const char* kBearingChamfer = "BearingChamfer";
inline constexpr const char* kOuter = "Outer";          // наружный цилиндр шайбы, головки винта
inline constexpr const char* kSocket = "Socket";        // боковые грани углубления: Socket1…6
inline constexpr const char* kSocketBottom = "SocketBottom";
inline constexpr const char* kFlat = "Flat";            // грани шестигранника: Flat1…6
inline constexpr const char* kSlot = "Slot";            // разрез пружинной шайбы: Slot1, Slot2
inline constexpr const char* kEnd = "End";              // штифт: торцы End1 (z = 0), End2 (z = l)
inline constexpr const char* kEndChamfer = "EndChamfer";  // штифт: EndChamfer1, EndChamfer2
}  // namespace roles

// Полное имя грани в карте элементов: "Fastener:Bearing".
std::string faceName(const std::string& role);

// Модель крепежа в собственной СК: ось — Z.
//  болт, винт: опорная поверхность головки z = 0 (нормаль −Z), головка z ∈ [0, k],
//              стержень z ∈ [−l, 0];
//  гайка, шайбы: z ∈ [0, высота], Bearing — торец z = 0, Top — z = высота;
//  штифт: z ∈ [0, l].
struct Fastener {
    FastenerSpec spec;
    FastenerKind kind = FastenerKind::HexBolt;
    TopoDS_Shape shape;
    std::shared_ptr<const modeling::NamedShape> elementMap;
    ThreadAttributes thread;
    FastenerProperties properties;
    // Размеры модели для чертежа: d, P, s, e, k, m, l, b, dk, t, d1, d2, h, c …
    std::vector<std::pair<std::string, double>> dimensions;
    std::optional<StandardSource> standard;

    std::optional<double> dimension(const std::string& key) const;
};

// The specification a fastener part was built from, read back from the table row it records (StandardSource of its
// definition); nullopt when the row is not a fastener table. Used by drawings for the thread data of the part.
std::optional<FastenerSpec> fastenerSpecOf(const StandardSource& source);

// The thread data of a bolt or a screw from the table row alone: the same values as makeFastener(spec).thread, without
// building the solid (the drawing snapshot needs them for every fastener of an assembly). nullopt for items without an
// external thread or when the row is not found.
std::optional<ThreadAttributes> fastenerThreadOf(const FastenerSpec& spec);

// Number of makeFastener calls made by the process (tests check that a cheap path does not build solids).
std::size_t makeFastenerCalls() noexcept;

// Строит модель. Ошибки: InvalidInput (длина ≤ 0 или меньше допустимой; ISO 4014 при
// l ≤ b — нужен ISO 4017; шаг не из ряда finePitches; класс прочности не из strengthClasses
// или у изделия без классов), Unsupported (размера нет в таблице), OperationFailed (OCCT).
// Обозначения с мелким шагом и классом: «Болт М12×1,25-6g×60.88 ГОСТ 7798-70»,
// «Гайка М12×1,25-6Н.8 ГОСТ 5915-70», «Болт ISO 8765 - M12 x 1,5 x 60 - 8.8»,
// «Гайка ISO 8673 - M12 x 1,5 - 8» (docs/assembly/FASTENERS.md, раздел 4).
kernel::Result<Fastener> makeFastener(const FastenerSpec& spec);

// Данные детали и свойства для документа сборки: наименование графы спецификации —
// полное обозначение по стандарту (раздел «Стандартные изделия», ГОСТ 2.106), графа
// «Обозначение» пустая; плотность — стали.
PartData toPartData(const Fastener& fastener);
PartProperties toPartProperties(const Fastener& fastener);
// addPart(обозначение, toPartData, toPartProperties).
kernel::Result<DefinitionId> addFastenerPart(AssemblyDocument& document, const Fastener& fastener);

// ---- постановка в отверстия

// Отверстие детали: цилиндрическая грань (материал снаружи цилиндра) и торцевые плоскости
// входа (со стороны головки) и выхода (со стороны гайки).
struct HoleSite {
    GeometryRef hole;
    GeometryRef entryFace;
    std::optional<GeometryRef> exitFace;
    double radius = 0.0;
    double depth = 0.0;  // расстояние между плоскостями входа и выхода (0 — выхода нет)
};

// Отверстия детали на пути `part` радиуса radius (допуск tolerance·max(1, r)), ось которых
// параллельна insertion (мировое направление от головки к концу стержня). Плоскость входа —
// смежная с отверстием плоская грань, наружная нормаль которой направлена против insertion,
// выхода — по insertion. Соосные грани одного отверстия объединяются. Порядок — по
// координатам точки входа (x, затем y, затем z, мировая СК).
// Ошибки: InvalidInput — путь, нулевое направление, отверстий нет.
kernel::Result<std::vector<HoleSite>> findHoleSites(const AssemblyDocument& document, const OccurrencePath& part,
                                                    const Vec3& insertion, double radius,
                                                    double tolerance = 1e-6);

// Пакет крепежа: болт/винт, шайбы под головку (по порядку от головки к детали),
// шайбы под гайку (от детали к гайке), гайка. Определения — детали крепежа документа
// (addFastenerPart): нужны грани Fastener:Bearing, Fastener:Shank/Bore, у шайб Fastener:Top.
struct FastenerStack {
    DefinitionId screw = 0;
    std::vector<DefinitionId> headWashers;
    std::vector<DefinitionId> nutWashers;
    std::optional<DefinitionId> nut;
};

struct StackPlacement {
    OccurrenceId screw = 0;
    std::vector<OccurrenceId> headWashers;
    std::vector<OccurrenceId> nutWashers;
    std::optional<OccurrenceId> nut;
    std::vector<MateId> mates;
    double grip = 0.0;        // от опорной поверхности головки до торца гайки (Top), мм
    double protrusion = 0.0;  // выступ стержня за торец гайки (с гайкой), мм
};

// Ставит пакет в каждое отверстие: вхождения в положении, где сопряжения уже выполнены, и
// сопряжения «соосность оси с отверстием» + «совпадение опорной поверхности с предыдущей
// поверхностью пакета (AntiAligned)». Каждая деталь пакета сохраняет поворот вокруг оси
// (1 степень свободы). Ошибки: InvalidInput — нет нужной грани у определения, ось отверстия
// не перпендикулярна плоскости входа/выхода, у отверстия нет выхода при гайке или шайбах
// под гайку, стержень короче пакета (protrusion < 0); при ошибке документ не меняется.
kernel::Result<std::vector<StackPlacement>> insertFastenerStacks(AssemblyDocument& document,
                                                                 const FastenerStack& stack,
                                                                 const std::vector<HoleSite>& sites);

// ---- smart fasteners of a hole series (B3, docs/assembly/ASSEMBLY_FEATURES.md)

// Row of nominal lengths of the bolts and screws of a standard, mm, ascending (empty for other
// kinds). Entered by hand and not checked against the standard (verified = false).
std::vector<double> standardLengths(FastenerStandard standard);
// Standard by its designation ("ISO 4017"), nullopt - unknown.
std::optional<FastenerStandard> standardFromString(const std::string& text);

struct SmartFastenerReport {
    double grip = 0.0;      // from the first entry face to the last exit face (tapped: to the tapped part), mm
    double required = 0.0;  // shortest length that satisfies the stack, mm
    double length = 0.0;    // chosen length of the row, mm
    std::string screwStandard;  // ISO 4014 is replaced by ISO 4017 when the length needs the full thread
    std::string screwDesignation;
    std::vector<StackPlacement> placements;
};

// Puts a bolt with washers and a nut (or a screw into the tapped part) into the series, the length
// being the first of the row not shorter than grip + washers + nut height + protrusion (in pitches);
// for a tapped last part: clearance thickness + washer + thread engagement. The previous fasteners of
// the series are removed. InvalidInput: no series, a nut with a tapped series or no nut with a through
// one, unknown standard, protrusion outside 1..3 pitches, no length of the row fits. No change on error.
kernel::Result<SmartFastenerReport> insertSmartFastener(AssemblyDocument& document, const std::string& series,
                                                        const SeriesFastener& fastener);
// updateHoleSeries, then the fasteners of the series are placed again (the length may change).
Status updateSeriesWithFasteners(AssemblyDocument& document, const std::string& series, const HoleSeriesSpec& spec);

// Updates (with the stored spec) every series with autoUpdate that is stale. A series that cannot be
// updated stays stale and keeps the message (HoleSeries::updateError); the rest of the document is not
// touched by it. True when the composition changed (the mates should be solved). Meant for
// HistoryOptions::afterEdit.
bool refreshStaleSeries(AssemblyDocument& document);

}  // namespace bendcore::assembly_v2::fasteners
