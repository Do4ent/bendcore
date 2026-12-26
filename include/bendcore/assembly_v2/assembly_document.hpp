#pragma once

// Документ сборки на геометрии OCCT (фаза 3, docs/assembly/ASSEMBLY_DOCUMENT.md):
// определения деталей и подсборок, вхождения с положениями, фиксация, сопряжения по ссылкам
// на грани/рёбра/вершины компонентов, решение сопряжений через bendcore_assembly_v2, замена
// компонента с переносом сопряжений, массивы компонентов (линейный, круговой, по отверстиям
// детали), импорт и экспорт STEP через bendcore_kernel_xcaf.

#include <bendcore/assembly_v2/layout.hpp>
#include <bendcore/assembly_v2/assembly_configurations.hpp>
#include <bendcore/assembly_v2/geometry_cache.hpp>
#include <bendcore/assembly_v2/representations.hpp>
#include <bendcore/assembly_v2/occt_entities.hpp>
#include <bendcore/assembly_v2/solver.hpp>
#include <bendcore/kernel/reference_mesh.hpp>
#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/shape.hpp>
#include <bendcore/kernel/xcaf_io.hpp>
#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/saved_views.hpp>

#include <TopLoc_Location.hxx>
#include <BRepTools_History.hxx>
#include <TopoDS_Shape.hxx>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace bendcore::modeling {
class PartDocument;
class FeatureRegistry;
}  // namespace bendcore::modeling

namespace bendcore::assembly_v2 {

using DefinitionId = std::uint32_t;
using OccurrenceId = std::uint32_t;
using PatternId = std::uint32_t;
using GeneratorId = std::uint32_t;
using PipeRouteId = std::uint32_t;
using ConnectorId = std::uint32_t;
using HarnessId = std::uint32_t;

// Engineering generator stored in the document (format v25, docs/assembly/GENERATORS.md): the kind
// and the parameters (a JSON object) of the calculation that made the subassembly `occurrence`.
struct GeneratorRecord {
    GeneratorId id = 0;
    std::string kind;
    std::string name;
    OccurrenceId occurrence = 0;
    std::string params;
    // Format v35: what the generator owns in the subassembly (a JSON object: components by role, mates,
    // patterns, features of the part documents, written properties). Empty: a record written before v35.
    std::string owned;
};
// Pipeline route stored in the document (format v28, docs/assembly/PIPING.md): the parameters (a JSON
// object) of the trace that made the subassembly `occurrence`.
struct PipeRouteRecord {
    PipeRouteId id = 0;
    std::string name;
    OccurrenceId occurrence = 0;
    std::string params;
};
// Connector with contacts and harness stored in the document (format v29, docs/assembly/HARNESS.md):
// the component of the connector, and the parameters (a JSON object) that made the harness subassembly.
struct ConnectorRecord {
    ConnectorId id = 0;
    std::string name;
    std::string type;
    OccurrenceId occurrence = 0;
};
struct HarnessRecord {
    HarnessId id = 0;
    std::string name;
    OccurrenceId occurrence = 0;
    std::string params;
};

// Путь вхождения: path[0] — вхождение верхнего уровня, path[k+1] — вхождение внутри
// определения path[k]. Последнее вхождение пути ссылается на деталь.
using OccurrencePath = std::vector<OccurrenceId>;
using Status = kernel::Result<std::monostate>;

// ---- геометрия детали и источники

struct PartProperties {
    std::string designation;        // обозначение
    std::string name;               // наименование; пусто — имя определения
    std::string material;
    std::optional<double> density;  // кг/м³; без плотности масса не считается
    // Рассекать ли деталь в разрезах сборочного чертежа (ГОСТ 2.305, разд. 9; ГОСТ 2.109):
    // true — рассекается всегда, false — при продольном разрезе показывается нерассечённой;
    // пусто — правило по умолчанию (docs/drawing/VIEWS.md, «Условности разрезов сборок»).
    std::optional<bool> sectionCut;
    // Примечание (графа «Примечание» спецификации ГОСТ 2.106), из свойств документа детали;
    // примечание, заданное в спецификации (SpecificationOptions::notes), его заменяет.
    std::string note;
    // Покупное изделие (docs/assembly/ANALYSIS.md, раздел 1): масса, кг, вместо «объём × плотность»
    // и центр масс в собственной СК детали, мм (пусто — центр объёма). У определения-сборки не
    // задаётся: масса сборки — сумма по составу.
    std::optional<double> massOverride;
    std::optional<std::array<double, 3>> centerOfMassOverride;
};

// Пороги и режимы анализа сборки уровня 2 (docs/assembly/ANALYSIS.md), хранятся в документе
// (формат v8, поле "analysis") и подставляются панелями анализа.
struct AnalysisSettings {
    double clearanceThreshold = 1.0;           // мм: зазор меньше — нарушение
    double coaxialityTolerance = 0.1;          // мм: смещение осей отверстий больше — отклонение
    double coaxialityAngle = 0.5;              // градусы: непараллельность осей больше — отклонение
    double diameterTolerance = 1e-3;           // мм: разность диаметров больше — разные диаметры
    double interferenceVolumeTolerance = 1e-6;  // мм³: объём не больше — не пересечение
    bool fastenerFilter = true;                // резьбовое пересечение крепежа в отверстии — не ошибка
    bool separateCoincidentFaces = true;       // совпадающие грани — отдельный класс
    bool operator==(const AnalysisSettings&) const = default;
};


// ---- датчики и настройки визуализации (формат v10, docs/assembly/ANALYSIS.md, разделы 9–10)

enum class SensorKind { Mass, Clearance, Distance };
// Условие срабатывания: Less — значение < threshold; Greater — значение > threshold; OutsideRange —
// значение вне допустимого диапазона [threshold, thresholdMax].
enum class SensorCondition { Less, Greater, OutsideRange };
const char* toString(SensorKind kind) noexcept;
const char* toString(SensorCondition condition) noexcept;
std::optional<SensorKind> sensorKindFromString(const std::string& text);
std::optional<SensorCondition> sensorConditionFromString(const std::string& text);

// Датчик: величина документа и порог. Mass — масса компонентов `a` (пусто — вся сборка), кг;
// Clearance — наименьшее расстояние между группами компонентов `a` и `b`, мм; Distance — значение
// сохранённого измерения-расстояния `measurement`, мм.
struct AssemblySensor {
    std::string id;    // "Sensor001"; пусто при добавлении — назначается
    std::string name;  // пусто — ID
    SensorKind kind = SensorKind::Mass;
    SensorCondition condition = SensorCondition::Less;
    double threshold = 0.0;
    double thresholdMax = 0.0;  // OutsideRange: верхняя граница
    std::vector<OccurrencePath> a;
    std::vector<OccurrencePath> b;
    std::string measurement;  // Distance: ID сохранённого измерения
    bool enabled = true;
    bool operator==(const AssemblySensor&) const = default;
};

enum class VisualizationMode { None, Mass, Material, Count, Property };
const char* toString(VisualizationMode mode) noexcept;
std::optional<VisualizationMode> visualizationModeFromString(const std::string& text);

// Окраска и сортировка компонентов по свойству. property — ключ свойства для режима Property
// (visualization.hpp, visualizationProperties()).
struct VisualizationSettings {
    VisualizationMode mode = VisualizationMode::None;
    std::string property = "designation";
    bool descending = true;  // порядок списка: по убыванию значения
    bool operator==(const VisualizationSettings&) const = default;
};

// Collision detection while a component is dragged (docs/assembly/COLLISION.md, format v16):
// Off - none; Highlight - the colliding components are highlighted, the move is not limited; Stop - the
// component stops at the contact. `physical` - the component pushes the other movable components
// (frictionless contact), a blocked push stops it. `sound` - the page beeps on a new collision.
enum class CollisionMode { Off, Highlight, Stop };
const char* toString(CollisionMode mode) noexcept;
std::optional<CollisionMode> collisionModeFromString(const std::string& text);

struct CollisionSettings {
    CollisionMode mode = CollisionMode::Off;
    bool physical = false;
    bool sound = true;
    bool operator==(const CollisionSettings&) const = default;
};

// ---- Motion study (C2, format v19, docs/assembly/MOTION.md)

// Law of a motor: the value of the driven quantity of the mate as a function of the time t (seconds).
// A rotary motor drives an oriented Angle mate (degrees), a linear one a Distance mate (millimetres).
enum class MotionLawKind { Constant, Table, Expression };
const char* toString(MotionLawKind kind) noexcept;
std::optional<MotionLawKind> motionLawKindFromString(const std::string& text);

struct MotionTablePoint {
    double time = 0.0;
    double value = 0.0;
    bool operator==(const MotionTablePoint&) const = default;
};

struct MotionLaw {
    MotionLawKind kind = MotionLawKind::Constant;
    // Constant: value = start + speed * t (deg or mm; deg/s or mm/s).
    double start = 0.0;
    double speed = 0.0;
    // Table: points with increasing time; the value is held before the first and after the last point.
    // smooth - cubic Hermite spline (Catmull-Rom tangents) instead of linear interpolation.
    std::vector<MotionTablePoint> table;
    bool smooth = false;
    // Expression: formula of $t (seconds) in the expression engine of the part document (docs/modeling/EXPRESSIONS.md);
    // sin and cos take degrees. The value is in deg or mm.
    std::string expression;
    bool operator==(const MotionLaw&) const = default;
};

enum class MotorKind { Rotary, Linear };
const char* toString(MotorKind kind) noexcept;

// A motor drives one mate of the root assembly: while the study runs the value of the mate is the law of the motor.
struct AssemblyMotor {
    std::string id;    // "Motor001"; empty on add - assigned
    std::string name;  // empty - the id
    MateId mate = 0;
    MotionLaw law;
    bool enabled = true;
    bool operator==(const AssemblyMotor&) const = default;
};

// A point of a component followed by the study: positions, velocities, accelerations, the trajectory.
struct MotionProbe {
    std::string id;    // "Probe001"
    std::string name;
    OccurrencePath path;  // [occurrence] or the part of a flexible subassembly
    Vec3 point = Vec3::Zero();  // in the frame of the component
    bool operator==(const MotionProbe&) const = default;
};

struct MotionStudySettings {
    double duration = 10.0;  // s
    int steps = 100;         // intervals; duration / steps is the time step
    std::vector<MotionProbe> probes;
    bool operator==(const MotionStudySettings&) const = default;
};

// Keyframe animation: positions of the top-level occurrences, their visibility, the camera and the exploded view.
struct AnimationCamera {
    Vec3 position = Vec3(0, 0, 100);
    Vec3 target = Vec3::Zero();
    Vec3 up = Vec3::UnitY();
    double fov = 45.0;  // degrees (perspective camera)
    bool operator==(const AnimationCamera&) const = default;
};

struct AnimationExplode {
    int view = -1;          // index of the exploded view; -1 - none
    double progress = 0.0;  // as in ExplodeOptions
    bool operator==(const AnimationExplode&) const = default;
};

enum class AnimationEase { Linear, Smooth };
const char* toString(AnimationEase ease) noexcept;
std::optional<AnimationEase> animationEaseFromString(const std::string& text);

struct AnimationKeyframe {
    double time = 0.0;  // s
    std::string label;
    AnimationEase ease = AnimationEase::Linear;  // of the interval that starts at the keyframe
    std::vector<std::pair<OccurrenceId, Transform>> placements;
    std::vector<std::pair<OccurrenceId, bool>> visibility;
    std::optional<AnimationCamera> camera;
    std::optional<AnimationExplode> explode;
    bool operator==(const AnimationKeyframe&) const = default;
};

struct AssemblyAnimation {
    double fps = 30.0;
    std::vector<AnimationKeyframe> keyframes;  // increasing time
    bool operator==(const AssemblyAnimation&) const = default;
};

// Массив операции детали (LinearPattern, CircularPattern, BodyLinearPattern,
// BodyCircularPattern документа детали): преобразования копий в СК детали без исходного
// экземпляра и устойчивые ключи копий — «i,j» у линейного (i — по первому направлению),
// «k» у кругового. По нему строится массив компонентов «по массиву детали» (раздел 5).
struct PartFeaturePattern {
    std::string feature;  // id операции в документе детали
    std::string label;
    std::string type;     // тип операции
    std::vector<std::string> keys;
    std::vector<Transform> transforms;
};

// Ссылка сопряжения детали (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 18): имя на элементе формы
// детали («ось», «посадка»). Вставка детали сопрягает её с компонентами, у которых есть ссылка
// с тем же именем. index — индекс элемента в TopologyIndex формы детали.
struct PartMateReference {
    std::string name;
    ElementKind kind = ElementKind::Face;
    std::uint32_t index = 0;
    EntityUse use = EntityUse::Auto;
    bool operator==(const PartMateReference&) const = default;
};

// Геометрия детали: форма в собственной СК и, если есть, карта имён элементов документа
// детали (индексы карты совпадают с kernel::TopologyIndex той же формы).
// Lengthwise stock of a part (docs/assembly/FRAMES_IN_ASSEMBLY.md, format v31): a member of a welded frame or a
// pipe. The specification sums it into the "Materials" section in metres.
struct StockPiece {
    std::string profile;      // designation of the profile or pipe, e.g. "Уголок 50x50x5 ГОСТ 8509"
    double length = 0.0;      // mm, one piece
    int quantity = 1;         // pieces in one part
    double linearMass = 0.0;  // kg/m; the mass of a piece is linearMass * length
    bool operator==(const StockPiece&) const = default;
};

// Table row a standard part was built from (F5a, format v33, docs/assembly/STANDARD_DATA.md): the
// command "update standard parts" rebuilds the parts whose row changed.
struct StandardSource {
    std::string table;        // table id: "hex-bolt-iso4014", "ball-radial", "key-parallel-gost23360"
    std::string designation;  // row
    double length = 0.0;      // bolts, screws, pins, keys, length series of a family
    double pitch = 0.0;       // fasteners: 0 - coarse
    double chamfer = 0.0;     // keys
    int execution = 0;        // keys: 1..3
    std::string strengthClass;
    int tableVersion = 1;
    std::string digest;       // data::rowDigest of the row used
    bool operator==(const StandardSource&) const = default;
};

struct PartData {
    TopoDS_Shape shape;
    std::shared_ptr<const modeling::NamedShape> elementMap;
    // Свойства исполнения детали (таблица параметров документа детали): обозначение
    // исполнения, наименование, материал и плотность по библиотеке. Пусто — источник свойств
    // не задаёт. Непустые поля дополняют свойства определения (addPartFromSource,
    // setOccurrenceConfiguration).
    std::optional<PartProperties> properties;
    // Массивы операций детали (partDataFromDocument: построенные узлы с копиями).
    std::vector<PartFeaturePattern> patterns;
    // Ссылки сопряжений документа детали (без повисших).
    std::vector<PartMateReference> mateReferences;
    // Текст документа детали (toJson), если он известен вызывающему: нужен «зеркальному компоненту»
    // для новой зеркальной детали через производную деталь (MirrorMode::NewPart). Не пишется в файл
    // сборки (в файле остаётся форма и, у зеркальной детали, текст производной детали).
    std::shared_ptr<const std::string> document;
    // Skeleton part (B2): the shape is the reference geometry of the document (planes, axes, sketches), no solid.
    bool skeleton = false;
    std::vector<StockPiece> stock;  // lengthwise stock of the part; empty: none
    std::optional<StandardSource> standard;  // standard part: the table row it was built from
    // FNV-1a (sourceTextHash) of the text of the source file the resolver read; 0 — unknown (the data did not
    // come from a file). Definition::sourceHash of a part takes it (format v36).
    std::uint64_t sourceHash = 0;
};

// Загрузка детали по пути или ID документа детали.
using PartResolver = std::function<kernel::Result<PartData>(const std::string& source)>;

// Форма детали из STEP/IGES в том виде, в каком её хранит файл сборки (встроенный BRep,
// docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 10, «Встроенный BRep»): запись BinTools с
// каноническими флагами и чтение обратно. Вставка и импорт берут эту форму, поэтому вставка в
// памяти, повтор вставки в новом модуле и загрузка сохранённого текста дают побайтно один текст
// (у детали из IGES с отдельными гранями координата направления прямой после записи и чтения
// BRep меняла знак нуля, 0.0 → −0.0, и сохранение загруженного документа отличалось от исходного).
// Ошибки — ошибки записи и чтения BRep.
kernel::Result<TopoDS_Shape> canonicalPartShape(const TopoDS_Shape& shape);

// Итоговая форма документа детали с картой элементов. Ошибка InvalidInput — пустая форма.
// Свойства (PartData::properties) — свойства документа детали (обозначение, наименование,
// материал — наименование материала библиотеки, плотность, примечание), с активным
// исполнением — его полное обозначение, наименование и материал
// (PartDocument::effectiveProperties); пусто, если документ их не задаёт.
kernel::Result<PartData> partDataFromDocument(const modeling::PartDocument& document);
// Rebuilds the shape and the element map of a skeleton from data.document with planes and axes of the given full
// size, mm (format v38). The one place that applies Definition::skeletonSize: replacePartGeometry and the loader
// call it. InvalidInput: data is not a skeleton, has no document, or the size is not finite and positive.
Status applySkeletonSize(PartData& data, double size);
// Исполнение `configuration` документа детали (пусто — базовые значения): делает его активным,
// перестраивает, возвращает форму и свойства исполнения: полное обозначение, наименование,
// материал (наименование материала библиотеки) и плотность. Ошибки InvalidInput: нет такого
// исполнения; исполнение не перестраивается (с причинами checkConfigurations).
kernel::Result<PartData> partDataFromDocument(modeling::PartDocument& document, const std::string& configuration);

// Документ детали как документ XCAF из одного прототипа-детали для writeStepAssembly
// (docs/kernel/XCAF_IO.md): форма — finalShape(), PRODUCT id — обозначение
// (effectiveProperties: с активным исполнением — его полное обозначение), name и description —
// наименование (пустое — обозначение, затем fallbackName). Пустая форма — shape пуст
// (writeStepAssembly отвечает InvalidInput).
kernel::AssemblyDocument partStepDocument(const modeling::PartDocument& document, const std::string& fallbackName = {});

// Источник детали-исполнения: «<путь>#<обозначение исполнения>» (docs/assembly/ASSEMBLY_DOCUMENT.md,
// раздел «Исполнения»). splitConfigurationSource — {путь, исполнение} (исполнения нет — пусто).
std::string configurationSource(const std::string& path, const std::string& configuration);
std::pair<std::string, std::string> splitConfigurationSource(const std::string& source);

// Источник — путь к файлу (относительный — от baseDirectory), для документа детали — с
// исполнением «#<обозначение>»:
//  .json — документ детали (PartDocument::fromJson с registry, перестроение, карта имён;
//          исполнение — partDataFromDocument(document, configuration));
//  .step/.stp — kernel::readStep; .brep — BRep текстовый или бинарный (по первому байту).
// Ошибки: IoError (файл не читается), Unsupported (расширение), ошибки чтения формата.
PartResolver filePartResolver(std::shared_ptr<const modeling::FeatureRegistry> registry,
                              std::string baseDirectory = {});

// ---- структура документа

enum class DefinitionKind { Part, Assembly };


// Положение и фиксация компонента гибкой подсборки (Occurrence::flexComponents).
struct FlexiblePose {
    Transform placement;  // деталь в СК вхождения подсборки
    bool fixed = false;   // компонент неподвижен относительно мира
};

struct Occurrence {
    OccurrenceId id = 0;
    std::string name;
    DefinitionId definition = 0;
    Transform placement;  // относительно родительской сборки
    bool fixed = false;   // только верхний уровень
    std::optional<kernel::AssemblyColor> color;
    std::optional<PatternId> pattern;  // экземпляр массива: положение задаёт массив
    // Подавлено: не решается, не попадает в развёртку, BOM, пересечения и STEP.
    bool suppressed = false;
    std::string designation;  // позиционное обозначение (STEP: NAUO reference_designator)
    // Вхождение из файла внешней подсборки: его ID в том файле (ссылки сопряжений
    // сохраняются через этот ID, docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 10).
    std::optional<OccurrenceId> sourceId;
    // Подсборка, вставленная гибкой (только верхний уровень, docs/assembly/ASSEMBLY_DOCUMENT.md,
    // раздел 16): её компоненты — переменные решателя верхнего уровня, а сопряжения определения
    // подсборки входят в общую систему. Положения компонентов хранит вхождение (flexComponents),
    // поэтому два вхождения одной подсборки стоят в разных положениях.
    bool flexible = false;
    // Компонент гибкой подсборки: ключ — путь компонента внутри вхождения (path[1..] полного
    // пути, без самого вхождения), значение — положение детали в СК вхождения. Недостающие
    // записи берутся из определения; записи исчезнувших компонентов отбрасываются при решении.
    std::map<OccurrencePath, FlexiblePose> flexComponents;
};

// Новая зеркальная деталь (исполнение по ГОСТ 2.113): связь с исходной деталью-определением и
// производной деталью, из которой построена форма (docs/modeling/BODIES_LEVEL2.md, раздел 5).
struct MirrorLink {
    DefinitionId source = 0;
    std::string plane;     // зеркалируемая плоскость СК исходной детали: YZ, XZ или XY
    std::string document;  // документ производной детали (DerivedPart, зеркало plane); пусто — форма зеркальна геометрически
    bool operator==(const MirrorLink&) const = default;
};

// ---- справочная сетка (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 14)

using ReferenceMeshId = std::uint32_t;

// Справочный компонент-сетка: файл STL/3MF, встроенный в документ. Не деталь: не входит в BOM,
// массы, пересечения, STEP и решатель; положение задаётся только перемещением (фиксировано
// относительно сборки), сопряжения к сетке не поддерживаются.
struct ReferenceMeshComponent {
    ReferenceMeshId id = 0;
    std::string name;
    std::string fileName;
    kernel::MeshFileFormat format = kernel::MeshFileFormat::Stl;
    std::shared_ptr<const std::string> data;                  // байты файла
    std::shared_ptr<const kernel::ReferenceMeshData> parsed;  // сетка в единицах файла
    std::string unit = "mm";                                  // mm | cm | m | in
    Transform placement;                                      // мировое положение
    bool visible = true;
    double opacity = 0.5;  // [0.05, 1]
};

// ---- ссылки на геометрию и сопряжения

struct ElementRef {
    ElementKind kind = ElementKind::Face;
    std::optional<std::uint32_t> index;  // индекс TopologyIndex формы детали
    std::string name;                    // имя из карты элементов (если index не задан)

    static ElementRef face(std::uint32_t i) { return {ElementKind::Face, i, {}}; }
    static ElementRef edge(std::uint32_t i) { return {ElementKind::Edge, i, {}}; }
    static ElementRef vertex(std::uint32_t i) { return {ElementKind::Vertex, i, {}}; }
    static ElementRef named(ElementKind kind, std::string name) { return {kind, std::nullopt, std::move(name)}; }
};

// Экземпляр массива компонентов по устойчивому ключу (ComponentPattern::keys): ссылка на него
// переживает изменение числа экземпляров; экземпляр, которого больше нет, — висячая ссылка.
struct PatternInstanceRef {
    PatternId pattern = 0;
    std::string key;
    bool operator==(const PatternInstanceRef&) const = default;
};

struct GeometryRef {
    OccurrencePath path;
    ElementRef element;
    EntityUse use = EntityUse::Auto;
    // Ссылка через экземпляр массива: path[0] — его вхождение, обновляется по ключу при
    // пересчёте массива. addMate заполняет поле сам, если path[0] — экземпляр; заданное поле
    // с пустым path даёт path = {вхождение экземпляра}.
    std::optional<PatternInstanceRef> instance;
};

}  // namespace bendcore::assembly_v2
#include <bendcore/assembly_v2/tolerance_chain_types.hpp>
#define BENDCORE_ASSEMBLY_FEATURES_AFTER_GEOMETRY_REF
#include <bendcore/assembly_v2/assembly_features.hpp>
namespace bendcore::assembly_v2 {

struct MateSpec {
    MateType type = MateType::Coincident;
    GeometryRef a;  // Rigid: используется только a.path[0]
    GeometryRef b;  // Rigid: используется только b.path[0]
    double value = 0.0;
    Alignment alignment = Alignment::Closest;
    bool internalTangency = false;
    std::string name;
    // Предельные сопряжения (LimitDistance / LimitAngle): value — нижняя граница, valueMax — верхняя
    // (расстояние мм, угол рад).
    double valueMax = 0.0;
    // Concentric: блокировка поворота вокруг общей оси (фаза запоминается при добавлении).
    bool lockRotation = false;
    // Дополнительные ссылки: Symmetric — [плоскость симметрии]; Width — [вторая грань a, вторая
    // грань b] (грани пары — на том же вхождении верхнего уровня, что a и b; value — доля, 0.5 —
    // центр); Angle — [опорное направление] (необязательно: с ним Aligned / AntiAligned задаёт
    // ориентированный угол +θ / −θ); Hinge — [плоскость a, плоскость b] (совпадают; грани на вхождениях a и b);
    // Cam — остальные грани цепочки кулачка (b — первая; все на вхождении b); Slot / Path — остальные рёбра
    // цепочки средней кривой (b — первое). Для остальных типов пусто.
    std::vector<GeometryRef> extra;
    // A2 (docs/assembly/SOLVER.md, раздел 2.2): Screw — value шаг (мм/оборот), leftHanded — левая резьба;
    // Cam — value радиус толкателя (0 — радиус цилиндра/сферы a); Path — followTangent: ось a вдоль
    // касательной, value — рыскание, valueMax — тангаж (рад); RackPinion — value делительный радиус
    // (0 — радиус цилиндра a); Hinge — value, valueMax пределы угла (рад) от положения при добавлении
    // (предел задан, если valueMax > value); Universal — value угол входной вилки от плоскости валов
    // при добавлении (рад); LinearCoupling — value коэффициент k.
    bool leftHanded = false;
    bool followTangent = false;

    // Стороны сопряжения по порядку: a, b, extra[0], ...
    std::size_t sideCount() const { return 2 + extra.size(); }
    GeometryRef& side(std::size_t k) { return k == 0 ? a : (k == 1 ? b : extra[k - 2]); }
    const GeometryRef& side(std::size_t k) const { return k == 0 ? a : (k == 1 ? b : extra[k - 2]); }

    static MateSpec coincident(GeometryRef a, GeometryRef b, Alignment al = Alignment::Closest);
    static MateSpec concentric(GeometryRef a, GeometryRef b, Alignment al = Alignment::Closest);
    static MateSpec distance(GeometryRef a, GeometryRef b, double value, Alignment al = Alignment::Closest);
    static MateSpec angle(GeometryRef a, GeometryRef b, double radians);
    static MateSpec parallel(GeometryRef a, GeometryRef b, Alignment al = Alignment::Closest);
    static MateSpec perpendicular(GeometryRef a, GeometryRef b);
    static MateSpec tangent(GeometryRef a, GeometryRef b, Alignment side = Alignment::Closest, bool internal = false);
    static MateSpec rigid(OccurrenceId a, OccurrenceId b);
    // Передача (зацепление) между осями a и b (оси, делительные цилиндры): ratio = zb/za,
    // внешнее зацепление — противоположные направления вращения (docs/assembly/SOLVER.md).
    static MateSpec gear(GeometryRef a, GeometryRef b, double ratio, bool internal = false);
    // Предельное расстояние min ≤ x ≤ max (docs/assembly/SOLVER.md, раздел 5).
    static MateSpec limitDistance(GeometryRef a, GeometryRef b, double min, double max,
                                  Alignment al = Alignment::Closest);
    static MateSpec limitAngle(GeometryRef a, GeometryRef b, double minRadians, double maxRadians);
    static MateSpec symmetric(GeometryRef a, GeometryRef b, GeometryRef plane, Alignment al = Alignment::Closest);
    // a, a2 — грани паза, b, b2 — грани шипа; fraction 0.5 — центр.
    static MateSpec width(GeometryRef a, GeometryRef a2, GeometryRef b, GeometryRef b2, double fraction = 0.5,
                          Alignment al = Alignment::Closest);
    static MateSpec orientedAngle(GeometryRef a, GeometryRef b, GeometryRef reference, double radians,
                                  Alignment al = Alignment::Aligned);
    static MateSpec lockedConcentric(GeometryRef a, GeometryRef b, Alignment al = Alignment::Closest);

    // ---- механические сопряжения (A2)
    // Кулачок: follower — точка, сфера или цилиндр; camFaces — грани цепочки (одно вхождение).
    static MateSpec cam(GeometryRef follower, std::vector<GeometryRef> camFaces, double followerRadius = 0.0,
                        Alignment side = Alignment::Closest);
    // Паз: follower — точка или ось; centerEdges — рёбра средней кривой паза (одно вхождение).
    static MateSpec slot(GeometryRef follower, std::vector<GeometryRef> centerEdges);
    static MateSpec path(GeometryRef follower, std::vector<GeometryRef> curveEdges, bool followTangent = false,
                         double yaw = 0.0, double pitch = 0.0, Alignment al = Alignment::Closest);
    static MateSpec screw(GeometryRef a, GeometryRef b, double pitch, bool leftHanded = false,
                          Alignment al = Alignment::Closest);
    static MateSpec rackPinion(GeometryRef pinion, GeometryRef rack, double pitchRadius = 0.0,
                               Alignment al = Alignment::Closest);
    static MateSpec hinge(GeometryRef axisA, GeometryRef planeA, GeometryRef axisB, GeometryRef planeB,
                          Alignment al = Alignment::Closest);
    static MateSpec hingeLimited(GeometryRef axisA, GeometryRef planeA, GeometryRef axisB, GeometryRef planeB,
                                 double minRadians, double maxRadians, Alignment al = Alignment::Closest);
    static MateSpec universal(GeometryRef shaftA, GeometryRef shaftB, double inputAngle = 0.0,
                              Alignment al = Alignment::Closest);
    static MateSpec linearCoupling(GeometryRef a, GeometryRef b, double ratio);
};

// ---- автоматические сопряжения, ссылки сопряжений, папки (A1b, docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 18)

// Вид элемента для распознавания пары под курсором.
enum class ElementClass { Plane, Cylinder, Cone, Sphere, CircleEdge, LineEdge, Vertex, Other };
const char* toString(ElementClass c) noexcept;

// Предложение сопряжений для пары элементов: a — на перемещаемом компоненте, b — на целевом.
//  "concentric"            цилиндр / круговая кромка — цилиндр / круговая кромка (оси);
//  "concentric+coincident" круговая кромка — круговая кромка: оси и центры (кромка отверстия на кромку);
//  "coincident"            плоскость — плоскость, вершина с плоскостью / вершиной / осью,
//                          центр круговой кромки на плоскости;
//  "tangent"               плоскость — цилиндр / сфера.
struct MateSuggestion {
    std::string kind;
    std::vector<MateSpec> mates;  // без имён и значений; Alignment::Closest
    ElementClass classA = ElementClass::Other;
    ElementClass classB = ElementClass::Other;
    double radiusA = 0.0;  // радиус цилиндра, сферы или круговой кромки (мм), иначе 0
    double radiusB = 0.0;
};

// Результат пробного решения набора сопряжений на копии документа (документ не меняется).
struct MatePreview {
    // Новое положение перемещаемого вхождения (остальные вхождения верхнего уровня неподвижны).
    Transform placement;
    bool success = false;  // решатель сошёлся
    double residualNorm = 0.0;
    int totalDof = 0;      // степени свободы всей сборки после добавления
};

// Сопряжения по ссылкам вставленного компонента.
struct ReferenceMateReport {
    std::vector<MateId> mates;
    std::vector<std::pair<std::string, std::string>> skipped;  // имя ссылки, причина
    int totalDof = 0;
};

// Папка сопряжений верхнего уровня: имя и состав (порядок — как в списке).
using MateFolderId = std::uint32_t;
struct MateFolder {
    MateFolderId id = 0;
    std::string name;
    std::vector<MateId> mates;
    bool operator==(const MateFolder&) const = default;
};

// Разрешённая сторона сопряжения: индекс элемента, его сигнатура (в СК детали) и
// определение/ревизия, к которым привязана ссылка.
struct BoundElement {
    std::uint32_t index = 0;
    modeling::GeometricSignature signature;
    DefinitionId definition = 0;
    std::uint32_t revision = 0;
};

// ---- сохранённые измерения (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 15)

// Измерение между элементами деталей в мировых координатах: вид и ссылки на элементы
// (путь вхождений и имя элемента из карты имён детали, а без карты — индекс). Значение
// пересчитывается при каждом чтении; исчезнувший компонент или элемент делает измерение
// висячим с причиной, последнее найденное значение сохраняется.
struct SavedAssemblyMeasurement {
    std::string id;     // "Measure001"
    std::string label;  // пусто — ID
    modeling::MeasurementType type = modeling::MeasurementType::Distance;
    GeometryRef a;
    std::optional<GeometryRef> b;  // расстояние и угол
    double value = 0.0;            // последнее найденное значение
    std::string unit;
};

struct AssemblyMeasurementInfo {
    SavedAssemblyMeasurement saved;
    bool dangling = false;
    std::string reason;
    double value = 0.0;
    std::string unit;
    std::vector<kernel::Point3> points;  // мировые координаты
    double diameter = 0.0;
};

struct DocumentMate {
    MateId id = 0;
    MateSpec spec;
    std::array<BoundElement, 2> bound;
    std::vector<BoundElement> extraBound;  // по одному на spec.extra
    BoundElement& boundAt(std::size_t k) { return k < 2 ? bound[k] : extraBound[k - 2]; }
    const BoundElement& boundAt(std::size_t k) const { return k < 2 ? bound[k] : extraBound[k - 2]; }
    std::optional<double> lockPhase;  // Concentric с lockRotation: относительный угол осей при добавлении
    std::optional<Transform> rigidRelative;  // Rigid: положение b в СК a
    std::optional<Eigen::Vector2d> gearPhase;  // Gear: углы осей a и b при добавлении (gearAngles)
    std::vector<double> mechPhase;             // A2: состояние отсчёта (initialMechPhase), раскладка — Mate::phase
    std::string brokenReason;                // не пусто: ссылка не разрешилась, сопряжение не решается
    bool suppressed = false;                 // подавлено пользователем: не решается
    bool broken() const { return !brokenReason.empty(); }
};

// ---- решение

// Состояние предельного сопряжения в решении (метод активного набора).
struct DocumentMateLimit {
    MateId mate = 0;
    LimitState state = LimitState::Inactive;
    double measure = 0.0;  // расстояние (мм) или угол (рад)
};

struct DocumentSubsystem {
    std::vector<OccurrenceId> occurrences;  // вхождения верхнего уровня (у гибкой подсборки — она сама, один раз)
    // Компоненты подсистемы: [вхождение] у жёсткого, полный путь детали у компонента гибкой подсборки.
    std::vector<OccurrencePath> components;
    std::vector<MateId> mates;
    std::vector<DocumentMateLimit> limits;
    SubsystemStatus status = SubsystemStatus::Solved;
    int dof = 0;
    int rank = 0;
    std::vector<MateId> redundantMates;
    std::vector<MateId> conflictingMates;
};

struct DocumentSolveReport {
    SolveResult solver;  // ID компонентов и сопряжений — внутренние ID решателя
    std::vector<DocumentSubsystem> subsystems;
    std::vector<MateId> brokenMates;  // пропущены
    std::vector<MateId> suppressedMates;  // подавлены сами или через подавленное вхождение
    int totalDof = 0;
    double residualNorm = 0.0;
    bool success = false;
    // Сопряжения с экземплярами массивов: экземпляр — неподвижный компонент на позе массива,
    // решение повторяется, пока позы экземпляров не перестанут меняться (раздел 5).
    int passes = 1;
    bool patternsConverged = true;
};

// ---- замена компонента

struct ReplaceReport {
    std::vector<MateId> kept;      // ссылки не затронуты
    std::vector<MateId> remapped;  // элемент найден заново (имя, история, индекс, сигнатура)
    std::vector<std::pair<MateId, std::string>> broken;  // сопряжение помечено сломанным
    std::vector<PatternId> patternsUpdated;
};

// ---- массивы компонентов

enum class PatternKind { Linear, Circular, Feature, Curve, Chain, Points, Table };

const char* toString(PatternKind kind) noexcept;

// Направления и оси массива задаются в СК опорного вхождения (reference) или в мировой СК.
struct LinearPatternSpec {
    OccurrenceId seed = 0;
    std::optional<OccurrenceId> reference;
    Vec3 direction = Vec3::UnitX();
    double spacing = 0.0;
    int count = 2;  // вместе с исходным
    // Второе направление (count2 > 1 — двумерный массив count × count2).
    Vec3 direction2 = Vec3::UnitY();
    double spacing2 = 0.0;
    int count2 = 1;
    // Ключи пропущенных экземпляров (раздел 5): их вхождений нет, ссылки на них висячие.
    std::vector<std::string> skip;
};

struct CircularPatternSpec {
    OccurrenceId seed = 0;
    std::optional<OccurrenceId> reference;
    Vec3 axisPoint = Vec3::Zero();
    Vec3 axisDirection = Vec3::UnitZ();
    double angleStep = 0.0;  // рад
    int count = 2;           // вместе с исходным
    std::vector<std::string> skip;
};

// Массив по массиву детали. Без partPattern — по отверстиям: seedHole — цилиндрическая грань
// отверстия, к которому сопряжён исходный компонент; экземпляры встают в другие отверстия той
// же детали с осью, параллельной оси seedHole, и тем же радиусом (radius, если задан).
// С partPattern — по массиву операции детали (PartFeaturePattern::feature детали на пути
// seedHole; seedHole — любая грань этой детали, обычно грань исходного элемента массива):
// экземпляры повторяют копии массива операции (L = T·C·T⁻¹, T — положение детали в СК
// вхождения верхнего уровня, C — преобразование копии в СК детали).
struct FeaturePatternSpec {
    OccurrenceId seed = 0;
    GeometryRef seedHole;
    std::optional<double> radius;
    double tolerance = 1e-6;  // мм и рад
    std::string partPattern;
    std::vector<std::string> skip;
};

// Участок кривой массива, СК опорного вхождения (мировая без опорного): отрезок p0 → p1 или
// дуга окружности (центр, ось, начало p0, угол sweep от начала: положительный — против часовой
// стрелки вокруг оси, радиус — расстояние p0 до оси).
struct CurveSegment {
    enum class Kind { Line, Arc };
    Kind kind = Kind::Line;
    Vec3 p0 = Vec3::Zero();
    Vec3 p1 = Vec3::Zero();  // Line: конец
    Vec3 center = Vec3::Zero();                 // Arc
    Vec3 axis = Vec3::UnitZ();                  // Arc
    double sweep = 0.0;                         // Arc, рад
    static CurveSegment line(const Vec3& a, const Vec3& b);
    static CurveSegment arc(const Vec3& center, const Vec3& axis, const Vec3& start, double sweep);
    bool operator==(const CurveSegment&) const = default;
};

// Кривая массива: либо цепочка участков (связных), либо ребро детали (ссылка на ребро, длина
// и положение пересчитываются при каждом пересчёте массива).
struct PatternCurve {
    std::vector<CurveSegment> segments;
    std::optional<GeometryRef> edge;
    // Подсказка бинормали (нормаль плоскости кривой), СК опорного вхождения; пусто — по кривой.
    std::optional<Vec3> normal;
};

// Массив по кривой: экземпляр k стоит на расстоянии offset + k·step вдоль кривой от её начала
// (исходное вхождение — в точке offset, вместе со своей кривой СК: положение и поворот сдвигаются
// вместе с подвижным репером кривой). step = 0 — равномерно: у разомкнутой кривой от offset до
// конца включительно, у замкнутой — по окружности кривой. orient = false — только перенос.
struct CurvePatternSpec {
    OccurrenceId seed = 0;
    std::optional<OccurrenceId> reference;
    PatternCurve curve;
    int count = 2;  // вместе с исходным
    double step = 0.0;
    double offset = 0.0;
    bool orient = true;
    std::vector<std::string> skip;
};

// Цепной массив: звенья вдоль замкнутой кривой с шагом pitch (по длине кривой) или count звеньев
// с шагом L/count; звенья ориентируются по касательной, каждое второе дополнительно поворачивается
// вокруг касательной на alternateAngle (внутренние и внешние звенья цепи).
struct ChainPatternSpec {
    OccurrenceId seed = 0;
    std::optional<OccurrenceId> reference;
    PatternCurve curve;
    double pitch = 0.0;
    int count = 0;
    double offset = 0.0;
    double alternateAngle = 0.0;
    std::vector<std::string> skip;
};

// Точка массива по точкам эскиза: координаты в СК опорного вхождения, либо вершина детали (ссылка,
// координаты берутся из геометрии при каждом пересчёте).
struct PatternPoint {
    Vec3 position = Vec3::Zero();
    std::optional<GeometryRef> vertex;
};

// Массив по точкам: экземпляр i — исходное вхождение, его опорная точка anchor которого перенесена в
// точку i (анкер по умолчанию — начало исходного вхождения в СК опорного); точка, совпавшая с
// анкером, экземпляра не даёт. Ключ — «p<i>» (номер точки с 0).
struct PointsPatternSpec {
    OccurrenceId seed = 0;
    std::optional<OccurrenceId> reference;
    std::vector<PatternPoint> points;
    std::optional<Vec3> anchor;
    std::vector<std::string> skip;
};

// Строка таблицы массива: положение анкера и поворот вокруг него (углы Эйлера XYZ, градусы:
// R = Rz·Ry·Rx в СК опорного вхождения). key — ключ экземпляра (уникальный, непустой); пусто —
// «r<i>».
struct TableRow {
    std::string key;
    Vec3 position = Vec3::Zero();
    Vec3 rotationDegrees = Vec3::Zero();
};

struct TablePatternSpec {
    OccurrenceId seed = 0;
    std::optional<OccurrenceId> reference;
    std::vector<TableRow> rows;
    std::optional<Vec3> anchor;
    std::vector<std::string> skip;
};

using PatternSpec = std::variant<LinearPatternSpec, CircularPatternSpec, FeaturePatternSpec, CurvePatternSpec,
                                 ChainPatternSpec, PointsPatternSpec, TablePatternSpec>;

struct ComponentPattern {
    PatternId id = 0;
    PatternKind kind = PatternKind::Linear;
    OccurrenceId seed = 0;
    std::optional<OccurrenceId> reference;
    PatternSpec spec;
    std::vector<OccurrenceId> instances;
    // Устойчивые ключи экземпляров (по одному на instances): линейный «i,j», круговой «k»,
    // по отверстиям — имя грани отверстия (если оно единственно) или «@dx,dy,dz» смещения
    // оси, по массиву детали — ключ копии. Экземпляр с тем же ключом сохраняет своё вхождение.
    std::vector<std::string> keys;
    // Ключи всех членов массива, включая пропущенные (skip): для списка пропуска в интерфейсе.
    std::vector<std::string> memberKeys;
    // Преобразования экземпляров L_i в СК опорного вхождения:
    // поза экземпляра = P_ref · L_i · P_ref⁻¹ · P_seed.
    std::vector<Transform> transforms;
    // Массив по отверстиям: разрешённая грань исходного отверстия.
    std::optional<BoundElement> holeBound;
};

// Состояние таблицы исполнений: сама таблица, базовые значения столбцов и положения, которые
// были у исполнений при уходе с них (раздел 8.2). Положения деталей гибких подсборок — с формата v12.
struct ConfigurationState {
    AssemblyConfigurationTable table;
    std::vector<std::string> base;  // по столбцу table
    // Ключ — обозначение исполнения («» — базовые значения).
    std::map<std::string, std::map<OccurrenceId, Transform>> placements;
    std::map<std::string, std::map<OccurrenceId, std::map<OccurrencePath, FlexiblePose>>> flexPlacements;
};

// Определение-исполнение встроенной подсборки: исходное определение и обозначение строки таблицы.
struct VariantLink {
    DefinitionId base = 0;
    std::string designation;
};

// Внешняя ссылка детали на геометрию другого компонента (B1a, docs/assembly/IN_CONTEXT.md): сводка записи
// "externalReferences" документа детали — чтобы показать состояние ссылок в дереве без разбора документа.
struct ExternalLinkSummary {
    std::string reference;  // "ExtRef001"
    std::string name;
    std::string kind;       // "face" | "edges"
    OccurrencePath sourcePath;  // вхождение-источник
    OccurrencePath hostPath;    // вхождение, в контексте которого правится деталь
    std::string sourceName;
    std::vector<std::string> elementNames;  // имена элементов источника (для цепочки цикла)
    std::string stamp;      // состояние источника, по которому построена геометрия ссылки
    bool frozen = false;
    bool locked = false;
    bool broken = false;
    bool lost = false;
    std::string lostReason;
    std::string publication;  // id of the source publication ("" - direct element reference), B2
    bool operator==(const ExternalLinkSummary&) const = default;
};

// Сводки ссылок из текста документа детали (пусто — ссылок нет или текст не разбирается).
std::vector<ExternalLinkSummary> externalLinkSummaries(std::string_view partDocumentText);

// Published geometry of a part document (B2, docs/assembly/SKELETON.md): the list shown to consumers.
struct PublicationSummary {
    std::string id;    // "Pub001"
    std::string name;
    std::string kind;  // "face" | "edge" | "plane" | "axis" | "sketch"
    bool operator==(const PublicationSummary&) const = default;
};
std::vector<PublicationSummary> publicationSummaries(std::string_view partDocumentText);

// Адаптивный параметр документа детали (B1a/B1b, docs/assembly/IN_CONTEXT.md, раздел 9): сводка записи
// "adaptiveParameters" и значения переменной — чтобы показать значок и значение в дереве без разбора документа.
struct AdaptiveSummary {
    std::string variable;
    std::optional<double> value;  // числовое значение переменной (нет — выражение не число)
    std::optional<double> min;
    std::optional<double> max;
    bool operator==(const AdaptiveSummary&) const = default;
};

// Сводки адаптивных параметров из текста документа детали (пусто — их нет или текст не разбирается).
std::vector<AdaptiveSummary> adaptiveSummaries(std::string_view partDocumentText);

// A dimension of the PMI of an imported STEP part: kind, nominal value (mm, degrees for an angle)
// and the tolerances when the file has them.
struct ImportedDimension {
    kernel::PmiDimensionType type = kernel::PmiDimensionType::LinearDistance;
    double value = 0.0;
    std::optional<kernel::PmiTolerance> tolerance;
};

// Record of a part made by the shrinkwrap command (format v36, docs/assembly/LARGE_ASSEMBLIES.md, section 5): the
// occurrence that was wrapped, the options of the wrap and the stamp of its composition. A shell whose stamp differs
// from the current one of the source is stale (simplify.hpp: shrinkwrapStale, updateShrinkwrap).
struct ShrinkwrapRecord {
    OccurrencePath source;  // the wrapped occurrence; follows moves and dissolves like every stored path (component_ops)
    SimplifyRules rules;    // rules of the wrap (their paths follow too)
    double minFeature = 0.0;
    bool removeInvisible = true;
    std::uint64_t stamp = 0;  // shrinkwrapStamp of the source at the time of the wrap or of the last update
    bool operator==(const ShrinkwrapRecord&) const = default;
};

struct Definition {
    DefinitionId id = 0;
    DefinitionKind kind = DefinitionKind::Part;
    std::string name;
    PartProperties properties;
    // Деталь:
    TopoDS_Shape shape;
    std::shared_ptr<const modeling::NamedShape> elementMap;  // может отсутствовать
    std::shared_ptr<const kernel::TopologyIndex> topology;
    // Lightweight mode (format v23): `deferred` holds the B-rep while shape is null; `cache` holds
    // tessellations and properties of the revision it was built from.
    std::shared_ptr<const DeferredGeometry> deferred;
    std::shared_ptr<const GeometryCache> cache;
    std::string source;     // путь/ID документа детали; пусто — форма задана напрямую
    std::uint32_t revision = 0;  // растёт при каждой замене геометрии
    std::vector<PartFeaturePattern> partPatterns;  // part feature patterns (PartData::patterns)
    std::vector<PartMateReference> mateReferences;  // mate references of the part (format v13)
    std::vector<StockPiece> stock;  // lengthwise stock of the part (format v31)
    std::optional<StandardSource> standard;  // standard part (format v33)
    std::optional<ShrinkwrapRecord> shrinkwrap;  // shell made by the shrinkwrap command (format v36)
    // Subassembly made of the members of a frame part (format v31): where it came from.
    struct FrameOrigin {
        std::string source;    // path of the frame part document, may be empty
        std::string document;  // text of the frame part document the members were built from
    };
    std::optional<FrameOrigin> frame;
    // Dropped by removeUnusedDefinitions: the slot stays so that the ids of the others do not change. It is not
    // written to the file and no component refers to it.
    bool removed = false;
    std::optional<MirrorLink> mirror;  // new mirrored part (format v9)
    // Dimensions read from a STEP file set with PMI (nominal values; importStepSet). They are not
    // stored in the assembly file (the format does not change): they describe the import.
    std::vector<ImportedDimension> importedDimensions;
    std::shared_ptr<const std::string> partDocument;  // PartData::document (у детали без источника пишется в файл, v15)
    // Внешние ссылки документа детали (сводка partDocument), B1a.
    std::vector<ExternalLinkSummary> externalLinks;
    // Адаптивные параметры документа детали (сводка partDocument), B1b.
    std::vector<AdaptiveSummary> adaptive;
    // Published geometry of the part document (summary of partDocument), B2.
    std::vector<PublicationSummary> publications;
    // Skeleton (B2): reference geometry only; not in the BOM, mass, interference, collision and STEP export.
    bool skeleton = false;
    // Full side of the faces and length of the axes that stand for the planes and axes of a skeleton, mm
    // (format v38; docs/assembly/SKELETON.md). Not set: kDefaultSkeletonSize. Applied by every replacement of the
    // geometry of the skeleton (replacePartGeometry, reloadPart, load of a skeleton that has a source).
    std::optional<double> skeletonSize;
    std::optional<kernel::AssemblyColor> color;
    std::vector<kernel::FaceColor> faceColors;
    // Сборка:
    std::vector<Occurrence> occurrences;
    // Сопряжения определения сборки (пути ссылок — от вхождений этого определения: path[0] —
    // вхождение в нём). Решаются, только когда подсборка вставлена гибкой (Occurrence::flexible);
    // у жёсткой вставки они не используются. У внешней подсборки — сопряжения её файла (только
    // для чтения, не сохраняются: файл подсборки читается заново).
    std::vector<DocumentMate> mates;
    // Сборка с непустым source — внешняя подсборка (документ сборки в отдельном файле):
    // её состав только для чтения. external — определение создано при загрузке внешней
    // подсборки (принадлежит её файлу).
    bool external = false;
    // Деталь: источник не загрузился и встроенной геометрии нет (shape пуст) — причина.
    std::string loadError;
    // Встроенная подсборка (формат v12, раздел 17): массивы её состава (пути и ID — как у массивов
    // верхнего уровня; ID из общего счётчика документа). Пересчитываются и правятся в документе
    // подсборки (subassemblyDocument), в родительском документе остаются как записаны.
    std::vector<ComponentPattern> patterns;
    // Встроенная подсборка: таблица её исполнений (формат v12, раздел 17).
    std::optional<ConfigurationState> configurations;
    // Определение-исполнение встроенной подсборки: состав получен активацией исполнения base
    // (read-only, в файл не пишется, перестраивается при загрузке и правке base).
    std::optional<VariantLink> variant;
    // Внешняя подсборка верхнего уровня (source непусто, external = false): FNV-1a текста файла,
    // из которого прочитан состав; по расхождению с текущим текстом находятся изменения (раздел 17).
    // Деталь с источником (формат v36): FNV-1a текста файла источника, из которого взята геометрия;
    // 0 — неизвестно (файл до v36), это не «изменён».
    std::uint64_t sourceHash = 0;
};

// ---- зеркальный компонент (раздел 5.5)

enum class MirrorMode {
    Auto,         // крепёж и симметричные детали — повёрнутая копия, иначе новая зеркальная деталь
    RotatedCopy,  // то же определение детали, повёрнутое: зеркальный образ совпадает с самой деталью
    NewPart,      // новое определение: зеркальная деталь (ГОСТ 2.113) через производную деталь
};

const char* toString(MirrorMode mode) noexcept;

struct MirrorComponentSpec {
    OccurrenceId occurrence = 0;           // вхождение верхнего уровня (не экземпляр массива)
    Vec3 planePoint = Vec3::Zero();        // плоскость зеркала, мировая СК
    Vec3 planeNormal = Vec3::UnitX();
    MirrorMode mode = MirrorMode::Auto;
    // NewPart: плоскость СК исходной детали, относительно которой отражается форма (YZ, XZ, XY).
    std::string localPlane = "YZ";
    std::string name;  // имя нового вхождения; пусто — «<имя>_M»
    // Реестр операций детали: нужен, чтобы построить производную деталь из PartData::document.
    std::shared_ptr<const modeling::FeatureRegistry> registry;
    double symmetryTolerance = 1e-6;  // относительная разность объёма при проверке симметрии
};

struct MirrorReport {
    OccurrenceId occurrence = 0;
    DefinitionId definition = 0;
    MirrorMode mode = MirrorMode::RotatedCopy;  // применённый режим
    bool autoSelected = false;
    bool fastener = false;           // стандартное изделие: режим выбран автоматически — повёрнутая копия
    bool newDefinition = false;      // создано новое определение (иначе то же или ранее созданное)
    bool derived = false;            // форма построена через производную деталь (есть связь с документом)
    int orientation = 1;             // знак ориентации детали (−1 у новой зеркальной детали)
    std::string symmetry;            // найденная симметрия повёрнутой копии: «plane-X», «plane-Y», «plane-Z», «inversion», «axis»
};

// Ключи пропущенных экземпляров массива (поле skip его описания).
const std::vector<std::string>& patternSkipKeys(const PatternSpec& spec);

// ---- операции с компонентами: реструктуризация, копирование, перемещение (A4b, раздел 19)

// Подсборка из выбранных компонентов: все компоненты — потомки одного родителя (общий префикс пути).
struct FormSubassemblySpec {
    std::vector<OccurrencePath> components;
    std::string name;       // имя определения и вхождения; пусто — «Subassembly<N>»
    bool flexible = true;   // гибкая (число степеней свободы сохраняется); только когда родитель — верхний уровень
};

struct FormSubassemblyReport {
    OccurrenceId occurrence = 0;  // новое вхождение подсборки
    DefinitionId definition = 0;
    bool flexible = false;
    std::vector<MateId> internalMates;  // сопряжения между выбранными: перенесены внутрь определения
    std::vector<MateId> externalMates;  // сопряжения с остальными: ссылки идут через новое вхождение
    // Configurations whose stored positions the new parent cannot express (see MoveToParentReport).
    std::vector<std::string> lostConfigurations;
};

struct DissolveReport {
    std::vector<OccurrenceId> occurrences;  // компоненты подсборки в родителе
    std::vector<MateId> mates;              // сопряжения подсборки, перенесённые в родителя
    bool copied = false;  // определение осталось у других вхождений или внешнее: компоненты — копии с новыми ID
    std::vector<std::string> lostConfigurations;  // see MoveToParentReport
};

// Перенос вхождения на другой уровень дерева: мировое положение сохраняется (для выбранного
// вхождения родителя), ссылки сопряжений, датчиков, измерений и разнесённых видов переписываются.
struct MoveToParentReport {
    OccurrencePath path;                 // новый полный путь компонента
    Transform placement;                 // положение в новом родителе
    std::vector<MateId> rewritten;       // сопряжения с переписанными ссылками
    std::vector<MateId> dropped;         // сопряжения, ссылки которых новое положение не выражает: удалены
    // Inactive configurations (designations, "" - the base values) in which the component stood (or was
    // fixed) differently and the new parent cannot keep that: a rigid subassembly has one position for
    // all configurations.
    std::vector<std::string> lostConfigurations;
};

struct CopyComponentsSpec {
    std::vector<OccurrencePath> components;  // потомки одного родителя
    // Копия k (с 1) лежит в положении step^k, применённом к исходному в мировой СК.
    Transform step = Transform::identity();
    int count = 1;                           // вставка нескольких экземпляров подряд
    bool withMates = true;                   // копировать сопряжения
    // Сопряжения копий с остальными компонентами: false — не создаются, а попадают в pending
    // (новые ссылки выбираются по шагам); true — копия сопрягается с теми же элементами.
    bool keepExternalReferences = false;
};

// Сопряжение, для которого пользователь выбирает новые ссылки: spec — сопряжение копии, стороны
// freeSides ещё указывают на исходные (внешние) элементы и заменяются выбранными.
struct PendingMate {
    MateId source = 0;
    int copy = 1;  // номер копии (с 1)
    MateSpec spec;
    std::vector<std::size_t> freeSides;
    std::optional<DefinitionId> container;  // пусто — верхний уровень
};

struct CopyComponentsReport {
    std::vector<std::vector<OccurrenceId>> copies;  // по копиям: вхождения в порядке components
    std::vector<MateId> mates;
    std::vector<PendingMate> pending;
};

// Ось в мировой СК: точка и единичное направление.
struct WorldAxis {
    Vec3 point = Vec3::Zero();
    Vec3 direction = Vec3::UnitZ();
};

// Ось по тройке точек: проходит через p2 перпендикулярно плоскости (p1, p2, p3), направление
// нормализованное (p1 − p2) × (p3 − p2). InvalidInput — точки на одной прямой или совпадают.
kernel::Result<WorldAxis> axisFromPointTriple(const Vec3& p1, const Vec3& p2, const Vec3& p3);
// Поворот на radians вокруг оси (правило правой руки): точки оси неподвижны.
Transform rotationAboutAxis(const WorldAxis& axis, double radians);
// Перенос на distance вдоль direction (нормализуется).
Transform translationAlongAxis(const Vec3& direction, double distance);
// Движение, переводящее тройку from на тройку to: система (начало p1, ось X к p2, плоскость XY
// через p3) переходит в систему to. InvalidInput — тройка вырождена или тройки не конгруэнтны
// (расстояния между точками различаются больше tolerance мм).
kernel::Result<Transform> tripleAlignment(const std::array<Vec3, 3>& from, const std::array<Vec3, 3>& to,
                                          double tolerance = 1e-6);
// Ближайшее кратное step (step ≤ 0 — значение без изменений).
double snapToStep(double value, double step);
// Привязка вектора к оси X, Y или Z мира: если угол с ближайшей осью не больше tolerance, вектор
// проецируется на неё; иначе значение пусто.
std::optional<Vec3> snapToCoordinateAxis(const Vec3& v, double toleranceRadians);

// ---- развёртка

// Shapes: every part is hydrated and PlacedOccurrence::shape is set. Placements: nothing is
// parsed, shape may be null (lightweight documents).
enum class PlacedGeometry { Shapes, Placements };

struct PlacedOccurrence {
    OccurrencePath path;
    DefinitionId definition = 0;
    std::string pathName;  // имена вхождений через '/'
    Transform world;
    TopoDS_Shape shape;  // форма детали в мировой СК
    // Стандартное изделие: хотя бы одна грань карты элементов детали названа «Fastener:<роль>»
    // (fasteners.hpp, модель крепежа с осью Z). Нужно фильтру «крепёж в отверстиях».
    bool fastener = false;
    bool skeleton = false;  // reference geometry of a skeleton (listed only on request)
    bool machined = false;  // shape changed by assembly features (B3)
};

// Shape of a component after the assembly features, in the frame of its definition.
struct MachinedPart {
    OccurrencePath path;
    DefinitionId definition = 0;
    TopoDS_Shape shape;
    opencascade::handle<BRepTools_History> history;  // definition elements -> elements of `shape`
    double volume = 0.0;          // mm^3
    double originalVolume = 0.0;  // mm^3
};

// ---- разнесённый вид

// Вид шага разноса (docs/assembly/EXPLODE.md): линейный перенос, поворот (с шагом вдоль оси —
// винтовое движение), радиальный разнос от оси.
enum class ExplodeKind { Linear, Rotate, Radial };
const char* toString(ExplodeKind kind) noexcept;
std::optional<ExplodeKind> explodeKindFromString(std::string_view text) noexcept;

// Coordinate system of the parameters of a step for its nested occurrences: the world, or the parent
// assembly of the occurrence (the step follows the subassembly). Top-level occurrences: always world.
enum class ExplodeFrame { World, Parent };
const char* toString(ExplodeFrame frame) noexcept;
std::optional<ExplodeFrame> explodeFrameFromString(std::string_view text) noexcept;
// Reference point of a radial step: the centre of the box or the centre of mass of the occurrence.
enum class ExplodeReference { BoxCenter, MassCenter };
const char* toString(ExplodeReference reference) noexcept;
std::optional<ExplodeReference> explodeReferenceFromString(std::string_view text) noexcept;

struct ExplodeStep {
    std::vector<OccurrenceId> occurrences;  // вхождения верхнего уровня
    // Linear: направление переноса (мировая СК, ненулевое). Rotate, Radial: не используется.
    Vec3 direction = Vec3::UnitZ();
    // Linear — перенос по direction, мм; Rotate — перенос вдоль axis при повороте (винт), мм;
    // Radial — смещение каждого вхождения от оси, мм.
    double distance = 0.0;
    // Вложенные вхождения (полные пути длиной не меньше 2): смещаются вместе со своим составом,
    // остальные вхождения родителя остаются на месте (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 7).
    std::vector<OccurrencePath> nested;
    ExplodeKind kind = ExplodeKind::Linear;
    // Rotate, Radial: ось — прямая через pivot с направлением axis (мировая СК, в собранном состоянии).
    Vec3 pivot = Vec3::Zero();
    Vec3 axis = Vec3::UnitZ();
    double angle = 0.0;  // Rotate: угол поворота, рад (знак — правый винт вдоль axis)
    ExplodeFrame frame = ExplodeFrame::Parent;                // files without the key: World
    ExplodeReference reference = ExplodeReference::BoxCenter;  // Radial; files without the key: BoxCenter
};

enum class ExplodeEasing { Linear, EaseInOut };
const char* toString(ExplodeEasing easing) noexcept;
std::optional<ExplodeEasing> explodeEasingFromString(std::string_view text) noexcept;

// Анимация разноса и сборки: длительность прогона от собранного состояния до разнесённого, ускорение.
struct ExplodeAnimation {
    double duration = 4.0;  // с, > 0
    ExplodeEasing easing = ExplodeEasing::EaseInOut;
    bool operator==(const ExplodeAnimation&) const = default;
};

struct ExplodedView {
    std::string name;
    std::vector<ExplodeStep> steps;
    // true: шаги выполняются по очереди (шаг s — при прогрессе от s до s+1, прогресс 0..steps.size());
    // false: все шаги одновременно (прогресс 0..1).
    bool sequential = true;
    bool showLines = true;  // линии разноса (траектории) на чертеже и во вьюпорте
    ExplodeAnimation animation;
    // Прогресс, при котором вид полностью разнесён.
    double fullProgress() const { return sequential ? static_cast<double>(steps.size()) : 1.0; }
};

// ---- состояния отображения (docs/assembly/EXPLODE.md, раздел 5)

enum class DisplayStyle { Shaded, ShadedWithEdges, Wireframe, HiddenLinesRemoved, HiddenLinesVisible };
const char* toString(DisplayStyle style) noexcept;
std::optional<DisplayStyle> displayStyleFromString(std::string_view text) noexcept;

// Запись состояния отображения: непустые поля действуют на компонент path и его состав; запись глубже
// по пути переопределяет запись выше. Пустой path — значения для всей сборки.
struct DisplayEntry {
    OccurrencePath path;
    std::optional<bool> visible;
    std::optional<kernel::AssemblyColor> color;
    std::optional<double> opacity;  // 0..1, 1 — непрозрачно
    std::optional<DisplayStyle> style;
    bool operator==(const DisplayEntry& o) const {
        const auto same = [](const std::optional<kernel::AssemblyColor>& a, const std::optional<kernel::AssemblyColor>& b) {
            return a.has_value() == b.has_value() && (!a || (a->r == b->r && a->g == b->g && a->b == b->b && a->alpha == b->alpha));
        };
        return path == o.path && visible == o.visible && same(color, o.color) && opacity == o.opacity && style == o.style;
    }
};

// STEP export by display states.
struct DisplayExportOptions {
    std::string state;       // colours and visibility of this state; empty: the active one
    bool omitHidden = true;  // components hidden in the state are not written
    // One STEP layer per display state: it lists the parts visible in that state.
    bool stateLayers = false;
};

struct DisplayState {
    std::string name;
    std::vector<DisplayEntry> entries;
};

struct ResolvedDisplay {
    OccurrencePath path;  // деталь
    std::string pathName;
    bool visible = true;
    std::optional<kernel::AssemblyColor> color;  // пусто — цвет вхождения/определения
    double opacity = 1.0;
    DisplayStyle style = DisplayStyle::Shaded;
};

// ---- собственный формат (JSON, docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 10)

struct SaveOptions {
    // Встроить BRep деталей (и карту имён) — документ открывается и без файлов деталей.
    bool embedGeometry = true;
    int indent = 1;  // < 0 — в одну строку
    // embedGeometry = true, embedSourcedGeometry = false: детали с источником (source) пишутся только
    // ссылкой на источник, встраиваются лишь детали без источника (крепёж библиотеки, импорт).
    // Файл меньше; детали с источником перестраиваются из своих документов при загрузке.
    bool embedSourcedGeometry = true;
    // Write the geometry cache (tessellations of the levels of detail and properties, format v23)
    // for every part, computing the missing ones. A cache the document already holds is always kept.
    bool geometryCache = false;
};

// Текст документа внешней подсборки по её пути (относительно документа).
using AssemblySourceReader = std::function<kernel::Result<std::string>(const std::string& source)>;

struct LoadOptions {
    PartResolver parts;               // детали с source; пусто — источники не загружаются
    AssemblySourceReader assemblies;  // внешние подсборки
    // Lightweight open (format v23): a part with a cache and an embedded B-rep is not parsed (its
    // source is not read); the B-rep is parsed on demand (docs/assembly/LARGE_ASSEMBLIES.md).
    bool lightweight = false;
    // Text (bytes) of the source file of a part by its path without "#configuration". It is read without parsing:
    // the hash of the file is compared with the saved one (AssemblyDocument::externalSourceChanges) and is taken
    // when the resolver does not give one. Empty: the files of parts are not checked.
    AssemblySourceReader partText;
};

// Загрузка из файлов: детали — filePartResolver(registry, baseDirectory), подсборки — чтение
// файла относительно baseDirectory.
LoadOptions fileLoadOptions(std::shared_ptr<const modeling::FeatureRegistry> registry, std::string baseDirectory);

enum class SourceStatus {
    Embedded,          // деталь без источника: встроенная геометрия
    Loaded,            // источник загружен, геометрия совпала с сохранённой
    Changed,           // источник загружен, геометрия изменилась: сопряжения перепроверены
    MissingEmbedded,   // источник не загрузился: взята встроенная геометрия
    Missing,           // источник не загрузился, встроенной геометрии нет: деталь пуста
    AssemblyLoaded,    // внешняя подсборка загружена
    AssemblyMissing,   // внешняя подсборка не загрузилась: состав пуст
};

const char* toString(SourceStatus status) noexcept;

struct SourceDiagnostic {
    DefinitionId definition = 0;
    std::string name;
    std::string source;
    SourceStatus status = SourceStatus::Embedded;
    std::string message;
};

enum class MateOutcome { Kept, Remapped, Broken };

const char* toString(MateOutcome outcome) noexcept;

// Сопряжение, затронутое изменённым/отсутствующим источником или не разрешившееся при загрузке.
struct MateLoadDiagnostic {
    MateId mate = 0;
    std::string name;
    MateOutcome outcome = MateOutcome::Kept;
    std::vector<DefinitionId> definitions;  // затронутые определения
    std::string message;
};

struct LoadReport {
    int fileVersion = 0;
    bool migrated = false;  // файл старой версии, при сохранении будет текущая
    std::vector<SourceDiagnostic> sources;
    std::vector<MateLoadDiagnostic> mates;
    std::vector<std::string> warnings;
};

class AssemblyDocument;
struct LoadedAssembly;

// ---- skeleton, publications and layout (B2, docs/assembly/SKELETON.md)

struct SkeletonResult {
    DefinitionId definition = 0;
    OccurrenceId occurrence = 0;
};

// What a publication of a source part looks like to a consumer.
struct SourcePublication {
    std::string id;
    std::string name;
    std::string kind;
    bool dangling = false;
    std::string reason;
};

struct CopiedGeometry {
    std::string publication;
    std::vector<std::string> references;  // external reference ids added to the part
    std::vector<std::string> features;    // ids of the added features (datum plane, axis, sketch)
};

struct CopyGeometryResult {
    std::vector<CopiedGeometry> items;
};

// A new part built from the skeleton: the published sketch is copied into it and extruded.
struct NewPartFromSkeleton {
    std::string name;
    OccurrencePath skeleton;            // component of the skeleton
    std::string sketchPublication;      // publication of kind "sketch"
    std::string upToPublication;        // publication of kind "plane" or "face": extrude up to it (else distance)
    double distance = 10.0;             // mm, used without upToPublication
    bool linked = true;                 // false: the geometry is copied without a link
};

struct NewPartFromSkeletonResult {
    DefinitionId definition = 0;
    OccurrenceId occurrence = 0;
    std::string sketch;
    std::string extrude;
};

// Component of a layout block instance.
struct LayoutBinding {
    modeling::SketchEntityId instance = 0;
    OccurrenceId occurrence = 0;
    int level = 0;  // the part stands at z = level * thickness
    // Path of the component when it was moved into a subassembly (format v38; docs/assembly/SKELETON.md, the
    // component operations of docs/assembly/COMPONENT_OPERATIONS.md rewrite it like the other stored paths).
    // Empty: the component is at the top level and follows the layout. Not empty: the pose of the layout is in the
    // frame of the assembly, not of the subassembly, so the component is not driven (the page says so).
    OccurrencePath path;
};

struct LayoutBlockPart {
    std::string block;  // name of the sketch block
    DefinitionId definition = 0;
};

struct LayoutSketch {
    modeling::SketchData data;
    double thickness = 5.0;  // extrusion of the block parts, mm
    std::vector<LayoutBlockPart> parts;
    std::vector<LayoutBinding> bindings;
};

struct LayoutPartsReport {
    std::vector<DefinitionId> created;   // new part definitions (one per block)
    std::vector<DefinitionId> rebuilt;   // parts whose block or thickness changed
    std::vector<OccurrenceId> added;     // new components
    std::vector<OccurrenceId> moved;     // components whose pose changed
    std::vector<OccurrenceId> removed;   // components of instances that are gone
};

// ---- правка подсборки на месте и внешние источники (раздел 17)

// Откуда получен документ правки подсборки (AssemblyDocument::subassemblyDocument).
struct SubassemblyOrigin {
    DefinitionId definition = 0;  // определение в родительском документе
    bool external = false;        // подсборка из своего файла (иначе встроенная)
    std::string source;           // внешняя: путь в системе координат родительского документа
    // Встроенная: определение родительского документа для каждого определения документа правки
    // (nullopt — определение создано при правке).
    std::vector<std::optional<DefinitionId>> parentDefinition;
};

enum class ExternalSourceState {
    Unchanged,   // файл прежний, несохранённых правок нет
    Changed,     // файл изменён (например, во втором открытом экземпляре)
    LocalEdits,  // правка подсборки на месте ещё не записана в её файл
    Conflict,    // изменён файл и есть несохранённая правка
    Missing,     // файл не читается
};

const char* toString(ExternalSourceState state) noexcept;

struct ExternalSourceChange {
    DefinitionId definition = 0;
    std::string name;
    std::string source;  // путь без «#исполнение»
    ExternalSourceState state = ExternalSourceState::Unchanged;
    std::string message;
    DefinitionKind kind = DefinitionKind::Assembly;  // part (its file) or external subassembly
};

// Итог записи правки подсборки в определение и перезагрузки внешней подсборки.
struct SubassemblyCommitReport {
    std::vector<OccurrenceId> removed;  // вхождения, которых больше нет
    ReplaceReport replace;              // перепроверка сопряжений родительского документа
};

// FNV-1a 64 текста файла подсборки (Definition::sourceHash).
std::uint64_t sourceTextHash(std::string_view text) noexcept;

// ---- исполнения сборки (раздел 8.2)

struct ActivationOptions {
    bool solve = true;  // решить сопряжения после смены состава
    SolverOptions solver;
};

// Итог смены исполнения (activateConfiguration).
struct ConfigurationActivation {
    std::string designation;      // как в таблице; пусто — базовые значения
    std::string fullDesignation;  // с обозначением первой строки
    // Вхождения, исключённые в этом исполнении (подавлены), в порядке столбцов.
    std::vector<OccurrenceId> excluded;
    // Сопряжения, отключённые из-за исключённых компонентов (сами не подавлены): не решаются,
    // не ошибка; вместе с вхождением, из-за которого отключены.
    std::vector<std::pair<MateId, OccurrenceId>> disabledMates;
    // Вхождения, сменившие исполнение детали или подсборки, с отчётом о ссылках сопряжений.
    std::vector<std::pair<OccurrenceId, ReplaceReport>> replaced;
    std::optional<DocumentSolveReport> solve;  // если ActivationOptions::solve
};

/// Last "alerted" state of each sensor, used to report newly raised alerts. It belongs to the live
/// document and is not part of the document content: copying yields an empty memory and assigning
/// keeps the target's own memory, so undo and redo (snapshot restore) do not carry stale state.
class SensorAlertMemory {
public:
    SensorAlertMemory() = default;
    SensorAlertMemory(const SensorAlertMemory&) {}
    SensorAlertMemory(SensorAlertMemory&&) noexcept {}
    SensorAlertMemory& operator=(const SensorAlertMemory&) { return *this; }
    SensorAlertMemory& operator=(SensorAlertMemory&&) noexcept { return *this; }
    bool& operator[](const std::string& id) { return map_[id]; }
    void erase(const std::string& id) { map_.erase(id); }

private:
    std::map<std::string, bool> map_;
};

// ---- деталь в контексте (B1a)

// Новая деталь на грани компонента.
struct NewPartInContext {
    std::string name;
    GeometryRef face;  // плоская грань компонента: плоскость эскиза
    enum class Profile { Rectangle, Circle };
    Profile profile = Profile::Rectangle;
    double width = 20.0;   // прямоугольник: размер по X СК детали; круг: диаметр
    double height = 10.0;  // прямоугольник: размер по Y
    double distance = 10.0;  // выдавливание на расстояние, мм
    bool outward = true;     // по наружной нормали грани (иначе — в компонент)
    std::optional<GeometryRef> upTo;  // «до грани» другого компонента вместо расстояния
    bool fixed = true;                // зафиксировать на месте
};

struct NewPartInContextResult {
    DefinitionId definition = 0;
    OccurrenceId occurrence = 0;
    std::string sketch;    // id операций в документе детали
    std::string extrude;
    std::string reference;  // id внешней ссылки на грань
    std::string upToReference;  // id ссылки «до грани» (если задана)
};

struct ExternalRefreshEntry {
    DefinitionId definition = 0;
    std::string reference;
    modeling::ExternalLinkState before = modeling::ExternalLinkState::Current;
    modeling::ExternalLinkState after = modeling::ExternalLinkState::Current;
    bool applied = false;  // новая геометрия применена
    std::string message;
};

struct ExternalRefreshReport {
    std::vector<ExternalRefreshEntry> entries;
    bool changed = false;  // геометрия хотя бы одной ссылки изменилась
};

// Значение адаптивного параметра, найденное решателем.
struct AdaptiveParameterResult {
    DefinitionId definition = 0;
    std::string definitionName;
    std::string variable;
    double before = 0.0;
    double value = 0.0;
    bool changed = false;  // значение записано в деталь
    bool atBound = false;  // значение упёрлось в границу min/max
};

struct AdaptiveSolveReport {
    std::vector<AdaptiveParameterResult> parameters;
    DocumentSolveReport solve;      // решение сопряжений с найденными значениями
    int iterations = 0;             // шагов Ньютона по параметрам
    int evaluations = 0;            // решений сопряжений с пробными значениями
    double residualNorm = 0.0;      // норма невязки сопряжений в решении
    bool converged = false;         // невязка не больше допуска (adaptiveTolerance)
    // Предупреждения (по-английски, шаблоны перевода — kernelMessages): деталь недоопределена поперёк.
    std::vector<std::string> warnings;
    bool anyChanged() const {
        for (const AdaptiveParameterResult& p : parameters)
            if (p.changed) return true;
        return false;
    }
};

struct ContextRebuildReport {
    std::vector<DefinitionId> rebuilt;  // определения, форма которых записана
    std::vector<ExternalRefreshEntry> entries;
    std::size_t passes = 0;
    std::vector<AdaptiveParameterResult> adaptive;  // адаптивные параметры, значения которых изменились
};

// Ребро графа зависимостей определений: `dependent` строится по геометрии или положению `provider`.
struct DependencyEdge {
    DefinitionId provider = 0;
    DefinitionId dependent = 0;
    enum class Kind { ExternalReference, Adaptive } kind = Kind::ExternalReference;
    std::string reference;    // ExternalReference: "ExtRef001"; Adaptive: переменная детали dependent
    std::string description;  // человекочитаемое описание ребра (компоненты и элементы)
};

// Граф зависимостей «сборка → деталь → сборка» (docs/assembly/IN_CONTEXT.md, раздел 10). Узлы — определения деталей;
// рёбра — внешние ссылки (источник → деталь со ссылкой) и адаптивность (соседний по сопряжению компонент → адаптивная
// деталь). Замороженные, заблокированные, разорванные и потерянные ссылки рёбер не дают.
struct DependencyGraph {
    std::vector<DependencyEdge> edges;
    std::vector<DefinitionId> order;  // порядок построения: поставщики раньше зависимых (пусто при цикле)
    std::vector<DependencyEdge> cycle;  // цепочка рёбер цикла: каждое следующее ребро выходит из зависимого предыдущего
    std::string cycleDetail;            // цепочка цикла без префикса (имена деталей и описания рёбер); пусто — цикла нет
    std::string cycleMessage;           // "dependency cycle: " + cycleDetail; пусто — цикла нет
    bool acyclic() const { return cycle.empty(); }
};

struct ExternalLinkStatus {
    DefinitionId definition = 0;
    std::string definitionName;
    ExternalLinkSummary link;
    modeling::ExternalLinkState state = modeling::ExternalLinkState::Current;
    std::string message;
};

// A direct link (no publication) to a source part that should be referenced through publications (format v38,
// docs/assembly/SKELETON.md, "Строгая публикация"). category: "direct" - the source publishes geometry and the link
// bypasses it; "noPublications" - the source publishes nothing.
struct PublicationViolation {
    DefinitionId definition = 0;  // the part that holds the link
    std::string definitionName;
    std::string reference;        // "ExtRef001"
    std::string referenceName;
    OccurrencePath sourcePath;
    std::string sourceName;
    std::string category;
    std::string suggested;        // id of the publication that covers the elements of the link; "" - none or ambiguous
    std::string suggestedName;
};

class AssemblyDocument {
public:
    explicit AssemblyDocument(std::string name = "Assembly");

    DefinitionId root() const noexcept { return 0; }
    const std::string& name() const { return definitions_[0].name; }

    // ---- определения
    // Ошибки InvalidInput: пустая форма; карта элементов не от этой формы.
    kernel::Result<DefinitionId> addPart(std::string name, PartData data, PartProperties properties = {});
    kernel::Result<DefinitionId> addPartFromSource(std::string name, std::string source,
                                                   const PartResolver& resolver, PartProperties properties = {});
    kernel::Result<DefinitionId> addSubassembly(std::string name, PartProperties properties = {});
    Status setProperties(DefinitionId id, PartProperties properties);
    Status setDefinitionColor(DefinitionId id, std::optional<kernel::AssemblyColor> color);

    // definition() parses the deferred B-rep of a lightweight part; definitionInfo() does not
    // (names, properties, cache). definitions() never parses.
    const Definition& definition(DefinitionId id) const {
        hydrate(id);
        return definitions_.at(id);
    }
    const Definition& definitionInfo(DefinitionId id) const { return definitions_.at(id); }
    // Lightweight mode: parts whose B-rep is not parsed yet.
    std::size_t pendingGeometry() const;
    // Parses every deferred B-rep (errors go to Definition::loadError and are returned).
    Status loadGeometry() const;
    Status loadGeometry(DefinitionId id) const;
    // Builds the missing geometry caches of the parts (levels of detail and properties).
    Status buildCaches(const std::vector<LodSetting>& settings = defaultLodSettings(), bool parallel = false) const;
    // Cache of a part valid for its current revision, building it if necessary; null without geometry.
    std::shared_ptr<const GeometryCache> geometryCache(DefinitionId id) const;

    // ---- simplified representations (format v23)
    const std::vector<SimplifiedRepresentation>& representations() const { return representations_; }
    kernel::Result<std::uint32_t> addRepresentation(SimplifiedRepresentation representation);
    Status updateRepresentation(const SimplifiedRepresentation& representation);
    Status removeRepresentation(std::uint32_t id);
    const std::vector<Definition>& definitions() const { return definitions_; }
    bool hasDefinition(DefinitionId id) const { return id < definitions_.size() && !definitions_[id].removed; }
    // Number of definitions, the root included, without the removed ones.
    std::size_t liveDefinitionCount() const;
    // Drops the definitions of `candidates` (and, when a dropped one is a subassembly, of its components) that no
    // component, execution of a subassembly or mirrored part refers to any more. Returns how many were dropped.
    std::size_t removeUnusedDefinitions(std::vector<DefinitionId> candidates);
    Status setStock(DefinitionId id, std::vector<StockPiece> stock);
    Status setFrameOrigin(DefinitionId id, Definition::FrameOrigin origin);

    // ---- вхождения
    // parent — сборка (по умолчанию верхний уровень). Ошибки InvalidInput: неизвестное
    // определение, родитель не сборка, вставка корня, цикл подсборок.
    kernel::Result<OccurrenceId> addOccurrence(DefinitionId definition, const Transform& placement,
                                               std::string name = {}, std::optional<DefinitionId> parent = {});
    // Удаляет вхождение, сопряжения со ссылками через него и массивы, где оно исходное или опорное.
    Status removeOccurrence(OccurrenceId id);
    Status setPlacement(OccurrenceId id, const Transform& placement);
    Status setFixed(OccurrenceId id, bool fixed);  // только верхний уровень
    Status setOccurrenceColor(OccurrenceId id, std::optional<kernel::AssemblyColor> color);
    Status setOccurrenceSuppressed(OccurrenceId id, bool suppressed);
    Status setOccurrenceName(OccurrenceId id, std::string name);
    Status setOccurrenceDesignation(OccurrenceId id, std::string designation);
    // Состав сборки только для чтения: внешняя подсборка или её часть.
    bool isReadOnlyAssembly(DefinitionId id) const;

    const Occurrence* findOccurrence(OccurrenceId id) const;
    // Новое описание массива того же вида с тем же исходным вхождением (число, шаг, ось…):
    // экземпляры с прежними ключами сохраняют вхождения, ссылки сопряжений через исчезнувшие
    // экземпляры становятся висячими. Ошибки — как у add*Pattern; при ошибке массив не меняется.
    Status editPattern(PatternId id, PatternSpec spec);
    // Вхождение экземпляра массива по ключу; ключ экземпляра по вхождению.
    std::optional<OccurrenceId> patternInstance(PatternId pattern, const std::string& key) const;
    std::optional<PatternInstanceRef> instanceRefOf(OccurrenceId occurrence) const;
    // Сборка, в которой лежит вхождение.
    std::optional<DefinitionId> parentOf(OccurrenceId id) const;
    const std::vector<Occurrence>& topLevel() const { return definitions_[0].occurrences; }

    // Мировое положение конца пути и положение конца пути в СК path[0].
    kernel::Result<Transform> worldPlacement(const OccurrencePath& path) const;
    kernel::Result<Transform> placementInTopLevel(const OccurrencePath& path) const;

    // ---- сопряжения
    // Ошибки: InvalidInput (путь, элемент, имя не найдено, экземпляр массива), Unsupported
    // (геометрия элемента), ошибки prepareMate решателя.
    // container — определение сборки, в которое пишется сопряжение (пути ссылок от его
    // вхождений: path[0] — вхождение в нём); пусто — верхний уровень. Сопряжения определения
    // решаются у вхождений, вставленных гибкими (раздел 16). Внешняя подсборка только для чтения.
    kernel::Result<MateId> addMate(MateSpec spec, std::optional<DefinitionId> container = {});
    Status removeMate(MateId id);
    // Новое описание сопряжения с тем же ID (ссылки разрешаются заново). При ошибке не меняется.
    Status editMate(MateId id, MateSpec spec);
    Status setMateSuppressed(MateId id, bool suppressed);
    const std::vector<DocumentMate>& mates() const { return mates_; }
    // Сопряжение верхнего уровня или определения подсборки.
    const DocumentMate* findMate(MateId id) const;
    // Определение, в котором лежит сопряжение (корень — верхний уровень).
    std::optional<DefinitionId> mateContainer(MateId id) const;

    // ---- автоматические сопряжения и ссылки сопряжений (раздел 18)
    // Вид элемента ссылки; ошибка — ссылка не разрешается.
    kernel::Result<ElementClass> classifyElement(const GeometryRef& ref) const;
    // Предложение сопряжений для пары элементов. Ошибка Unsupported — для пары нет сопряжения.
    kernel::Result<MateSuggestion> suggestMates(const GeometryRef& moving, const GeometryRef& target) const;
    // Пробное решение: вхождение `moving` (верхний уровень, не закреплено) переходит в положение, в
    // котором выполняются specs; остальные вхождения закреплены. Документ не меняется.
    kernel::Result<MatePreview> previewMates(OccurrenceId moving, const std::vector<MateSpec>& specs) const;
    // Переносит `moving` в положение пробного решения и добавляет specs; при ошибке документ не
    // меняется. Возвращает ID сопряжений.
    kernel::Result<std::vector<MateId>> applyMates(OccurrenceId moving, std::vector<MateSpec> specs);
    // Ссылка сопряжения детали по имени (без учёта регистра ASCII) у вхождения path.back().
    kernel::Result<GeometryRef> referenceGeometry(const OccurrencePath& path, const std::string& name) const;
    // Сопрягает вхождение верхнего уровня по ссылкам: каждая ссылка — с одноимённой свободной ссылкой
    // ближайшего компонента (соосность, совпадение или касание по видам сущностей); после этого
    // решает сборку. Ссылка без пары попадает в skipped.
    kernel::Result<ReferenceMateReport> mateByReferences(OccurrenceId occurrence);
    // Новая ссылка стороны сопряжения (0 — a, 1 — b, 2.. — extra); ссылки разрешаются заново, при
    // ошибке сопряжение не меняется.
    Status retargetMate(MateId id, std::size_t side, GeometryRef ref);
    // Сопряжения (верхнего уровня и определений), в которых участвует вхождение: в пути любой
    // стороны есть его ID.
    std::vector<MateId> matesOfOccurrence(OccurrenceId occurrence) const;

    // ---- папки сопряжений верхнего уровня
    // Ошибки InvalidInput: пустое имя, неизвестное сопряжение или сопряжение определения подсборки.
    // Сопряжение входит не более чем в одну папку: добавление в новую папку переносит его.
    kernel::Result<MateFolderId> addMateFolder(std::string name, std::vector<MateId> mates = {});
    Status renameMateFolder(MateFolderId id, std::string name);
    Status removeMateFolder(MateFolderId id);  // сопряжения остаются, вне папки
    // folder пусто — вынуть сопряжение из папки.
    Status moveMateToFolder(MateId mate, std::optional<MateFolderId> folder);
    // Подавляет или возвращает все сопряжения папки.
    Status setMateFolderSuppressed(MateFolderId id, bool suppressed);
    const std::vector<MateFolder>& mateFolders() const { return mateFolders_; }
    std::optional<MateFolderId> folderOfMate(MateId mate) const;

    // Сущность ссылки в СК вхождения верхнего уровня path[0] и в мировой СК.
    kernel::Result<Entity> resolveEntity(const GeometryRef& ref) const;
    kernel::Result<Entity> worldEntity(const GeometryRef& ref) const;

    // ---- гибкие подсборки (раздел 16)
    // Гибкая подсборка: её детали — компоненты решателя верхнего уровня, сопряжения определения
    // входят в общую систему, положения хранит вхождение. Вставка жёсткой подсборки — тело с
    // положениями определения. Включение сохраняет текущие положения деталей (по определению),
    // выключение отбрасывает положения вхождения. Ошибки InvalidInput: не верхний уровень, не
    // сборка, экземпляр или исходное вхождение массива, ссылка жёсткого сопряжения (rigid).
    Status setOccurrenceFlexible(OccurrenceId id, bool flexible);
    // Деталь гибкой подсборки: положение в СК вхождения верхнего уровня path[0] / фиксация.
    // Ошибки InvalidInput: путь не ведёт к детали гибкого вхождения.
    Status setComponentPlacement(const OccurrencePath& path, const Transform& placement);
    Status setComponentFixed(const OccurrencePath& path, bool fixed);
    // Пути деталей вхождения в порядке обхода (без подавленных), положение и фиксация каждой.
    kernel::Result<std::vector<std::pair<OccurrencePath, FlexiblePose>>> flexibleComponents(OccurrenceId id) const;

    // Решает сопряжения, записывает положения вхождений верхнего уровня и пересчитывает массивы.
    kernel::Result<DocumentSolveReport> solve(const SolverOptions& options = {});
    // Перетаскивание точки localPoint (СК вхождения) к target (мировая СК) с учётом сопряжений.
    kernel::Result<DocumentSolveReport> drag(OccurrenceId occurrence, const Vec3& localPoint, const Vec3& target,
                                             const SolverOptions& options = {});
    // То же для компонента по пути: [вхождение] или деталь гибкой подсборки (localPoint — в СК детали).
    kernel::Result<DocumentSolveReport> dragComponent(const OccurrencePath& component, const Vec3& localPoint,
                                                      const Vec3& target, const SolverOptions& options = {});
    // Модель решателя без решения: компонент i — вхождение верхнего уровня occurrenceOf[i]
    // (жёсткое тело) или деталь componentPath[i] гибкой подсборки.
    struct SolverModel {
        Assembly assembly;
        std::vector<OccurrenceId> occurrenceOf;      // вхождение верхнего уровня компонента i
        std::vector<OccurrencePath> componentPath;   // путь компонента i: [вхождение] или путь детали гибкой подсборки
        std::map<MateId, MateId> documentMateOf;  // ID решателя → ID документа
        std::vector<MateId> brokenMates;  // помечены сломанными и пропущены
        std::vector<MateId> suppressedMates;  // подавлены (или вхождение подавлено)
        // Отвергнуты решателем при построении (геометрия перестала подходить сопряжению).
        std::vector<std::pair<MateId, std::string>> rejected;
    };
    kernel::Result<SolverModel> buildSolverModel() const;

    // ---- замена компонента
    // Вхождение начинает ссылаться на другое определение того же вида. Ссылки сопряжений на
    // его элементы ищутся заново: по имени (карта элементов, история, сигнатура), по тому же
    // индексу с той же геометрией, по ближайшей сигнатуре. Неразрешимые — помечаются сломанными.
    kernel::Result<ReplaceReport> replaceOccurrenceDefinition(OccurrenceId id, DefinitionId definition);
    // Новая геометрия определения детали (все вхождения).
    kernel::Result<ReplaceReport> replacePartGeometry(DefinitionId id, PartData data);
    // Повторная загрузка детали из её источника.
    kernel::Result<ReplaceReport> reloadPart(DefinitionId id, const PartResolver& resolver);
    // Исполнение детали у вхождения (таблица параметров документа детали): вхождение переходит
    // на определение с источником «<путь>#<исполнение>» (существующее или новое — свойства
    // исполнения поверх свойств прежнего определения), сопряжения ищутся заново, как при замене.
    // configuration пусто — деталь как сохранена в файле (без «#»). Ошибки InvalidInput: не
    // деталь, нет источника, нет исполнения, исполнение не строится (с причиной).
    kernel::Result<ReplaceReport> setOccurrenceConfiguration(OccurrenceId id, const std::string& configuration,
                                                             const PartResolver& resolver);
    // То же для детали (options.parts) и для внешней подсборки: вхождение переходит на
    // определение-сборку с источником «<путь>#<исполнение>» (документ сборки загружается через
    // options.assemblies, в нём активируется исполнение, сопряжения решаются, состав вставляется
    // как при addSubassemblyFromSource). Ссылки сопряжений внутрь подсборки переносятся по ID
    // вхождений в её файле (sourceId); пропавшее вхождение — сопряжение сломано с причиной.
    // Ошибки InvalidInput: не деталь и не внешняя подсборка, нет исполнения, ошибки загрузки.
    kernel::Result<ReplaceReport> setOccurrenceConfiguration(OccurrenceId id, const std::string& configuration,
                                                             const LoadOptions& options);

    // ---- исполнения сборки (таблица исполнений, раздел 8.2)
    // Таблица с текущими значениями: ячейки активного исполнения и базовые значения
    // синхронизированы с документом (правка вхождения или сопряжения при активном исполнении
    // пишет непустую ячейку этого исполнения, иначе — базовое значение).
    AssemblyConfigurationTable configurationTable() const;
    // Базовые значения столбцов (состояние без исполнения), по одному на столбец.
    std::vector<std::string> configurationBase() const;
    // Новая таблица: проверка (ошибки InvalidInput: неизвестное или не редактируемое вхождение,
    // сопряжение без значения, повтор столбца, пустое или повторённое обозначение, число ячеек,
    // недопустимое значение ячейки, нет активного исполнения), возврат к базовым значениям,
    // затем активация table.active. При ошибке документ не меняется.
    Status setConfigurationTable(AssemblyConfigurationTable table, const LoadOptions& options = {},
                                 const ActivationOptions& activation = {});
    // Делает исполнение активным (пусто — базовые значения): подавление, исполнения
    // компонентов, значения сопряжений; положения, которые были у этого исполнения в прошлый
    // раз, восстанавливаются; затем решение сопряжений. При ошибке документ не меняется.
    kernel::Result<ConfigurationActivation> activateConfiguration(const std::string& designation,
                                                                  const LoadOptions& options = {},
                                                                  const ActivationOptions& activation = {});
    const std::string& activeConfiguration() const { return configurations_.active; }
    std::size_t configurationCount() const { return configurations_.rows.size(); }
    // Свойства корня с обозначением и наименованием активного исполнения (спецификация, BOM
    // подсборки-исполнения).
    PartProperties configurationProperties() const;
    // Полное обозначение строки row таблицы (с обозначением сборки, если первая строка — суффикс).
    std::string configurationFullDesignation(std::size_t row) const;

    // ---- пороги анализа (формат v8): правки сразу в силе, отмена — AssemblyHistory::apply.
    // Ошибка InvalidInput — отрицательное или не конечное число.
    const AnalysisSettings& analysisSettings() const { return analysis_; }
    Status setAnalysisSettings(const AnalysisSettings& settings);

    // ---- датчики (формат v10): правки сразу в силе, отмена — AssemblyHistory::apply.
    // Ошибки InvalidInput: пороги не конечны, для диапазона нижняя граница больше верхней, нет
    // компонента или измерения, группы зазора пусты или пересекаются, повтор ID.
    kernel::Result<std::string> addSensor(AssemblySensor sensor);
    Status editSensor(const std::string& id, AssemblySensor sensor);
    Status removeSensor(const std::string& id);
    const std::vector<AssemblySensor>& sensors() const { return sensors_; }

    // ---- tolerance chains (stage E3, format v30; docs/assembly/TOLERANCE_CHAINS.md)
    const std::vector<ToleranceChain>& toleranceChains() const { return toleranceChains_; }
    // Element references must resolve; indices are stored by name when the part has an element map.
    kernel::Result<std::string> addToleranceChain(ToleranceChain chain);
    Status editToleranceChain(const std::string& id, ToleranceChain chain);
    Status removeToleranceChain(const std::string& id);
    const std::vector<DimensionTolerance>& dimensionTolerances() const { return dimensionTolerances_; }
    // ChainToleranceKind::None erases the record.
    Status setDimensionTolerance(DefinitionId definition, const std::string& dimension, ChainTolerance tolerance);
    // Definition of the part a path ends at; InvalidInput for a broken path.
    kernel::Result<DefinitionId> partDefinitionAt(const OccurrencePath& path) const { return terminalDefinition(path); }
    // The reference with the element name of the part's element map instead of the index.
    void nameElement(GeometryRef& ref) const { storeByName(ref); }
    // Index of the referenced element in the topology of its part.
    kernel::Result<std::uint32_t> elementIndexOf(const GeometryRef& ref) const { return resolveIndex(ref); }
    // Запоминает состояние «сработал» датчика и возвращает прежнее (для предупреждения о новом срабатывании).
    bool exchangeSensorAlert(const std::string& id, bool alerted) const;

    // ---- настройки визуализации (формат v10): правка — один шаг истории.
    const VisualizationSettings& visualization() const { return visualization_; }
    Status setVisualization(const VisualizationSettings& settings);

    // ---- motion study (format v19, docs/assembly/MOTION.md): motors, probes and keyframes; each edit is one history step.
    // addMotor errors InvalidInput: the mate does not exist, is not a root mate of an oriented Angle (rotary) or Distance
    // (linear) type, already has a motor, or the law is invalid (table order, expression syntax, non-finite numbers).
    kernel::Result<std::string> addMotor(AssemblyMotor motor);
    Status editMotor(const std::string& id, AssemblyMotor motor);
    Status removeMotor(const std::string& id);
    const std::vector<AssemblyMotor>& motors() const { return motors_; }
    const MotionStudySettings& motionStudy() const { return motionStudy_; }
    // Errors InvalidInput: duration <= 0, steps < 1 or > 100000, a probe on a component that does not exist.
    Status setMotionStudy(MotionStudySettings settings);
    const AssemblyAnimation& animation() const { return animation_; }
    // Errors InvalidInput: fps outside (0, 240], keyframe times not increasing, an occurrence that does not exist.
    Status setAnimation(AssemblyAnimation animation);
    // Writes the value of a mate without re-binding its references (motion study). The mate must be a root mate.
    Status setMateValue(MateId id, double value);
    // Takes the reference angles of the gear mates at the current poses (a gear train turned through more than half
    // a turn: the angles of a gear mate are wrapped about its reference). Only for a document that is solved.
    Status rebaseGearPhases();

    // ---- collision detection and physical movement while dragging (format v16): one history step.
    const CollisionSettings& collision() const { return collision_; }
    Status setCollision(const CollisionSettings& settings);

    // ---- массивы
    kernel::Result<PatternId> addLinearPattern(const LinearPatternSpec& spec);
    kernel::Result<PatternId> addCircularPattern(const CircularPatternSpec& spec);
    kernel::Result<PatternId> addFeaturePattern(const FeaturePatternSpec& spec);
    // Массивы уровня 2 (раздел 5): по кривой, цепной, по точкам эскиза, по таблице.
    kernel::Result<PatternId> addCurvePattern(const CurvePatternSpec& spec);
    kernel::Result<PatternId> addChainPattern(const ChainPatternSpec& spec);
    kernel::Result<PatternId> addPointsPattern(const PointsPatternSpec& spec);
    kernel::Result<PatternId> addTablePattern(const TablePatternSpec& spec);
    // Пропуск экземпляров: ключи (ComponentPattern::memberKeys) пропущенных; остальные восстанавливаются.
    Status setPatternSkip(PatternId id, const std::vector<std::string>& skipKeys);
    // Разбиение массива в независимые компоненты: экземпляры становятся обычными вхождениями на
    // своих мировых положениях (сопряжения через них сохраняются), массив удаляется. Возвращает
    // вхождения бывших экземпляров.
    kernel::Result<std::vector<OccurrenceId>> explodePattern(PatternId id);
    Status removePattern(PatternId id);  // вместе с экземплярами
    const std::vector<ComponentPattern>& patterns() const { return patterns_; }
    // Пересчитывает преобразования и положения экземпляров всех массивов (вызывается solve).
    Status updatePatterns();

    // ---- зеркальный компонент (раздел 5.5)
    // Зеркальный образ вхождения относительно плоскости: режим RotatedCopy — новое вхождение того же
    // определения (деталь симметрична или это крепёж), NewPart — вхождение нового определения
    // зеркальной детали. Ошибки InvalidInput: не вхождение верхнего уровня, экземпляр массива,
    // подавлено, нулевая нормаль; Unsupported: подсборка, крепёж как новая деталь; InvalidInput:
    // RotatedCopy для несимметричной детали.
    kernel::Result<MirrorReport> mirrorComponent(const MirrorComponentSpec& spec);

    // ---- реструктуризация, копирование, перемещение компонентов (раздел 19)
    // Подсборка из выбранных компонентов: сопряжения между ними переносятся в определение,
    // остальные идут через новое вхождение; мировые положения и число степеней свободы
    // сохраняются. Ошибки InvalidInput: пустой или неоднородный выбор, экземпляр массива, подавленный
    // родитель только для чтения, жёсткое сопряжение через границу выбора, гибкая подсборка в негибкую.
    kernel::Result<FormSubassemblyReport> formSubassembly(const FormSubassemblySpec& spec);
    // Растворение: компоненты подсборки переходят в родителя с сохранением мировых положений,
    // сопряжения подсборки — в родителя. Ошибки InvalidInput: не подсборка, жёсткое сопряжение,
    // массивы или исполнения внутри подсборки.
    kernel::Result<DissolveReport> dissolveSubassembly(const OccurrencePath& path);
    // Перетаскивание компонента на другой уровень: newParent — путь вхождения-сборки (пусто —
    // верхний уровень). Положение компонента в мире сохраняется; изменяется определение родителя
    // (у всех его вхождений).
    kernel::Result<MoveToParentReport> moveOccurrenceTo(const OccurrencePath& source, const OccurrencePath& newParent);
    // Копирование с сопряжениями (раздел 19.3).
    kernel::Result<CopyComponentsReport> copyComponents(const CopyComponentsSpec& spec);
    // Свободное перемещение: движение worldDelta (мировая СК) применяется к компонентам верхнего
    // уровня и деталям гибких подсборок; сопряжения не решаются (решение — за вызывающим).
    Status transformComponents(const std::vector<OccurrencePath>& components, const Transform& worldDelta);
    // Выравнивание без сопряжения: вхождение переходит в положение, в котором выполняются specs
    // (как previewMates), сопряжения не добавляются. Возвращает новое положение.
    kernel::Result<Transform> alignComponent(OccurrenceId moving, const std::vector<MateSpec>& specs);

    // ---- справочные сетки (раздел 14): правки сразу в силе, отмена — AssemblyHistory::apply.
    // Файл читается и проверяется при вставке (kernel::readReferenceMesh): ошибки читателя
    // с префиксом «mesh '<файл>': »; InvalidInput — неизвестная единица, прозрачность вне [0.05, 1].
    kernel::Result<ReferenceMeshId> addReferenceMesh(std::string name, std::string fileName, kernel::MeshFileFormat format,
                                                     std::string data, std::string unit = "mm",
                                                     const Transform& placement = Transform::identity(),
                                                     const kernel::MeshReadLimits& limits = {});
    Status removeReferenceMesh(ReferenceMeshId id);
    Status setReferenceMeshPlacement(ReferenceMeshId id, const Transform& placement);
    Status setReferenceMeshUnit(ReferenceMeshId id, const std::string& unit);
    Status setReferenceMeshDisplay(ReferenceMeshId id, bool visible, double opacity);
    Status setReferenceMeshName(ReferenceMeshId id, std::string name);
    const std::vector<ReferenceMeshComponent>& referenceMeshes() const { return meshes_; }

    // ---- engineering generators (bendcore/assembly_v2/generators.hpp, format v25)
    // Records whose component still exists, in the order of creation.
    std::vector<GeneratorRecord> generators() const;
    // id 0: adds a record; else replaces the record of this id. InvalidInput: unknown id, params
    // that are not a JSON object, no such component of the root.
    kernel::Result<GeneratorId> setGenerator(GeneratorRecord record);

    // ---- pipeline routes (bendcore/assembly_v2/piping.hpp, format v28); same rules as generators.
    std::vector<PipeRouteRecord> pipeRoutes() const;
    kernel::Result<PipeRouteId> setPipeRoute(PipeRouteRecord record);

    // ---- connectors and harnesses (bendcore/assembly_v2/harness.hpp, format v29); records of removed
    // components are not listed.
    std::vector<ConnectorRecord> connectors() const;
    kernel::Result<ConnectorId> setConnector(ConnectorRecord record);
    std::vector<HarnessRecord> harnesses() const;
    kernel::Result<HarnessId> setHarness(HarnessRecord record);
    const ReferenceMeshComponent* findReferenceMesh(ReferenceMeshId id) const;
    // Сетка в мировой СК (масштаб единиц, затем положение), мм.
    kernel::Result<kernel::TriangleMesh> worldReferenceMesh(ReferenceMeshId id) const;

    // ---- сохранённые сечения и измерения (раздел 15): правки сразу в силе, отмена —
    // AssemblyHistory::apply. Сечение — плоскость X, Y или Z мировой СК со смещением в мм
    // (Datum не поддерживается: во сборке нет вспомогательных плоскостей).
    kernel::Result<std::string> addSection(modeling::SavedSection section);
    Status editSection(const std::string& id, modeling::SavedSection section);
    Status removeSection(const std::string& id);
    const std::vector<modeling::SavedSection>& sections() const { return sections_; }
    // Плоскость сечения в мировой СК (flip применён).
    kernel::Result<modeling::SectionPlane> sectionPlane(const std::string& id) const;
    // Элементы a, b задаются индексом или именем; индекс заменяется именем из карты элементов
    // детали (если она есть), чтобы ссылка переживала замену геометрии. Значение измеряется
    // сразу: недопустимый запрос (угол между цилиндрами, исчезнувший компонент) отклоняется.
    kernel::Result<std::string> addMeasurement(modeling::MeasurementType type, GeometryRef a,
                                               std::optional<GeometryRef> b = {}, std::string label = {});
    Status removeMeasurement(const std::string& id);
    Status setMeasurementLabel(const std::string& id, const std::string& label);
    std::vector<AssemblyMeasurementInfo> measurements() const;

    // ---- развёртка
    // overrides — мировые положения вхождений верхнего уровня вместо текущих (разнесённый вид).
    // nestedMotions — движения (мировая СК, применяются после положения детали) вложенных вхождений
    // вместе с их составом (explodedNestedMotions): по префиксам пути сначала внешнее, затем внутреннее.
    // includeSkeletons: also list the reference geometry of skeleton components (the viewport draws it).
    // Parts under the occurrence `under` (any depth) in the frame of the document. The occurrence itself and its
    // ancestors are taken also when suppressed (a shrinkwrapped source is suppressed); parts the suppressed
    // occurrences below it hide stay hidden. Not found path: InvalidInput.
    kernel::Result<std::vector<PlacedOccurrence>> placedPartsUnder(const OccurrencePath& under,
                                                                   PlacedGeometry geometry = PlacedGeometry::Placements) const;
    // World placement of the occurrence at `path` as the document frames it (no explode, no overrides); empty if the
    // path does not lead to an occurrence.
    std::optional<Transform> occurrenceWorld(const OccurrencePath& path) const;
    // Sets or clears the shrinkwrap record of a part (the document does not check the source: it may be gone).
    Status setShrinkwrap(DefinitionId id, std::optional<ShrinkwrapRecord> record);
    kernel::Result<std::vector<PlacedOccurrence>> placedParts(
        const std::map<OccurrenceId, Transform>* overrides = nullptr,
        const std::map<OccurrencePath, Transform>* nestedMotions = nullptr, bool includeSkeletons = false,
        PlacedGeometry geometry = PlacedGeometry::Shapes) const;

    // ---- разнесённые виды
    // addExplodedView не проверяет вид (ссылки проверяют explodedPlacements и explodedNestedMotions);
    // checkExplodedView — полная проверка полей (направления, оси, числа, пути).
    std::size_t addExplodedView(ExplodedView view);
    Status removeExplodedView(std::size_t index);
    // Заменяет вид index проверенным видом (checkExplodedView); при ошибке не меняется.
    Status setExplodedView(std::size_t index, ExplodedView view);
    Status checkExplodedView(const ExplodedView& view) const;
    const std::vector<ExplodedView>& explodedViews() const { return views_; }

    // ---- состояния отображения (explode.cpp, docs/assembly/EXPLODE.md, раздел 5)
    // Состояние — имя и записи видимости, цвета, прозрачности и стиля по путям вхождений. Не зависит от
    // исполнений: смена исполнения состояния не меняет; записи исчезнувших вхождений отбрасываются.
    // Ошибки InvalidInput: пустое или повторное имя, непрозрачность вне 0..1, неизвестное вхождение.
    Status addDisplayState(DisplayState state);
    // Заменяет состояние name (и переименовывает, если state.name другое и свободно).
    Status setDisplayState(const std::string& name, DisplayState state);
    Status removeDisplayState(const std::string& name);
    const std::vector<DisplayState>& displayStates() const { return displayStates_; }
    // Активное состояние; пустое имя — без состояния (все детали видимы, цвета вхождений).
    Status activateDisplayState(const std::string& name);
    const std::string& activeDisplayState() const { return activeDisplay_; }
    // Вид каждой неподавленной детали при состоянии name (пусто — активное).
    kernel::Result<std::vector<ResolvedDisplay>> resolveDisplay(const std::string& name = {}) const;

    // ---- правка подсборки на месте (раздел 17)
    // Подсборку можно править на месте, если это встроенная подсборка (без источника) или внешняя
    // подсборка, вставленная в этот документ (source непусто, не часть чужого файла), без
    // «#исполнение». Определение-исполнение и содержимое чужого файла правятся в своей подсборке.
    bool canEditSubassembly(DefinitionId id) const;
    // Документ правки: состав подсборки как самостоятельный документ сборки. Встроенная — копия
    // определения (ID вхождений, сопряжений и массивов те же, что в родителе); внешняя — её файл
    // (с несохранённой правкой, если она есть). Все операции документа сборки (сопряжения, вставка,
    // массивы, решение, исполнения) работают над ним как над обычным документом.
    // Ошибки InvalidInput: нельзя править на месте (с причиной); чтения/разбора файла.
    kernel::Result<AssemblyDocument> subassemblyDocument(DefinitionId id, const LoadOptions& options = {}) const;
    // Записывает документ правки в определение: встроенная — вхождения, сопряжения, массивы и
    // исполнения определения; внешняя — текст её файла (до сохранения хранится в документе,
    // pendingSources) и состав всех определений с тем же файлом. Сопряжения родителя через
    // исчезнувшие вхождения удаляются. Ошибки InvalidInput: документ не получен от этого
    // определения, документ родителя менялся после открытия правки. При ошибке не меняется.
    // saveOptions — как документ подсборки будет записан в файл (внешняя): те же, что у сохранения
    // этого файла отдельно, тогда текст в точности совпадает.
    kernel::Result<SubassemblyCommitReport> commitSubassembly(DefinitionId id, const AssemblyDocument& edited,
                                                              const LoadOptions& options = {},
                                                              const SaveOptions& saveOptions = {});
    const std::optional<SubassemblyOrigin>& subassemblyOrigin() const { return origin_; }
    // Тексты внешних подсборок с несохранённой правкой на месте: путь (как у Definition::source,
    // без «#») → текст файла.
    const std::map<std::string, std::shared_ptr<const std::string>>& pendingSources() const { return pendingSources_; }
    // Записывает pendingSources в файлы (пути — относительно baseDirectory) и очищает их.
    Status savePendingSources(const std::string& baseDirectory);
    // Файл подсборки source (путь без «#») записан снаружи с текстом text: несохранённая правка
    // снимается, текст становится прежним для обнаружения изменений.
    void sourceSaved(const std::string& source, std::string_view text);
    void setPendingSource(const std::string& source, std::shared_ptr<const std::string> text) {
        pendingSources_[source] = std::move(text);
    }
    // Сравнивает файлы внешних подсборок с прочитанными при загрузке (options.assemblies читает
    // текущий текст): изменённые, пропавшие и подсборки с несохранённой правкой. Подсборки без
    // изменений в списке не повторяются, если includeUnchanged = false.
    std::vector<ExternalSourceChange> externalSourceChanges(const LoadOptions& options, bool includeUnchanged = false) const;
    // Перечитывает файл внешней подсборки id (и всех определений с тем же файлом) и заменяет их
    // состав; вхождения, оставшиеся в файле, сохраняют ID (положения у вхождений, сопряжения родителя
    // остаются). Несохранённая правка файла отбрасывается. Ошибки чтения/разбора — документ не меняется.
    kernel::Result<SubassemblyCommitReport> reloadSubassembly(DefinitionId id, const LoadOptions& options);

    // ---- внешние подсборки и собственный формат
    // Определение-сборка, состав которой загружается из документа сборки source (его
    // сопряжения не решаются: подсборка — жёсткое тело с сохранёнными положениями).
    // Ошибки: IoError/ParseError чтения, цикл внешних подсборок (InvalidInput).
    kernel::Result<DefinitionId> addSubassemblyFromSource(std::string name, std::string source,
                                                          const LoadOptions& options, PartProperties properties = {});
    kernel::Result<std::string> toJson(const SaveOptions& options = {}) const;
    // Ошибки: ParseError (не JSON, чужой формат, нет полей), Unsupported (версия новее).
    // Неразрешимые источники и ссылки — не ошибка, а диагностика LoadReport.
    static kernel::Result<LoadedAssembly> fromJson(std::string_view json, const LoadOptions& options);
    Status saveFile(const std::string& path, const SaveOptions& options = {}) const;
    static kernel::Result<LoadedAssembly> loadFile(const std::string& path,
                                                   std::shared_ptr<const modeling::FeatureRegistry> registry);
    // v16 — настройки столкновений при перетаскивании "collision" (docs/assembly/COLLISION.md); v11 — механические сопряжения (кулачок, паз, путь, винт, рейка-шестерня, шарнир, кардан, линейная связь:
    // поля "leftHanded", "followTangent", "mechPhase" сопряжения, раздел 10.5); v12 — правка подсборки на месте: массивы "patterns", исполнения "configurations" встроенных подсборок,
    // положения деталей гибких подсборок в исполнениях (раздел 17); v10 — датчики "sensors" и настройки визуализации "visualization" (docs/assembly/ANALYSIS.md); v9 — массивы уровня 2,
    // пропуск «skip», зеркальная деталь «mirror» (раздел 5); v8 — переопределённая масса покупного изделия (свойства
    // определения "massOverride", "centerOfMass") и пороги анализа "analysis"; v7 — гибкие подсборки (флаг и положения
    // компонентов у вхождения, сопряжения определений, вложенные вхождения в шагах разнесённого вида);
    // v6 — сопряжения уровня 2 (valueMax, extra, lockRotation, lockPhase); v5 — сохранённые «sections» и «measurements»,
    // v4 — справочные сетки «referenceMeshes», v3 — таблица исполнений «configurations»
    // (v1–v3 читаются).
    // v17 — деталь в контексте сборки: у определения детали без источника "partDocument" — текст документа детали
    // (с внешними ссылками, формат детали 28; раздел 10.5, docs/assembly/IN_CONTEXT.md).
    // v19 — исследование движения: приводы "motors", точки и длительность "motionStudy", ключевые кадры "animation" (docs/assembly/MOTION.md).
    // v20 — разнесённые виды уровня 2 (шаги "kind": rotate, radial; "sequential", "showLines", "animation"),
    // состояния отображения "displayStates" и "activeDisplayState", столбцы исполнений fixed, placement, color,
    // patternCount, положения гибких подсборок внутри встроенных подсборок (docs/assembly/EXPLODE.md).
    // v21 — адаптивные детали и встроенный несохранённый документ детали: у детали с источником "pendingPartDocument" — текст
    // документа детали, правленного в контексте и ещё не сохранённого в файл источника (раздел 11).
    // v22 - B2: skeleton definitions ("skeleton": true) and the layout sketch ("layout").
    // v24 - B3: assembly features "assemblyFeatures" and hole series "holeSeries".
    // v25 - D2a: engineering generators "generators" and "next"."generator" (docs/assembly/GENERATORS.md).
    // v28 - E1: pipeline routes "pipeRoutes" and "next"."pipeRoute" (docs/assembly/PIPING.md).
    // v29 - E2: "connectors", "harnesses" and their "next" counters (docs/assembly/HARNESS.md).
    // v30 - E3: tolerance chains "toleranceChains" and "dimensionTolerances" (docs/assembly/TOLERANCE_CHAINS.md).
    // v31 - E4: "stock" of part definitions and "frame" of frame subassemblies (docs/assembly/FRAMES_IN_ASSEMBLY.md).
    // v32 - F7: cut by a sketch ("profile": "sketch", "sketch"), configuration columns of assembly features
    // ("featureSuppression", "featureParameter" with "parameter"), "autoUpdate" of hole series.
    // v33 - F5a: standard part definitions record their table, designation and table version ("standard"), command
    // «Обновить стандартные изделия».
    // v34 - F2: frame of nested explode steps ("frame": "parent"), reference point of radial steps
    // ("reference": "massCenter").
    // v35 - F6a: "owned" of generator records: manual edits of generator parts survive a rebuild
    // (docs/assembly/GENERATORS.md).
    // v36 - F4: "sourceHash" of part definitions with a source (FNV-1a of the file text, decimal string: changes of
    // the part files are found without reading them into the model, also in the lightweight mode) and "shrinkwrap"
    // of definitions made by the shrinkwrap command (the record that tells when the shell is stale).
    // v38 - F3: "skeletonSize" of skeleton part definitions (full side of the planes and axes, mm; absent: 100) and
    // "strictPublications" of the document (report of direct links to sources that publish geometry).
    // v39 - F10: "type" of a tolerance chain ("planar" or "angular"; no key - a linear chain) and "angle" of a chain link
    // (the angular tolerance of the direction of a planar link, degrees: a tolerance object like "tolerance").
    static constexpr int kFormatVersion = 39;

    // ---- деталь в контексте сборки (B1a, docs/assembly/IN_CONTEXT.md)
    // Новая деталь в сборке: плоская грань `face` компонента задаёт плоскость эскиза, деталь ставится на месте
    // (СК детали: XY — плоскость грани, Z — наружная нормаль, начало — центр грани). Документ детали
    // строится сразу: ссылка на грань, плоскость, эскиз профиля и выдавливание (на расстояние или до грани другого
    // компонента). Ошибки InvalidInput: нет грани, грань не плоская, размеры <= 0. При ошибке документ не меняется.
    kernel::Result<NewPartInContextResult> createPartInContext(const NewPartInContext& spec);
    // Документ детали определения (разбор partDocument). InvalidInput: определение не деталь или у него нет документа.
    kernel::Result<modeling::PartDocument> partDocumentOf(DefinitionId id) const;
    // Описание внешней ссылки для PartDocument::addExternalReference: элементы `elements` детали по пути `source`
    // в координатах детали вхождения `host`. Ошибки InvalidInput: пути, элемент, у источника нет карты имён.
    kernel::Result<modeling::ExternalReferenceSpec> externalReferenceSpec(const OccurrencePath& host, const OccurrencePath& source,
                                                                          modeling::ExternalGeometryKind kind,
                                                                          const std::vector<ElementRef>& elements) const;
    // Сопоставляет ссылки документа детали с источниками в сборке: ставит «текущее состояние источника» (значок устаревшей
    // ссылки) и, если apply, применяет новую геометрию к ссылкам, не замороженным и не разорванным. Документ детали
    // потом перестраивается вызывающим (rebuild). Ссылка, источник которой пропал, помечается потерянной.
    kernel::Result<ExternalRefreshReport> refreshExternalReferences(modeling::PartDocument& part, bool apply) const;
    // Записывает перестроенный документ детали в определение: форма, карта имён, текст документа (у детали с файлом —
    // ожидающий текст файла, pendingSources). Положения вхождений не меняются; сопряжения перепроверяются.
    // Ошибки InvalidInput: не деталь, исполнение детали (источник с «#»), документ не строится.
    kernel::Result<ReplaceReport> commitPartInContext(DefinitionId id, modeling::PartDocument& part);
    // Перестроение по требованию: детали со ссылками на изменившиеся источники перестраиваются в порядке зависимостей,
    // пока ссылки не перестанут меняться. `only` — только эти определения (пусто — все). Ошибка OperationFailed —
    // ссылки не успокаиваются (цепочка зависимостей замкнута).
    kernel::Result<ContextRebuildReport> rebuildInContext(const std::vector<DefinitionId>& only = {});
    // ---- адаптивные детали и граф зависимостей (B1b, docs/assembly/IN_CONTEXT.md, разделы 9-10)
    // Допуск невязки адаптивного решения (норма невязки сопряжений).
    static constexpr double kAdaptiveTolerance = 1e-7;
    // Решает сопряжения, считая адаптивные параметры деталей неизвестными: положения компонентов и параметры
    // ищутся совместным Левенбергом — Марквардтом (якобиан по положениям аналитический, по параметру — одна
    // разность с перестроением детали, гессиан JᵀJ). Шаг — наименьшей нормы: параметры дешёвые, повороты
    // адаптивных компонентов дорогие. Деталь перестраивается по найденному значению (commitPartInContext),
    // положения решаются заново. Деталь без изменения значения не перестраивается. Без адаптивных параметров —
    // обычное solve; если обычное solve уже выполняет сопряжения, параметры не меняются. Ошибки: InvalidInput
    // (параметр не найден, документ детали не строится), OperationFailed (граф зависимостей замкнут — цепочка
    // в сообщении). Не сошлось — результат с converged = false, значения лучшие найденные; документ меняется
    // только если невязка уменьшилась. warnings — детали, недоопределённые поперёк.
    kernel::Result<AdaptiveSolveReport> solveAdaptive(const SolverOptions& options = {});
    // Граф зависимостей определений; при цикле — цепочка и сообщение.
    DependencyGraph dependencyGraph() const;

    // Состояние внешних ссылок всех деталей: Current, Stale (источник изменился), Frozen, Broken, Lost.
    std::vector<ExternalLinkStatus> externalLinks() const;
    // Состояние одной ссылки (по сводке) — значок в дереве.
    ExternalLinkStatus externalLinkStatus(DefinitionId definition, const ExternalLinkSummary& link) const;

    // ---- skeleton, published geometry, copy of geometry (B2, docs/assembly/SKELETON.md)
    // Size of the planes and axes of a skeleton, mm (format v38). The shape is rebuilt from the document of the
    // part (replacePartGeometry): names of the elements stay, the mates are revalidated by names; components
    // mated to planes and axes do not move (they are symmetric about the origin), those mated to vertices or
    // ends of edges do. InvalidInput: not a skeleton, size not finite and positive.
    static constexpr double kDefaultSkeletonSize = 100.0;
    Status setSkeletonSize(DefinitionId id, double size);
    // Size that covers the common bounding box of the unsuppressed parts that are not skeletons: twice the
    // farthest distance of a corner of the box from the origin of the skeleton, times (1 + margin), rounded up to
    // 10 mm. Applies it (setSkeletonSize) and returns it. InvalidInput: no such parts, margin < 0.
    kernel::Result<double> fitSkeletonSize(DefinitionId id, double margin = 0.2);
    // Adds the skeleton part (a document of sketches and datums only) as a fixed component at the origin.
    // InvalidInput: the document is not a skeleton or does not build.
    kernel::Result<SkeletonResult> addSkeleton(const std::string& name, const modeling::PartDocument& document);
    // Publications of the part of the component `path` (a part with a document). Empty: nothing is published.
    kernel::Result<std::vector<SourcePublication>> publicationsOf(const OccurrencePath& path) const;
    // Publishing operations of a part definition: each edits the part document and commits it (commitPartInContext).
    kernel::Result<std::string> publishElement(DefinitionId id, const std::string& name, const ElementRef& element);
    kernel::Result<std::string> publishFeature(DefinitionId id, const std::string& name, const std::string& featureId);
    Status renamePublication(DefinitionId id, const std::string& publication, const std::string& name);
    Status removePublication(DefinitionId id, const std::string& publication);
    // Reference of the part of `host` to a publication of the part of `source`. kind Face takes a published face or
    // plane (for a sketch: its plane), Edges takes a published edge, axis or sketch.
    kernel::Result<modeling::ExternalReferenceSpec> publicationReferenceSpec(const OccurrencePath& host, const OccurrencePath& source,
                                                                             const std::string& publication,
                                                                             modeling::ExternalGeometryKind kind) const;
    // Copies the published geometry into the document of the part of `host`: a datum plane (plane, face), a datum
    // axis (axis, straight edge) or a datum plane with a sketch of projected curves (sketch). linked = false breaks
    // the references after copying, so the geometry stays as it is. The caller commits the part.
    kernel::Result<CopyGeometryResult> copyGeometry(modeling::PartDocument& part, const OccurrencePath& host,
                                                    const OccurrencePath& source, const std::vector<std::string>& publications,
                                                    bool linked) const;
    // A new part from a published skeleton sketch (and plane), placed like the skeleton and fixed.
    kernel::Result<NewPartFromSkeletonResult> createPartFromSkeleton(const NewPartFromSkeleton& spec);

    // Strict publication mode (format v38): new links to a source that publishes nothing are refused (error with the
    // name of the source); links that exist stay and are listed by publicationViolations.
    bool strictPublications() const noexcept { return strictPublications_; }
    void setStrictPublications(bool on) noexcept { strictPublications_ = on; }
    // Direct links of the parts to sources that publish geometry ("direct") or publish nothing ("noPublications").
    // Computed without the flag. Broken links and links whose source path does not resolve are not listed.
    std::vector<PublicationViolation> publicationViolations() const;
    // Makes the direct link `reference` of the part `host` a link to a publication of its source (empty: the one that
    // covers all elements of the link). The geometry of the link is not touched: the publication must cover the same
    // element (area and centre of mass of a face, length of edges, 1e-6). InvalidInput: no such link, locked, broken,
    // the source does not resolve, no (covering) publication, another element. The part is committed like a
    // renamed publication (the revision does not grow).
    Status rebindLink(DefinitionId host, const std::string& reference, const std::string& publication = "");

    // ---- layout sketch (B2)
    const std::optional<LayoutSketch>& layout() const noexcept { return layout_; }
    // Sets (or replaces) the layout sketch data; the block parts and components are updated by updateLayoutParts.
    // InvalidInput: the layout does not solve (no block instance, unsupported constraint).
    kernel::Result<LayoutSolution> setLayout(modeling::SketchData data);
    Status removeLayout();
    kernel::Result<LayoutSolution> solveLayout() const;
    // Sets the value of a dimension constraint, solves and stores the positions (the mechanism moves); the bound
    // components follow. OperationFailed: the mechanism does not assemble at the value (nothing changes).
    kernel::Result<LayoutSolution> driveLayout(int constraint, double value);
    kernel::Result<LayoutSweep> sweepLayout(int constraint, double from, double to, int steps) const;
    // Drag (format-independent, F3): the point `local` of the block instance `instance` (in the frame of the block)
    // is pulled to `target` (the frame of the sketch) with the constraints held (1e-7). The mechanism moves from its
    // current positions, so a branch does not change; a target out of reach gives the nearest reachable point.
    // previewLayoutDrag leaves the document as it is. commitLayoutDrag stores the positions in the sketch and moves
    // the bound components. OperationFailed: no freedom (0 degrees of freedom) or the mechanism does not assemble at
    // the target (nothing changes). InvalidInput: no such instance, no layout, not finite numbers.
    kernel::Result<LayoutSolution> previewLayoutDrag(modeling::SketchEntityId instance, const Eigen::Vector2d& local,
                                                     const Eigen::Vector2d& target) const;
    kernel::Result<LayoutSolution> commitLayoutDrag(modeling::SketchEntityId instance, const Eigen::Vector2d& local,
                                                    const Eigen::Vector2d& target);
    // Creates a part per block and a component per instance (first call), then keeps them in step with the layout:
    // rebuilds changed blocks, moves components, adds components for new instances and removes those of deleted
    // ones. InvalidInput: no layout, thickness <= 0, a block with no closed profile, a scaled instance.
    // `onlyBlock` (F3): works on the instances of that block only; the parts, components and bindings of the other
    // blocks are not touched (the thickness is then the stored one). InvalidInput: no such block or no instance.
    kernel::Result<LayoutPartsReport> updateLayoutParts(std::optional<double> thickness = std::nullopt,
                                                        const std::map<modeling::SketchEntityId, int>& levels = {},
                                                        const std::string& onlyBlock = "");

    // ---- assembly features (B3, format v24, docs/assembly/ASSEMBLY_FEATURES.md). They change the shapes
    // of the components in this assembly only (placedParts, BOM, mass, interference, STEP, drawings), never
    // the part documents. InvalidInput: bad sizes, no target, no edge, the feature changes nothing.
    const std::vector<AssemblyFeature>& assemblyFeatures() const noexcept { return features_; }
    kernel::Result<std::string> addAssemblyFeature(AssemblyFeature feature);
    Status editAssemblyFeature(const std::string& id, AssemblyFeature feature);
    Status removeAssemblyFeature(const std::string& id);
    Status setAssemblyFeatureSuppressed(const std::string& id, bool suppressed);
    // Problems and the number of changed parts of every feature at the current positions.
    kernel::Result<std::vector<AssemblyFeatureStatus>> assemblyFeatureStatus() const;
    // Parts changed by the features at the current positions (empty: no features).
    kernel::Result<std::vector<MachinedPart>> machinedParts() const;

    // ---- hole series (B3): a hole through a stack of parts, written into every part document and linked.
    const std::vector<HoleSeries>& holeSeries() const noexcept { return series_; }
    const HoleSeries* findHoleSeries(const std::string& id) const;
    // InvalidInput: parts (at least one, no repeats, each with a part document), size or row not in the
    // table, the axis does not cross a part, a coaxial hole of another diameter. No change on error.
    kernel::Result<std::string> addHoleSeries(const HoleSeriesSpec& spec);
    // New parameters or new positions: the linked operations are updated, those of parts that left the
    // series removed. The fasteners of the series are removed (fasteners::updateSeries puts them back).
    Status updateHoleSeries(const std::string& id, const HoleSeriesSpec& spec);
    // Removes the operations of the series from the part documents and its fasteners.
    Status removeHoleSeries(const std::string& id);
    Status setHoleSeriesAutoUpdate(const std::string& id, bool autoUpdate);
    // Message of the last automatic update that failed (empty: none).
    Status setHoleSeriesUpdateError(const std::string& id, std::string message);
    // True: the components moved, the linked holes are at their old positions.
    kernel::Result<bool> holeSeriesStale(const std::string& id) const;
    // Measured stack of the series at the current positions. InvalidInput: a part has no coaxial hole.
    kernel::Result<SeriesStack> holeSeriesStack(const std::string& id) const;
    Status setSeriesFastener(const std::string& id, std::optional<SeriesFastener> fastener);

    // ---- обмен STEP (структура, имена, цвета, положения; сопряжения в STEP не пишутся)
    // `componentPaths` (optional): for every definition of the result, for every component, the
    // occurrence path of that component relative to the definition.
    // `pmi` (optional): fills AssemblyDefinition::pmi of the parts with saved measurements (nominal
    // dimensions, bendcore/modeling/pmi_export.hpp); what could not be written is named in `pmi->warnings`.
    struct PmiExport {
        std::vector<std::string> warnings;
    };
    kernel::Result<kernel::AssemblyDocument> toXcaf(std::vector<std::vector<OccurrencePath>>* componentPaths = nullptr,
                                                    PmiExport* pmi = nullptr) const;
    static kernel::Result<AssemblyDocument> fromXcaf(const kernel::AssemblyDocument& xcaf);
    kernel::Result<std::string> exportStep(const kernel::AssemblyWriteOptions& options = {}) const;
    static kernel::Result<AssemblyDocument> importStep(std::string_view step);
    // ---- exchange of level 2 (D3, ASSEMBLY_DOCUMENT.md, section "Exchange of level 2")
    // STEP with the appearance of a display state (colours, transparency, hidden components) and
    // layers named after display states.
    kernel::Result<std::string> exportStepDisplay(const DisplayExportOptions& display,
                                                  const kernel::AssemblyWriteOptions& options = {}) const;
    kernel::Result<kernel::AssemblyDocument> toXcafDisplay(const DisplayExportOptions& display) const;
    // STEP as a set of files with external references (the main file is the first), and back.
    // `pmi`: the saved measurements of the parts go to the files as AP242 dimensions (nominal values;
    // the schema must be AP242); `warnings` names the parts whose PMI could not be written.
    kernel::Result<std::vector<kernel::StepFile>> exportStepSet(const std::string& stem,
                                                                const kernel::AssemblyWriteOptions& options = {},
                                                                bool pmi = false,
                                                                std::vector<std::string>* warnings = nullptr) const;
    // `pmi`: the dimensions of the files go to Definition::importedDimensions.
    static kernel::Result<AssemblyDocument> importStepSet(const std::vector<kernel::StepFile>& files,
                                                          const std::string& mainName, bool pmi = true);

private:
    friend class JsonLoader;
    friend struct ComponentOps;
    Occurrence* findOccurrenceMutable(OccurrenceId id);
    Status checkEditable(OccurrenceId id) const;
    Status mergeExternal(DefinitionId target, const AssemblyDocument& sub, const std::string& subSource);
    bool containsDefinition(DefinitionId container, DefinitionId target) const;
    kernel::Result<DefinitionId> terminalDefinition(const OccurrencePath& path) const;
    // Гибкая подсборка (path[0] — вхождение верхнего уровня, путь ведёт к детали) и ключ положения.
    const Occurrence* flexibleTop(const OccurrencePath& path) const;
    Transform flexiblePlacementOf(const Occurrence& top, const OccurrencePath& relative) const;
    // Положение компонента-тела в мире: вхождение верхнего уровня или деталь гибкой подсборки.
    kernel::Result<Transform> componentPose(const OccurrencePath& path) const;
    // Сущность ссылки в СК самой детали (компонент гибкой подсборки).
    kernel::Result<Entity> localEntityForBound(const GeometryRef& ref, const BoundElement& bound) const;
    // Геометрия внешней ссылки в координатах детали, которой принадлежит host (контекст B1a, in_context.cpp).
    struct ContextGeometry {
        TopoDS_Shape shape;
        std::string stamp;
        std::vector<modeling::TopoReference> elements;
    };
    // Geometry of a publication of the source part in the coordinates of the host component (B2).
    kernel::Result<ContextGeometry> publicationGeometry(const Transform& hostWorld, const OccurrencePath& source,
                                                        const std::string& publication,
                                                        modeling::ExternalGeometryKind kind) const;
    // Stores a document edit that leaves the geometry as it is (publications): text, summaries, pending file.
    Status storePartDocument(DefinitionId id, const modeling::PartDocument& part);
    // InvalidInput when a reference of the part of `host` to the part of `source` would close a dependency cycle.
    Status checkReferenceCycle(const OccurrencePath& host, const OccurrencePath& source) const;
    // copyGeometry for a host that may not exist yet (its world placement and path are given).
    kernel::Result<CopyGeometryResult> copyInto(modeling::PartDocument& part, const Transform& hostWorld, const OccurrencePath& hostPath,
                                                const OccurrencePath& source, const std::vector<std::string>& publications,
                                                bool linked) const;
    // "" when the source part publishes nothing; else the id of the one publication that covers all elements.
    // InvalidInput: the elements are not published.
    kernel::Result<std::string> publicationOfElements(const OccurrencePath& source, const std::vector<ElementRef>& elements) const;
    // The refusal of a new direct link in the strict publication mode (names the source).
    kernel::Error strictRefusal(const OccurrencePath& source) const;
    kernel::Result<ContextGeometry> contextGeometry(const Transform& hostWorld, const OccurrencePath& source,
                                                    modeling::ExternalGeometryKind kind,
                                                    const std::vector<modeling::TopoReference>& stored,
                                                    const std::vector<ElementRef>& fresh) const;
    // Состояние источника без построения геометрии (штамп): определение, его ревизия, положение относительно host.
    kernel::Result<std::string> contextStamp(const Transform& hostWorld, const OccurrencePath& source) const;
    void updateLinkSummary(Definition& d);
    // Цепочка цикла графа `edges`, проходящего через определение `id` (без префикса; пусто — такого цикла нет).
    std::string cycleMessageThrough(DefinitionId id, const std::vector<DependencyEdge>& edges) const;
    std::string cycleText(const std::vector<DependencyEdge>& cycle) const;
    // Рёбра графа зависимостей; `overrideId` != 0 — вместо сводки ссылок этого определения берутся `links`.
    std::vector<DependencyEdge> dependencyEdges(DefinitionId overrideId = 0, const std::vector<ExternalLinkSummary>* links = nullptr) const;
    // Группы сопряжённых адаптивных деталей решаются вместе: путь от одной из них к другой добавляет обратное ребро.
    void addJointAdaptiveEdges(std::vector<DependencyEdge>& edges) const;
    // Грань или ребро направляющей кулачка/паза/пути в СК компонента решателя.
    kernel::Result<TopoDS_Shape> guideShape(const GeometryRef& ref, const BoundElement& bound) const;
    bool sameComponent(const GeometryRef& a, const GeometryRef& b) const;
    // Все списки сопряжений: верхнего уровня и определений.
    std::vector<std::vector<DocumentMate>*> mateLists();
    std::vector<const std::vector<DocumentMate>*> mateLists() const;
    void eraseMatesIf(const std::function<bool(const DocumentMate&)>& pred);
    // Приводит flexComponents гибкого вхождения к составу определения (недостающие — из определения).
    void syncFlexible(Occurrence& top);
    std::vector<std::pair<OccurrencePath, FlexiblePose>> flexiblePoseList(const Occurrence& top, bool skipSuppressed) const;
    void revalidateList(std::vector<DocumentMate>& list, ReplaceReport& report);
    Status checkMateContainer(DefinitionId container) const;
    Status bindSide(const GeometryRef& ref, BoundElement& bound, bool requireElement) const;
    // Перепроверяет все сопряжения после изменения определений.
    void revalidateMates(ReplaceReport& report);
    struct PatternMember {
        std::string key;
        Transform transform;
    };
    kernel::Result<std::vector<PatternMember>> computePatternTransforms(const ComponentPattern& pattern) const;
    // Members of the level-2 kinds (curve, chain, points, table): patterns_level2.cpp.
    kernel::Result<std::vector<PatternMember>> computeLevel2Members(const ComponentPattern& pattern) const;
    Status syncPatternInstances(ComponentPattern& pattern, std::vector<PatternMember> members);
    // Ссылки сопряжений через экземпляры массивов: path[0] по ключу; исчезнувший экземпляр —
    // сопряжение висячее (brokenReason), вернувшийся — привязывается заново.
    void refreshInstanceRefs();
    // Привязка ссылки через экземпляр (path[0] по instance); ошибка — экземпляра нет.
    Status resolveInstanceRef(GeometryRef& ref) const;
    kernel::Result<DocumentSolveReport> solvePass(const SolverOptions& options);
    void applyPoses(const SolverModel& model, const std::vector<Transform>& poses);
    kernel::Result<SolverModel> buildSolverModelWith(const std::set<OccurrenceId>& extraInstances) const;
    // Предупреждения адаптивного решения по текущим положениям (adaptive.cpp).
    kernel::Result<std::vector<std::string>> adaptiveWarnings() const;
    kernel::Result<PatternId> addPattern(PatternKind kind, OccurrenceId seed, std::optional<OccurrenceId> reference,
                                         PatternSpec spec);
    // Applies the features to the placed parts (shape and `machined`), collecting the machined shapes.
    Status machine(std::vector<PlacedOccurrence>& parts, std::vector<MachinedPart>* machined,
                   std::map<std::string, AssemblyFeatureStatus>* status) const;
    Status checkAssemblyFeature(const AssemblyFeature& feature) const;
    Status checkAssemblyFeatureSizes(const std::string& id) const;
    // Tool of a sketch profile: local frame, profile in XY, z in [-depth, 0].
    kernel::Result<TopoDS_Shape> sketchTool(const modeling::SketchData& sketch, const std::string& json,
                                            double depth) const;
    // Replaces the index of a stored face or edge reference by its persistent name: the holes of a series
    // renumber the elements of the part they are written into.
    void storeByName(GeometryRef& ref) const;
    // InvalidInput: the face of the placement is gone or not planar, the direction is zero.
    kernel::Result<PlacementFrame> resolvePlacement(const FeaturePlacement& placement) const;
    // Writes (or updates) the hole operations of a series; `old` are the members of the previous state.
    Status writeSeries(HoleSeries& series, const std::vector<HoleSeriesMember>& old);
    // Removes the operations of `members` that are not used by `keep`.
    Status removeSeriesOperations(const std::vector<HoleSeriesMember>& members, const std::vector<HoleSeriesMember>& keep);
    std::vector<AssemblyFeature> features_;
    std::vector<HoleSeries> series_;
    mutable std::map<std::string, std::shared_ptr<const MachinedPart>> machiningCache_;
    mutable std::map<std::string, TopoDS_Shape> sketchToolCache_;  // by sketch JSON and depth
    mutable std::map<std::string, std::vector<std::pair<std::string, std::string>>> machiningNotes_;
    void collectPlaced(DefinitionId def, const Transform& world, OccurrencePath& path, const std::string& prefix,
                       const std::map<OccurrenceId, Transform>* overrides,
                       const std::map<OccurrencePath, Transform>* nested, const Transform& carry,
                       const Occurrence* flexible, const Transform& flexibleWorld, std::size_t flexibleDepth,
                       PlacedGeometry geometry, std::vector<PlacedOccurrence>& out,
                       const OccurrencePath* under = nullptr) const;
    kernel::Result<std::uint32_t> resolveIndex(const GeometryRef& ref) const;
    // Элемент детали в мировых координатах и его индекс; ошибка — причина висячей ссылки.
    kernel::Result<TopoDS_Shape> worldElementOf(const GeometryRef& ref) const;
    kernel::Result<Entity> entityForBound(const GeometryRef& ref, const BoundElement& bound) const;
    kernel::Result<BoundElement> remapSide(const GeometryRef& ref, const BoundElement& old,
                                           DefinitionId newDefinition) const;
    // a, b, c — компоненты решателя сторон a, b и extra[0] (если есть).
    kernel::Result<Mate> solverMate(const DocumentMate& mate, ComponentId a, ComponentId b, ComponentId c = 0) const;
    // ---- правка подсборки на месте (serialization.cpp, subassembly_edit.cpp)
    LoadOptions effectiveOptions(const LoadOptions& options) const;  // pendingSources поверх options.assemblies
    Status mergeExternalImpl(DefinitionId target, const AssemblyDocument& sub, const std::string& subSource,
                             bool reuseIds, const SubassemblyOrigin* shareParts);
    kernel::Result<ReplaceReport> setEmbeddedConfiguration(OccurrenceId id, const std::string& configuration,
                                                           const LoadOptions& options);
    kernel::Result<DefinitionId> buildVariant(DefinitionId base, const std::string& designation, const LoadOptions& options);
    Status refillVariant(DefinitionId variant, const LoadOptions& options);
    Status refillExternal(DefinitionId id, const LoadOptions& options, SubassemblyCommitReport& report);
    ConfigurationState configurationState() const;
    Status setConfigurationState(ConfigurationState state);
    // Исполнения сборки (configurations.cpp).
    Status checkConfigurationTable(const AssemblyConfigurationTable& table) const;
    kernel::Result<std::string> columnValue(const AssemblyConfigurationColumn& column) const;
    Status writeColumnValue(const AssemblyConfigurationColumn& column, const std::string& value,
                            const LoadOptions& options, ConfigurationActivation& report);
    void captureConfiguration();
    void captureInto(AssemblyConfigurationTable& table, std::vector<std::string>& base) const;
    void pruneConfigurationColumns();  // столбцы удалённых вхождений и сопряжений
    kernel::Result<ConfigurationActivation> applyConfiguration(const std::string& designation, const LoadOptions& options,
                                                               const ActivationOptions& activation);
    std::optional<OccurrencePath> remapPathInto(const OccurrencePath& path, DefinitionId newDefinition) const;

    void hydrate(DefinitionId id) const;
    // definitions_[id] with its B-rep parsed.
    const Definition& geom(DefinitionId id) const {
        hydrate(id);
        return definitions_[id];
    }

    mutable std::vector<Definition> definitions_;  // hydration and caches fill them lazily
    std::vector<SimplifiedRepresentation> representations_;
    std::uint32_t nextRepresentation_ = 1;
    std::optional<LayoutSketch> layout_;
    bool strictPublications_ = false;
    // Places the components bound to the layout at the poses of `s` (setPlacement).
    Status moveLayoutComponents(const LayoutSolution& s);
    std::vector<DocumentMate> mates_;
    std::vector<MateFolder> mateFolders_;
    MateFolderId nextMateFolder_ = 1;
    std::vector<ComponentPattern> patterns_;
    std::vector<ExplodedView> views_;
    std::vector<DisplayState> displayStates_;
    std::string activeDisplay_;
    void pruneDisplayStates();  // записи исчезнувших вхождений
    OccurrenceId nextOccurrence_ = 1;
    MateId nextMate_ = 1;
    // Идентификаторы сопряжений внешних подсборок (не сохраняются: файл подсборки читается
    // заново): отдельное пространство, чтобы не сдвигать nextMate_.
    MateId nextExternalMate_ = 0x80000000u;
    PatternId nextPattern_ = 1;
    std::vector<ReferenceMeshComponent> meshes_;
    std::vector<modeling::SavedSection> sections_;
    // mutable: measurements() stores the last value found of each resolved measurement.
    mutable std::vector<SavedAssemblyMeasurement> measurements_;
    ReferenceMeshId nextMesh_ = 1;
    std::vector<GeneratorRecord> generators_;
    GeneratorId nextGenerator_ = 1;
    std::vector<PipeRouteRecord> pipeRoutes_;
    PipeRouteId nextPipeRoute_ = 1;
    std::vector<ConnectorRecord> connectors_;
    ConnectorId nextConnector_ = 1;
    std::vector<HarnessRecord> harnesses_;
    HarnessId nextHarness_ = 1;
    AnalysisSettings analysis_;
    std::vector<AssemblySensor> sensors_;
    std::vector<ToleranceChain> toleranceChains_;
    std::vector<DimensionTolerance> dimensionTolerances_;
    Status checkToleranceChain(ToleranceChain& chain) const;
    VisualizationSettings visualization_;
    CollisionSettings collision_;
    std::vector<AssemblyMotor> motors_;
    MotionStudySettings motionStudy_;
    AssemblyAnimation animation_;
    mutable SensorAlertMemory sensorAlerts_;  // последнее состояние «сработал»
    AssemblyConfigurationTable configurations_;
    std::vector<std::string> configurationBase_;  // по столбцу configurations_
    // Положения вхождений верхнего уровня, которые были у исполнения при уходе с него
    // (ключ — обозначение, «» — базовые значения).
    std::map<std::string, std::map<OccurrenceId, Transform>> configurationPlacements_;
    // То же для деталей гибких подсборок (формат v12): положения и фиксация у вхождения.
    std::map<std::string, std::map<OccurrenceId, std::map<OccurrencePath, FlexiblePose>>> configurationFlexPlacements_;
    // Документ правки подсборки: откуда получен.
    std::optional<SubassemblyOrigin> origin_;
    // Внешние подсборки с несохранённой правкой на месте (раздел 17).
    std::map<std::string, std::shared_ptr<const std::string>> pendingSources_;
};

// Положение ↔ TopLoc_Location. Ошибка Unsupported — масштаб или отражение.
struct LoadedAssembly {
    AssemblyDocument document;
    LoadReport report;
    std::uint64_t sourceHash = 0;  // внешняя подсборка: sourceTextHash текста файла
};

TopLoc_Location toLocation(const Transform& t);
kernel::Result<Transform> fromLocation(const TopLoc_Location& location);

// Мировые положения вхождений верхнего уровня в разнесённом виде: шаг s (с 0) выполнен на
// clamp(progress − s, 0, 1) (sequential = false — clamp(progress, 0, 1) у всех шагов); движения
// шагов составляются в порядке шагов (Linear — перенос, Rotate — поворот вокруг оси с переносом
// вдоль неё, Radial — перенос от оси к опорной точке вхождения: центру габаритного ящика собранного
// вхождения). Документ не меняется. Ошибки InvalidInput: поля шага, вхождение не верхнего уровня,
// Radial: вхождение лежит на оси или без геометрии.
kernel::Result<std::map<OccurrenceId, Transform>> explodedPlacements(const AssemblyDocument& document,
                                                                     const ExplodedView& view, double progress);
// Движения вложенных вхождений (шаги ExplodeStep::nested) при том же progress: ключ — полный
// путь, значение — жёсткое движение в мировой СК (движения одного пути из разных шагов
// составляются в порядке шагов). Деталь пути получает motion * положение.
// Ошибка InvalidInput — путь не существует или короче 2.
kernel::Result<std::map<OccurrencePath, Transform>> explodedNestedMotions(const AssemblyDocument& document,
                                                                         const ExplodedView& view, double progress);

// CSV таблицы исполнений сборки — тем же кодом, что у деталей (modeling::configurationTableToCsv,
// configurationTableFromCsv: «;», RFC 4180, CRLF, BOM, десятичная запятая). Заголовок:
// «designation;name;<столбцы>», столбцы — «suppress:<вхождение>», «configuration:<вхождение>»,
// «mate:<сопряжение>» (при чтении также «подавить:», «исполнение:», «сопряжение:»); вхождение и
// сопряжение — по имени, если оно однозначно, иначе «#<ID>». Активное исполнение в CSV не пишется.
// Заголовок столбца, как в CSV: «suppress:A1», «configuration:Вал», «mate:#7».
std::string configurationColumnTitle(const AssemblyDocument& document, const AssemblyConfigurationColumn& column);
std::string configurationTableToCsv(const AssemblyDocument& document, const AssemblyConfigurationTable& table,
                                    char decimal = '.', bool byteOrderMark = true);
// Ошибки ParseError: формат CSV (с номером строки), неизвестный вид столбца (material),
// неизвестное или неоднозначное имя вхождения/сопряжения. Значения проверяет setConfigurationTable.
kernel::Result<AssemblyConfigurationTable> configurationTableFromCsv(const AssemblyDocument& document,
                                                                     std::string_view csv);


// ---- разнос по сопряжениям, линии разноса, анимация (explode.cpp, docs/assembly/EXPLODE.md)

struct AutoExplodeOptions {
    enum class Mode { ByMates, Radial };
    Mode mode = Mode::ByMates;
    double gap = 10.0;        // мм: зазор между соседними деталями после разноса
    double minDistance = 0.0; // мм: наименьший перенос шага
    // Radial: ось (прямая через pivot) и расстояние; при ByMates не используются.
    Vec3 pivot = Vec3::Zero();
    Vec3 axis = Vec3::UnitZ();
    double radialDistance = 50.0;
    std::string name = "Auto";
    // Increase the distances until the parts do not intersect in the exploded state (the pairs that
    // already intersect in the assembled state - threads, interference fits - are not counted).
    bool avoidCollisions = false;
};

// An intersection left by autoExplodedView with avoidCollisions: on the way (progress between 0 and the
// full one) or in the exploded state (`final`), where no distance removes it.
struct ExplodePathCollision {
    OccurrencePath a, b;  // parts
    double progress = 0.0;
    bool final = false;
};

// Разнесённый вид, построенный по сопряжениям: опорное вхождение — первое закреплённое (иначе первое);
// вхождения упорядочены обходом графа сопряжений в ширину от опорного; шаг вхождения переносит его
// и все вхождения, подчинённые ему в обходе, вдоль оси сопряжения с родителем (Concentric и
// Coincident/Distance по осям и цилиндрам — ось; по плоскостям — нормаль; иначе — прямая от центра
// родителя) в сторону от родителя на величину, при которой габаритные ящики вдоль направления
// разведены на gap. Вхождения без сопряжений с графом — радиально от центра опорного.
// Radial: один шаг ExplodeKind::Radial для всех вхождений, кроме лежащих на оси.
// Ошибки InvalidInput: нет неподавленных вхождений верхнего уровня / геометрии.
// `collisions` (may be null) receives what avoidCollisions could not remove; it is not stored in the view.
kernel::Result<ExplodedView> autoExplodedView(const AssemblyDocument& document, const AutoExplodeOptions& options = {},
                                              std::vector<ExplodePathCollision>* collisions = nullptr);

// Линия разноса: путь опорной точки (центр габаритного ящика собранного вхождения) от собранного
// положения до положения при progress, ломаная в мировой СК. Тип линии чертежа — ГОСТ 2.303,
// тонкая штрихпунктирная (kExplodeLineType).
struct ExplodeLine {
    OccurrencePath path;  // вхождение верхнего уровня (длина 1) или вложенное
    std::string pathName;
    std::vector<Vec3> points;  // не меньше двух
};
inline constexpr const char* kExplodeLineType = "dashDotThin";

struct ExplodeLineOptions {
    double extension = 0.0;  // мм: продление прямых траекторий в обе стороны
    int arcSegments = 32;    // сегментов на полный шаг Rotate (≥ 2)
};

// Линии всех вхождений, которые двигают шаги вида (по одной на вхождение). progress как у
// explodedPlacements. Ошибки — как у explodedPlacements и explodedNestedMotions.
kernel::Result<std::vector<ExplodeLine>> explodeLines(const AssemblyDocument& document, const ExplodedView& view,
                                                      double progress, const ExplodeLineOptions& options = {});

// Прогресс вида в момент t секунд анимации (0..duration): с ускорением easing; assemble = true — сборка
// (прогресс убывает от fullProgress до 0). t вне диапазона зажимается.
double explodeProgressAt(const ExplodedView& view, double t, bool assemble);
// Кадры анимации: прогресс на каждом кадре, fps ≥ 1; первый кадр — начало, последний — конец.
std::vector<double> explodeAnimationFrames(const ExplodedView& view, int fps, bool assemble);

// Таблица исполнений сборки в XLSX (один лист; тем же писателем, что таблица параметров детали,
// modeling::configurationTableToXlsx, без внешних библиотек). Столбцы — как в CSV.
kernel::Result<std::string> configurationTableToXlsx(const AssemblyDocument& document, const AssemblyConfigurationTable& table);
kernel::Result<AssemblyConfigurationTable> configurationTableFromXlsx(const AssemblyDocument& document, std::string_view xlsx);

}  // namespace bendcore::assembly_v2
