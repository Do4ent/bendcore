#pragma once

// Документ чертежа (фаза 4 docs/ROADMAP_GENERAL_CAD.md — сквозной результат): ссылка на
// документ детали или сборки (путь + хэш результата), листы ГОСТ 2.301 с основной надписью
// ГОСТ 2.104 (поля — из свойств модели), виды ГОСТ 2.305 (основные, проекционные,
// аксонометрия ГОСТ 2.317, разрезы, выносные элементы), размеры ГОСТ 2.307 с привязкой к
// элементам модели, шероховатость ГОСТ 2.309, технические требования ГОСТ 2.316, позиции
// ГОСТ 2.109 по составу сборки; спецификация ГОСТ 2.106 — отдельный документ.
// Обновление при изменении модели (виды через кэш, переразрешение ссылок, отчёт об устаревших
// и висячих элементах), формат JSON с версией и миграцией, экспорт комплекта PDF/DXF/SVG.
// Документация — docs/drawing/DRAWING_DOCUMENT.md.

#include <algorithm>
#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/drawing_v2/model_dimensions.hpp>
#include <bendcore/drawing_v2/annotations.hpp>
#include <bendcore/drawing_v2/coordinate_table.hpp>
#include <bendcore/drawing_v2/dimensions.hpp>
#include <bendcore/drawing_v2/free_table.hpp>
#include <bendcore/drawing_v2/general_tolerances.hpp>
#include <bendcore/drawing_v2/reference_dimensions.hpp>
#include <bendcore/drawing_v2/specification.hpp>
#include <bendcore/drawing_v2/threads.hpp>
#include <bendcore/drawing_v2/gears.hpp>
#include <bendcore/drawing_v2/group_documents.hpp>
#include <bendcore/drawing_v2/holes.hpp>
#include <bendcore/drawing_v2/sheet_metal_drawing.hpp>
#include <bendcore/drawing_v2/bearings.hpp>
#include <bendcore/drawing_v2/drawing_fasteners.hpp>
#include <bendcore/drawing_v2/drawing_springs.hpp>
#include <bendcore/drawing_v2/balloon_layout.hpp>
#include <bendcore/drawing_v2/title_block.hpp>
#include <bendcore/drawing_v2/underlay.hpp>
#include <bendcore/drawing_v2/view_cache.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>
#include <bendcore/modeling/naming.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/sheet_document.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::drawing_v2::document {

// ---------------------------------------------------------------- модель

enum class ModelKind { Part, Assembly };
const char* toString(ModelKind kind) noexcept;

// Свойства изделия для основной надписи (графы 1, 2, 3, 5 ГОСТ 2.104).
struct ModelProperties {
    std::string designation;
    std::string name;
    std::string material;
    std::optional<double> density;  // кг/м³; без плотности масса детали не определяется
    std::string developer;          // графа 11 «Разраб.» (фамилия), ISO 7200 «Created by»
    std::string organization;       // графа 9, ISO 7200 «Legal owner»
};

// Свойства для основной надписи детали: непустые поля свойств документа детали (doc) поверх
// свойств, записанных в чертеже (link — чертежи до свойств документа и детали без них).
// Графы листа (TitleFields) поверх результата — ручная правка надписи
// (docs/drawing/DRAWING_DOCUMENT.md, «Свойства детали в основной надписи»).
ModelProperties titleProperties(const ModelProperties& link, const std::optional<ModelProperties>& doc);

// Обозначение материала в сечениях (ГОСТ 2.306, табл. 1) по наименованию или id материала:
// материал библиотеки ядра (kernel::builtInMaterials — по id или наименованию) — по категории
// (металлы — металл, пластмассы — неметалл, PMMA — стекло, светопрозрачный материал); иначе —
// по ключевым словам наименования (views::hatchMaterialByName).
views::HatchMaterial hatchMaterialOf(std::string_view material);

// Ссылка документа чертежа на модель.
struct ModelLink {
    ModelKind kind = ModelKind::Part;
    std::string path;          // файл документа детали/сборки (относительно файла чертежа)
    std::string resultHash;    // хэш формы результата модели при последнем обновлении (16 hex)
    std::uint32_t revision = 0;  // число обновлений, при которых модель изменилась
    // Деталь: свойства для основной надписи (у документа детали их нет). Сборка: не
    // используются — берутся из свойств корневого определения документа сборки.
    ModelProperties properties;
    // Не сохраняется: загрузчик снимает все исполнения детали (snapshotPartConfigurations) —
    // DrawingDocument::update(loader) ставит по DrawingSettings::group.
    bool withConfigurations = false;
};

struct ModelSnapshot;

// Сохранённое измерение модели (документ детали — docs/modeling/PART_DOCUMENT.md, документ сборки —
// docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 15) с элементами, найденными в форме снимка: источник
// справочного размера (DrawingDocument::addReferenceDimension).
struct ModelMeasurement {
    std::string id;     // «Measure001»
    std::string label;  // подпись (пусто — id)
    modeling::MeasurementType type = modeling::MeasurementType::Distance;
    double value = 0.0;     // мм, мм² или градусы; у висячего — последнее найденное
    double diameter = 0.0;  // Radius
    std::string unit;
    std::vector<kernel::Point3> points;  // СК формы снимка (деталь — СК детали, сборка — мировая)
    bool dangling = false;  // элемент не найден в модели (reason — почему)
    std::string reason;
    struct Element {
        annotations::RefKind kind = annotations::RefKind::Face;
        std::uint32_t index = 0;  // индекс TopologyIndex формы снимка
    };
    std::vector<Element> elements;  // найденные элементы (не висячее и unresolved пусто)
    // Измерение найдено в модели, но его элемент не сопоставлен с формой снимка (деталь сборки в
    // условном изображении зубчатого венца ГОСТ 2.402 и т. п.).
    std::string unresolved;
};

// Исполнение детали для группового чертежа ГОСТ 2.113 (строка таблицы параметров,
// docs/modeling/PART_DOCUMENT.md, «Таблица параметров»).
struct ConfigurationSnapshot {
    std::string designation;      // как в таблице («-01»)
    std::string fullDesignation;  // modeling::fullDesignation
    std::string name;             // наименование строки (пусто — как у детали)
    std::string material;         // материал исполнения (ячейка материала или материал детали)
    std::optional<double> massKg;
    std::vector<bool> suppressed;  // по ModelSnapshot::configurationFeatures: операция подавлена
    std::shared_ptr<const ModelSnapshot> model;  // снимок детали в этом исполнении
};

// Состояние модели для обновления чертежа.
struct ModelSnapshot {
    ModelKind kind = ModelKind::Part;
    kernel::Shape shape;  // деталь — итоговое тело; сборка — компаунд деталей в мировой СК
    std::shared_ptr<const modeling::NamedShape> named;  // карта имён (индексы = TopologyIndex)
    bool historyNames = false;  // имена из истории операций (деталь) или только сигнатуры (сборка)
    ModelProperties properties;
    // Деталь: свойства документа детали (PartDocument::effectiveProperties, разработчик и
    // организация; материал — наименование материала библиотеки); nullopt — документ их не задаёт.
    std::optional<ModelProperties> documentProperties;
    std::optional<double> massKg;
    std::uint64_t contentHash = 0;  // views::shapeContentHash(shape)
    // Сборка:
    std::shared_ptr<const assembly_v2::AssemblyDocument> assembly;
    // Для каждого ребра формы (индекс TopologyIndex) — определение детали, которой оно
    // принадлежит (по развёртке placedParts).
    std::vector<assembly_v2::DefinitionId> edgeOwner;
    // Для каждой дочерней формы компаунда (TopoDS_Iterator, порядок развёртки) — определение
    // детали (условности разрезов сборок, ГОСТ 2.305, разд. 9).
    std::vector<assembly_v2::DefinitionId> childOwner;
    // Для каждой дочерней формы — определения вхождений её пути от верхнего уровня до детали
    // (последнее = childOwner); для каждого ребра — индекс дочерней формы (UINT32_MAX — нет).
    // Номер позиции ребра — у первого определения цепочки, которое есть в спецификации:
    // подсборка-сборочная единица получает позицию по линиям своих деталей (ГОСТ 2.109).
    std::vector<std::vector<assembly_v2::DefinitionId>> childChain;
    std::vector<std::uint32_t> edgeChild;
    std::vector<std::uint32_t> faceChild;  // для каждой грани — индекс дочерней формы (UINT32_MAX — нет)
    // Зубчатые венцы детали (modeling::gearsOf исходной формы). shape и named — условная форма
    // ГОСТ 2.402 (впадины заполнены до окружности вершин, annotations::conventionalGearModel);
    // масса — по исходной форме с зубьями. Сборка — венцы всех деталей в мировой СК (ось
    // венца перенесена положением вхождения), gearChild — дочерняя форма каждого венца.
    std::vector<modeling::GearInfo> gears;
    // Деталь: сварные швы последнего узла рамы (PartDocument::weldList), в СК детали.
    std::vector<modeling::WeldSeam> welds;
    std::vector<std::size_t> gearChild;
    // Сборка: подшипники качения (annotations::recognizeBearing — по телам качения в геометрии
    // или по наименованию «Подшипник …»), изображаются условно по ГОСТ 2.420.
    std::vector<annotations::BearingInfo> bearings;
    // Assembly: standard fasteners (faces "Fastener:<role>", annotations::recognizeFastener) and compression springs
    // (faces "Spring:End1/End2", annotations::recognizeSpring) in world coordinates; `child` is the child shape of the
    // compound. Drawn in outline by GOST 2.315 / 2.401 when the view asks (ViewDef::fasteners, springs).
    std::vector<annotations::FastenerInfo> fasteners;
    std::vector<annotations::SpringInfo> springs;
    // Fasteners and springs that could not be read (the model lacks the data): shown as they are in the model; update()
    // reports them in UpdateReport::warnings on the views that ask for the outline.
    std::vector<std::string> fastenerWarnings;
    // Сборка в разнесённом виде (AssemblySnapshotOptions): траектории разнесения компонентов в
    // мировой СК (assembly_v2::explodeLines). Рисуются на всех видах (кроме развёртки) тонкой
    // штрихпунктирной линией ГОСТ 2.303; пусто — вид не выбран или линии скрыты.
    std::vector<assembly_v2::ExplodeLine> explodeLines;
    // Групповой чертёж (snapshotPartConfigurations): исполнения по порядку таблицы параметров
    // (первое — базовое; сам снимок — базовое исполнение) и операции столбцов подавления
    // таблицы (id, подпись).
    std::vector<ConfigurationSnapshot> configurations;
    std::vector<std::pair<std::string, std::string>> configurationFeatures;
    // Сохранённые измерения документа детали или сборки (в порядке документа).
    std::vector<ModelMeasurement> measurements;
    // W2-5: dimensions of the sketches, parameters of the operations and variables of a part document that the drawing
    // can place on a view (DrawingDocument::transferModelItems); empty for an assembly.
    std::vector<ModelItem> items;
    // W2-5: operations of a part document (id, type, label) in the order of the tree, for the completeness report and
    // the sources of the elements (NamedShape::record(...).feature names the operation that made an element).
    struct FeatureEntry {
        std::string id, type, label;
        std::string sketch;  // the sketch an operation of a profile is made of (link "sketch"), empty: none
    };
    std::vector<FeatureEntry> features;
    // Листовая деталь: плоский образец итогового тела (modeling::documentFlatPattern: параметры
    // листа из атрибутов граней, неподвижная грань — по настройке или наибольшая плоская) — для
    // вида «Развёртка» (ViewKind::Flat). nullptr — деталь не листовая или развёртка не строится
    // (причина — flatError); у сборки всегда nullptr.
    std::shared_ptr<const modeling::DocumentFlatPattern> flat;
    std::string flatError;
};

// Определение, номер позиции которого ставится на ребре edge: первое определение цепочки
// вхождений (от верхнего уровня), имеющее позицию в spec; nullopt — такого нет (деталь «разборной»
// подсборки, которой нет и в спецификации, или ребро вне развёртки).
std::optional<assembly_v2::DefinitionId> positionOwner(const ModelSnapshot& model, std::uint32_t edge,
                                                       const annotations::Specification& spec);

// Снимок документа детали: итоговая форма с картой имён; масса = объём · плотность.
// Ошибки: InvalidInput — у документа нет тела.
Result<ModelSnapshot> snapshotPart(const modeling::PartDocument& document, const ModelProperties& properties);

// W2-5: sets the value of a model item (ModelSnapshot::items) in the part document and rebuilds it: a variable or the
// variable the expression of the item is exactly -> setVariable; a number in the expression -> the sketch or the
// parameter of the operation; the value is what the drawing shows (a radius shown as a diameter is halved). A formula
// of several variables is refused ("change a variable"). A value the part does not rebuild with is taken back (the
// document is as before; OperationFailed). Errors: InvalidInput - not a number, unknown item, formula.
Status setModelItemValue(modeling::PartDocument& document, const ModelItem& item, const std::string& text);

// Снимок всех исполнений документа детали для группового чертежа ГОСТ 2.113: копия документа
// (сохранение с кэшем и загрузка; сам документ не меняется) перестраивается в каждом исполнении
// таблицы параметров. Результат — снимок базового исполнения (первая строка) с
// ModelSnapshot::configurations. Материал исполнения — ячейка материала (имя и плотность из
// kernel::builtInMaterials()), иначе properties. Деталь без таблицы — обычный снимок без
// исполнений. Ошибки: исполнение не строится («configuration '-01': feature 'Hole' failed»).
Result<ModelSnapshot> snapshotPartConfigurations(const modeling::PartDocument& document,
                                                 const ModelProperties& properties);

// Снимок документа сборки: компаунд деталей (подавленные вхождения не входят), свойства
// корневого определения, масса — по BOM (если известна плотность всех деталей).
Result<ModelSnapshot> snapshotAssembly(std::shared_ptr<const assembly_v2::AssemblyDocument> document);

// Разнесённый вид сборки в чертеже: компоненты стоят в положениях вида explodedView на ходе
// progress (assembly_v2::explodedPlacements и explodedNestedMotions), траектории — в
// ModelSnapshot::explodeLines, если вид показывает линии (ExplodedView::showLines).
struct AssemblySnapshotOptions {
    std::optional<std::uint32_t> explodedView;  // индекс в AssemblyDocument::explodedViews(); nullopt — собранная
    double progress = -1.0;                     // < 0 — полный ход вида (ExplodedView::fullProgress)
};
// Ошибки: InvalidInput — нет вида с таким индексом; ошибки вида (ссылки, радиальный шаг на оси).
Result<ModelSnapshot> snapshotAssembly(std::shared_ptr<const assembly_v2::AssemblyDocument> document,
                                       const AssemblySnapshotOptions& options);

// The exploded view an assembly drawing shows, as kept in the drawing file (format v3).
struct AssemblyExplodeSetting {
    std::string name;                // name of the view in the assembly document
    std::uint32_t index = 0;         // its index when it was chosen (used when the name is not found)
    std::optional<double> progress;  // empty - the full course of the view
};
// Snapshot options of the stored view: found by name (the one at `index` first), then by index. A view
// that no longer exists gives the assembled state and a warning.
AssemblySnapshotOptions assemblyExplodeOptions(const assembly_v2::AssemblyDocument& document,
                                               const std::optional<AssemblyExplodeSetting>& setting, std::vector<std::string>& warnings);

using ModelLoader = std::function<Result<ModelSnapshot>(const ModelLink&)>;

// Загрузка модели по ModelLink::path относительно baseDirectory: деталь — JSON документа
// детали (modeling::partRegistry()), сборка — AssemblyDocument::loadFile.
ModelLoader fileModelLoader(std::string baseDirectory);

std::string hashHex(std::uint64_t hash);

// Условности разрезов сборок (ГОСТ 2.305-2008, разд. 9; ГОСТ 2.109-73): как деталь показывается
// в разрезе.
enum class SectionRule {
    Cut,                    // рассекается
    WholeInLongitudinal,    // при продольном разрезе — нерассечённой (крепёж, валы, оси)
    NeverCut,               // всегда нерассечённой (шарики)
};
// Правило детали: PartProperties::sectionCut (true — Cut, false — WholeInLongitudinal), иначе по
// умолчанию: наименование или имя начинается со слова «Шарик»/«Ball» — NeverCut; стандартное
// изделие (обозначение пустое — так в спецификацию попадают изделия библиотеки крепежа) или
// наименование «Болт», «Винт», «Шпилька», «Гайка», «Шайба», «Штифт», «Шпонка», «Заклёпка», «Вал»,
// «Ось», «Шпиндель» (и англ. bolt, screw, stud, nut, washer, pin, key, rivet, shaft, axle,
// spindle) — WholeInLongitudinal; прочие — Cut.
SectionRule sectionRule(const assembly_v2::PartProperties& properties, const std::string& definitionName);

// Разрез продольный для детали: ось детали (ось цилиндрической грани наибольшей площади) лежит в
// секущей плоскости (|ось · нормаль| ≤ 0,1). Деталь без цилиндров — продольный (true).
bool longitudinalSection(const TopoDS_Shape& part, views::Vec3 sight);

// Части снимка для разреза с направлением взгляда sight: деталь — одна часть; сборка — дочерние
// формы компаунда по childOwner, keepWhole — по sectionRule и longitudinalSection.
views::SectionParts sectionParts(const ModelSnapshot& model, views::Vec3 sight);

// A1b: indices (TopologyIndex of model.shape) of the side faces of the ribs that the operation "Rib" made, found by the names of the
// faces ("<id>:SideA" / "<id>:SideB" for a rib parallel to the sketch plane, "<id>:Wall.E<k>.A" / ".B" for a rib perpendicular to it)
// whose feature is of the type Rib. Empty for a model without names (an assembly, an imported body).
std::vector<std::uint32_t> ribSideFaces(const ModelSnapshot& model);

// Ссылка на элемент модели по индексу TopologyIndex её формы (имя + сигнатура; у сборки — только
// сигнатура). Ошибка InvalidInput — индекс вне формы.
Result<modeling::TopoReference> elementReference(const ModelSnapshot& model, modeling::ElementKind kind,
                                                 std::uint32_t index);

// ---------------------------------------------------------------- листы и виды

struct SheetFormat {
    GostFormat base = GostFormat::A3;
    int multiplier = 1;
    Orientation orientation = Orientation::Landscape;
};

// Графы основной надписи, не связанные с моделью. Пустые designation/name/material/mass
// заполняются из модели; масштаб, «Лист», «Листов» — всегда вычисляются.
struct TitleFields {
    std::string designation;
    std::string name;
    std::string material;
    std::string mass;
    std::string litera;
    std::string organization;
    SignatureRow developer, checker, techControl, normControl, approver;
    // Поля основной надписи ISO 7200 (SheetStyle::Iso7200), которых нет в форме ГОСТ 2.104.
    // Остальные поля ISO берутся из граф ЕСКД: владелец — organization, обозначение — designation,
    // наименование — name, автор — developer.surname, утвердивший — approver.surname.
    std::string documentType;    // пусто — «Чертёж детали» / «Сборочный чертёж» (по языку)
    std::string documentStatus;
    std::string revision;
    std::string issueDate;       // ГГГГ-ММ-ДД (ISO 8601)
    std::string language;        // ISO 639; пусто — «ru»
    std::string department;
};

// Место над изображением под надпись разреза и выносного элемента («А–А», «Б (4:1)»), мм листа:
// ViewDef::position — центр габарита изображения вместе с этим местом.
inline constexpr double kViewLabelRoom = 14.0;

enum class ViewKind {
    Base,         // главный вид: ориентация toward/right
    Projected,    // проекционный вид от parent со стороны side (ГОСТ 2.305, разд. 5)
    Axonometric,  // аксонометрия ГОСТ 2.317 относительно parent
    Section,      // разрез/сечение (ГОСТ 2.305, разд. 6, 7)
    Detail,       // выносной элемент parent (ГОСТ 2.305, разд. 8)
    // Дополнительный вид (ГОСТ 2.305, п. 5.4–5.6; ISO 128-30): направление взгляда −toward,
    // стрелка с буквой на parent, надпись «А» над видом (повернутый — со знаком «повернуто»);
    // вне проекционной связи.
    Auxiliary,
    // Развёртка листовой детали (ГОСТ 2.109; ГОСТ 2.303, табл. 1, п. 9): плоский образец
    // ModelSnapshot::flat с линиями сгиба и выносками номеров гибов; вне проекционной связи,
    // надпись «Развёртка» со знаком «развёрнуто» над видом.
    Flat,
};
const char* toString(ViewKind kind) noexcept;

struct ViewDef {
    std::string id;
    ViewKind kind = ViewKind::Base;
    // Base и Section без side: ориентация (toward — к наблюдателю).
    views::Vec3 toward{0, -1, 0};
    views::Vec3 right{1, 0, 0};
    std::string parent;
    // Projected — обязательно; Section — вид в проекционной связи с parent (ориентация как у
    // проекционного вида), без side — вне связи (ориентация toward/right).
    std::optional<views::SheetSide> side;
    views::Axonometry axonometry = views::Axonometry::Isometric;
    // Section: точка секущей плоскости; направление взгляда — −toward вида разреза.
    views::Vec3 planePoint{0, 0, 0};
    views::SectionKind sectionKind = views::SectionKind::Cut;
    std::string markView;  // Section: вид, на котором обозначается секущая плоскость
    // Section: ступенчатый разрез (ГОСТ 2.305, разд. 6) — ещё точки плоскостей, параллельных
    // первой (planePoint); уступы — посередине между соседними точками вдоль следа на markView.
    std::vector<views::Vec3> stepPoints;
    // Section (A1c, format v9, docs/drawing/SECTIONS_LEVEL2.md): the cutting line as a polyline in the coordinates of markView (mm of
    // the model). Two points - one plane at any angle to the axes of the marking view; three and more - a broken section
    // (views::brokenSectionShape). The orientation of the section comes from the path (toward/right/side/planePoint are not used;
    // the view stands outside the projection relation); it excludes stepPoints. sectionFlip walks the path from the last point
    // to the first, so the sight is the opposite one.
    std::vector<Point2> sectionPath;
    bool sectionFlip = false;
    // Section with sectionKind = Slice (A1d, format v9; docs/drawing/SECTIONS_LEVEL2.md): an overlaid section - the figure is drawn on
    // the marking view at the trace of the plane (the centre of the bounding box of the figure lies at the projection of planePoint
    // onto markView), at the scale of that view, with a thin solid outline and hatching; no letter, no plane mark, no label.
    // Excludes sectionPath, stepPoints, side, position and scale.
    bool sectionOverlay = false;
    // Section with sectionKind = Slice (A1d): the picture is turned counter-clockwise by this angle (degrees) - the roll of the view
    // frame round the sight; the figure keeps its area, the sign "turned" (GOST 2.305, rotation sign) stands beside the label of an
    // extracted section. Excludes sectionPath and side (a turned picture is not in projection relation).
    double sectionRotation = 0.0;
    // Base/Projected (A1e, format v9; docs/drawing/SECTIONS_LEVEL2.md, section 10): half view and half section - the part on one side
    // of the axis of symmetry is shown cut (the quarter of the body in front of the plane through the axis is removed), the other
    // half shows the outside; hidden lines are not drawn, the axis is a thin chain line. Excludes localSections and hidden lines.
    std::optional<views::HalfSection> halfSection;
    // Base/Projected/Axonometric (A1f, format v9; docs/drawing/SECTIONS_LEVEL2.md, section 12): a quarter of the body is cut out, both
    // faces of the wedge are hatched. Excludes localSections and a half section on the same view.
    std::optional<views::Cutaway> cutaway;
    // Base/Projected: местные разрезы (ГОСТ 2.305, разд. 6) — замкнутые области в координатах
    // этого вида (мм модели) и глубина от ближайшей к наблюдателю точки модели.
    // A1f (format v9): also Axonometric (the floor is parallel to the view) and a Section by one plane (a Cut; the depth is counted
    // from the cutting plane); LocalSection::breakStyle chooses the line of the boundary.
    std::vector<views::LocalSection> localSections;
    // Detail: окружность в координатах вида parent (мм модели).
    Point2 detailCenter;
    double detailRadius = 0.0;
    std::string letter;  // Section/Detail/Auxiliary: пусто — по порядку букв ГОСТ 2.316
    // Auxiliary: повернуть вид («вверх» parent — вверх листа, views::auxiliaryViewFrame).
    bool rotated = false;
    // Flat: поворот изображения против часовой стрелки (0, 90, 180, 270), вид со стороны B листа
    // (annotations::FlatOrientation) и линии сгиба с номерами (иначе — только контур).
    int flatRotation = 0;
    bool flatFlip = false;
    bool bendLines = true;
    // Масштаб вида вне проекционной связи (аксонометрия, разрез без side, выносной элемент);
    // пусто — масштаб листа (выносной — ближайший ряда ГОСТ 2.302 не меньше 2× листа), если
    // вид не помещается — наибольший помещающийся.
    std::optional<views::ScaleRatio> scale;
    // Центр габарита вида на листе (мм); для главного вида — центр проекционной группы.
    // Пусто — автоматическая компоновка.
    std::optional<Point2> position;
    bool hidden = true;       // невидимые линии
    bool centerLines = true;  // осевые и центровые
    // Условная резьба модели по ГОСТ 2.311 (annotations::threadImages): виды сбоку и вдоль оси,
    // аксонометрия (эллипс у входа), выносной элемент (отсечение окружностью элемента).
    bool threads = true;
    // Обозначения сварных швов детали по ГОСТ 2.312 (annotations::weldMarks, ModelSnapshot::welds): выноска на
    // каждый шов узлов Weld; виды Base, Projected, Auxiliary.
    bool welds = true;
    // Условное изображение зубчатых венцов модели по ГОСТ 2.402 (annotations::gearImages):
    // виды сбоку и с торца, разрезы через ось (зуб не рассекается).
    bool gears = true;
    // Подшипники качения сборки (ModelSnapshot::bearings) в разрезе через ось — условно по
    // ГОСТ 2.420: контур сечения без штриховки с диагоналями или символом тела качения.
    bool bearings = true;
    annotations::BearingSymbol bearingSymbol = annotations::BearingSymbol::Diagonals;
    // Outline images of the standard fasteners of an assembly (GOST 2.315: bolts, screws, nuts, washers, pins; ModelSnapshot::
    // fasteners) and of compression springs (GOST 2.401; ModelSnapshot::springs) in place of their model lines; views Base,
    // Projected, Auxiliary and axial sections. Off by default: drawings of older files do not change (format v6).
    bool fasteners = false;
    bool springs = false;
    // Automatic centre marks and axes that are not drawn (the command "hide centre line"; GOST 2.305 allows to leave out
    // the centre lines that add nothing): the faces and edges of the model that made them. Applied after the automatic
    // search; a reference that no longer resolves is reported as dangling and keeps its place in the list (v7).
    std::vector<modeling::TopoReference> centerSuppressed;
    // Позиции ГОСТ 2.109 по составу сборки на этом виде: составная часть получает одну позицию на
    // листе — на первом таком виде, где она видна (линиями или фигурой сечения), а скрытая — на
    // ближайшем виде листа с разрезом, где видна. Полки — annotations::arrangeBalloons по линии
    // balloonLine.
    bool autoBalloons = false;
    annotations::BalloonLine balloonLine = annotations::BalloonLine::Auto;
    // Полки автоматических позиций этого вида, перенесённые мышью: определение → начало полки
    // (мм листа). Такая позиция не разносится на линию полок, точка выноски — ближайшая к полке
    // точка изображения части; DrawingDocument::arrangeBalloons очищает список.
    std::map<assembly_v2::DefinitionId, Point2> balloonShelves;
    views::HlrMethod method = views::HlrMethod::Exact;
    bool autoMethod = false;  // выбор алгоритма HLR по геометрии (views::chooseHlrMethod)
    // Обозначение материала в сечениях вида (ГОСТ 2.306, табл. 1) вручную для всех фигур сечения;
    // пусто — по материалу детали (hatchMaterialOf: свойства документа детали, графа «Материал»
    // листа; у сборки — материал каждой детали).
    std::optional<views::HatchMaterial> hatchMaterial;
    // v9: a figure of a section whose width on the sheet is below this threshold (mm) is filled instead of hatched; empty - off.
    std::optional<double> blackenBelow;
    // v9 (A1b): in a longitudinal section the figure of a rib or a thin wall is not hatched (views::splitRibRegions; GOST 2.305,
    // docs/drawing/SECTIONS_LEVEL2.md). `ribsUnhatched` finds the side faces of the operation "Rib" by their names in the model;
    // `ribFaces` are side faces of thin walls chosen by hand (an API only: the faces are not picked with the mouse in this step)
    // and count whether or not the flag is set. Default off: the drawings of older files do not change. Section views only.
    bool ribsUnhatched = false;
    std::vector<modeling::TopoReference> ribFaces;
    // Index into DrawingDocument::models(): the model this view shows (format v4; always 0 while
    // a document holds a single model).
    std::size_t model = 0;
    // W2-3 (format v12, kFmtBrokenViews; docs/drawing/VIEWS.md, "Breaks" and "Cropped view"). Breaks cut strips out of the picture
    // of a base, projected or section view (one plane); the crop contour (a simple polygon, view coordinates, mm of the model)
    // leaves only the part inside it. Both are applied to the finished picture: values of dimensions stay those of the model.
    std::vector<views::ViewBreak> breaks;
    std::vector<Point2> crop;
};

// Размер на виде. Ссылки — ModelRef::persistent (имя + сигнатура); индекс вычисляется при
// обновлении (annotations::rebindRef).
// Размеры цепочкой и от общей базы (ГОСТ 2.307-2011): размеры группы на одной размерной линии
// (цепочка) или с шагом groupSpacing от контура, меньшие ближе (от базы).
// Ordinate (v5): координатные размеры от общего начала (ISO 129-1, разд. 7); точки группы —
// def.offsetFrom (первая — начало), пересортировки при обновлении нет.
enum class DimensionGroupMode { Chain, Baseline, Ordinate };

const char* toString(DimensionGroupMode mode) noexcept;

struct DimensionItem {
    std::string id;
    std::string view;
    annotations::DimensionDef def;
    std::optional<double> lastValue;  // значение при предыдущем обновлении (сохраняется в файле)
    // Групповой чертёж ГОСТ 2.113: буква размера, различающегося у исполнений (пусто — по
    // порядку, annotations::groupDimensionLetter). У размера, одинакового во всех исполнениях,
    // не используется.
    std::string groupLetter;
    // Группа размеров (пусто — одиночный размер). Точки группы — def.offsetFrom (общий у всех
    // размеров группы; у группы от базы первая — база). При каждом обновлении группа
    // перестраивается по модели: цепочка — точки сортируются вдоль оси и размеры соседних пар
    // получают свои точки заново (после изменения модели звенья не перекрываются), от базы —
    // линии группы (|offset|) раздаются размерам по длине: меньший — ближе к контуру. Шаг
    // groupSpacing задаётся при создании (baselineDimensions); автокомпоновка (arrangeDimensions)
    // ставит размеры группы по рядам и сохраняет группу (цепочка — на самом дальнем из рядов звеньев).
    std::string group;
    DimensionGroupMode groupMode = DimensionGroupMode::Chain;
    double groupSpacing = 7.0;  // от базы: между параллельными размерными линиями, мм (≥ 7)
    // Справочный размер из сохранённого измерения модели (addReferenceDimension): ID измерения
    // в документе детали или сборки (пусто — размер задан в чертеже).
    std::string measurement;
    // W2-5: element of the model the dimension was made from (DrawingDocument::transferModelItems, autoDimension); empty
    // kind: the dimension was set on the sheet. The drawing does not change the model through the dimension unless
    // the user asks (setModelItemValue).
    struct Source {
        std::string kind;    // "sketchDimension" | "featureParameter" | "variable"
        std::string nodeId;
        std::string key;
        bool empty() const { return kind.empty(); }
    };
    Source source;
};

// Знак шероховатости на линии вида — изображении ребра модели (ГОСТ 2.309).
struct RoughnessItem {
    std::string id;
    std::string view;
    modeling::TopoReference edge;
    double at = 0.5;  // положение вершины знака вдоль линии, 0…1
    annotations::RoughnessSpec spec;
};

// Допуск формы или расположения ГОСТ 2.308 на линии вида — изображении ребра модели: рамка
// снаружи вида, соединительная линия со стрелкой на линии поверхности в доле at её длины.
struct ToleranceItem {
    std::string id;
    std::string view;
    modeling::TopoReference edge;
    double at = 0.5;
    annotations::FeatureControlFrame frame;
};

// Обозначение базы ГОСТ 2.308 на линии вида: зачернённый треугольник на линии поверхности
// (снаружи вида) в доле at её длины, рамка с буквой.
struct DatumItem {
    std::string id;
    std::string view;
    modeling::TopoReference edge;
    double at = 0.5;
    std::string letter;
};

// Номер позиции ГОСТ 2.109, поставленный вручную на изображение составной части сборки: точка
// выноски — на видимой линии ребра edge (середина самого длинного прямого участка, середина
// дуги), полка — в точке at листа (пусто — на 12 мм правее и 8 мм выше точки выноски). Номер —
// позиция определения детали, которой принадлежит ребро, по спецификации (при каждом
// обновлении). Автоматические позиции вида (ViewDef::autoBalloons) не ставятся для
// определений, у которых на листе есть ручная позиция.
struct BalloonItem {
    std::string id;
    std::string view;
    modeling::TopoReference edge;
    std::optional<Point2> at;
    // Полка ставится разнесением вместе с автоматическими позициями вида (arrangeBalloons,
    // DrawingDocument::arrangeBalloons); at при этом не используется.
    bool arranged = false;
};

// Размер резьбы с обозначением (ГОСТ 2.311, п. 5) на виде: ссылка — грань резьбы (стенка
// резьбового отверстия, ThreadInfo::name); надпись — threadDesignationText с полем допуска.
struct ThreadNoteItem {
    std::string id;
    std::string view;
    modeling::TopoReference face;
    annotations::ThreadDimensionDef def;
};

// Таблица гибов развёртки (ГОСТ 2.109): строка на линию сгиба вида view (ViewKind::Flat) в правом
// верхнем углу листа под таблицами венца и отверстий выше. Строки перестраиваются при каждом
// обновлении по ModelSnapshot::flat.
struct BendTableDef {
    std::string view;
};

// Таблица координат (v5): точки — отверстия или другие точки вида; def.origin — начало отсчёта.
struct CoordinateTableItem {
    std::string id;
    std::string view;
    annotations::CoordinateTableDef def;
};

// Упрощённое обозначение отверстий (v5, ГОСТ 2.318): одна надпись на группу одинаковых отверстий вида.
// face — грань входа (пусто — все грани, обращённые к наблюдателю), как у таблицы отверстий.
struct HoleNotesItem {
    std::string id;
    std::string view;
    std::optional<modeling::TopoReference> face;
    std::string threadTolerance = "6H";
    int decimals = 2;
};

// Manual centre line of a view (v8, GOST 2.303 table 1; GOST 2.305). The geometry is drawn like the automatic centre lines
// (renderCenterLines), so the line type and the overshoot do not differ.
enum class CenterKind {
    Mark,        // centre mark of a circle or arc edge (of any sweep) or of a cylinder face seen along its axis: refs[0]
    AxisEdges,   // axis between two straight edges: the middle line of parallel edges, the bisector of meeting ones: refs[0..1] (edges)
    AxisPoints,  // axis through two model points: refs[0..1]
    PitchCircle, // circle of centres through three or more centres: refs[0..], the centres of circles or arcs
    Free,        // axis between two free points in view coordinates (not associative): `free`
};
const char* toString(CenterKind kind) noexcept;

struct CenterItem {
    std::string id;
    std::string view;
    CenterKind kind = CenterKind::Mark;
    std::vector<annotations::Anchor> refs;
    std::vector<Point2> free;  // Free: two points, mm of the model in the view plane
    // Mark: radius of the cross (mm of the model; empty - the radius of the circle). Axes: half of the width that decides
    // between the dash-dot and the solid line (empty - half of the length for points, half of the distance for edges).
    std::optional<double> radiusOverride;
    std::string layer;  // empty - the layer of the automatic centre lines
};

// Hatching of a closed area of a view (v8, GOST 2.306): the region of a seed point or a free contour.
struct AreaHatchSeed {
    annotations::Anchor anchor;  // a point of the model that carries the seed
    Point2 offset;               // the seed = the anchor point + offset, mm of the model in the view plane
};
struct AreaHatchItem {
    std::string id;
    std::string view;
    std::optional<AreaHatchSeed> seed;  // the closed area of the view edges that contains the point
    std::vector<Point2> loop;           // or a free polygon (mm of the model in the view plane); exactly one of the two
    double angleDeg = 45.0;
    std::optional<double> spacing;  // mm of the sheet, 1...10; empty - by the area (gostHatchSpacing)
    std::optional<views::HatchMaterial> material;  // empty - metal
    std::optional<double> shift;  // v9: mm of the sheet along the normal of the hatching lines; empty - 0
    std::string layer;  // empty - the hatching layer HATCH
};

// v9 (A1a): manual hatching of the figure of a section (docs/drawing/SECTIONS_LEVEL2.md). The target is the whole
// view, the region of a seed point or the regions of one part (SectionView::regionOwner); the parameters that are
// empty keep the automatic ones (angle and pitch by GOST 2.306, material of the part). Later items win.
enum class SectionHatchTarget { View, Seed, Part };
struct SectionHatchItem {
    std::string id;
    std::string view;  // a view of kind Section
    SectionHatchTarget target = SectionHatchTarget::View;
    std::optional<AreaHatchSeed> seed;  // Seed: a point of the model + offset in the view plane
    int part = 0;                       // Part: regionOwner of the regions
    std::optional<double> angleDeg;
    std::optional<double> spacing;  // mm of the sheet, 1...10
    std::optional<double> shift;    // mm of the sheet along the normal of the lines
    std::optional<views::HatchMaterial> material;
    bool hatched = true;  // false: the region is not hatched (the outline stays)
    std::string layer;    // empty - the hatching layer
};

// Free geometry of the sheet (W2-2, docs/drawing/SHEET_GEOMETRY.md): a line, a circle, an arc or a contour drawn by the designer.
// Line types are the ones of GOST 2.303 that are a stamp on a path (no wavy, zigzag or open line).
enum class SheetShapeKind {
    Line,      // 2 points
    Circle,    // 2 points: the centre and a point of the circle
    Arc,       // 3 points: the centre, the start and a point on the ray of the end; counter-clockwise from the start to the ray
    Polyline,  // 2 points or more (3 or more when closed)
};
const char* toString(SheetShapeKind kind) noexcept;

// A point of a shape: free (`at` only) or bound to the model (`anchor`; `at` is then the offset in mm of the model in the view plane).
struct ShapePoint {
    std::optional<annotations::Anchor> anchor;
    Point2 at;
};

struct SheetShapeItem {
    std::string id;
    // Empty: the shape is fixed on the sheet and the points are in mm of the sheet. Otherwise a view: the points are in mm of the model
    // in the view plane (like CenterItem::free) and the shape follows the scale and the place of the view.
    std::string view;
    SheetShapeKind kind = SheetShapeKind::Line;
    std::vector<ShapePoint> points;
    bool closed = false;  // Polyline only
    LineType lineType = LineType::SolidThin;
    std::string layer;  // empty - the layer GEOMETRY
};

// Free table of the sheet (format kFmtFreeTables, docs/drawing/SHEET_TABLES.md): arbitrary content, not bound to a view.
struct FreeTableItem {
    std::string id;
    annotations::FreeTableDef def;
};

struct SheetDef {
    std::string id;
    SheetFormat format;
    std::optional<views::ScaleRatio> scale;  // масштаб листа; пусто — наибольший помещающийся
    TitleFields title;
    std::vector<ViewDef> views;
    std::vector<DimensionItem> dimensions;
    std::vector<RoughnessItem> roughness;
    std::vector<ToleranceItem> tolerances;
    std::vector<DatumItem> datums;
    std::vector<BalloonItem> balloons;  // ручные позиции (сборка)
    std::vector<ThreadNoteItem> threadNotes;  // размеры резьбы
    // Таблица гибов развёртки (вид Flat) и таблицы отверстий (docs/drawing/SHEET_METAL_VIEWS.md).
    std::optional<BendTableDef> bendTable;
    std::vector<annotations::HoleTableDef> holeTables;
    // v5: таблицы координат точек модели от начала отсчёта (ISO 129-1, разд. 7) и упрощённые обозначения
    // одинаковых отверстий «N отв. ⌀d» (ГОСТ 2.318) на виде.
    std::vector<CoordinateTableItem> coordinateTables;
    std::vector<HoleNotesItem> holeNotes;
    // v8: manual centre lines and the hatching of an area of a view.
    std::vector<CenterItem> centerItems;
    std::vector<AreaHatchItem> areaHatches;
    // v9: manual hatching of the figures of sections.
    std::vector<SectionHatchItem> sectionHatches;
    // v10 (kFmtSheetShapes): free geometry of the sheet.
    std::vector<SheetShapeItem> sheetShapes;
    // v11 (kFmtFreeTables): free tables.
    std::vector<FreeTableItem> freeTables;
    // v5: общие допуски (ГОСТ 30893.1/.2): строка выводится в технических требованиях листа после
    // пунктов technicalRequirements; пусто — без строки.
    std::optional<annotations::GeneralTolerances> generalTolerances;
    // Таблица параметров зубчатого венца ГОСТ 2.403 в правом верхнем углу (деталь с венцом).
    std::optional<annotations::GearTableDef> gearTable;
    std::optional<annotations::RoughnessSpec> roughnessRemainder;  // знак в правом верхнем углу
    std::vector<std::string> technicalRequirements;
    // W2-5: operations that need no dimension on this sheet (the completeness report does not list them).
    std::vector<std::string> completenessIgnored;
    bool partsList = false;  // перечень составных частей ISO 7573 над основной надписью (сборка)
    // Подложки из DXF (underlay.hpp): тонкие линии на слое UNDERLAY под видами листа.
    std::vector<UnderlayItem> underlays;
};

// Групповой рабочий чертёж детали ГОСТ 2.113 (способ с таблицей исполнений): изображение
// базового исполнения, размеры, различающиеся у исполнений, — буквами, таблица исполнений над
// основной надписью первого листа. docs/drawing/DRAWING_DOCUMENT.md, «Групповой чертёж».
struct GroupDrawingSettings {
    bool enabled = false;
    bool mass = true;       // графа «Масса, кг» (если масса известна у всех исполнений)
    bool material = false;  // графа «Материал»
    // Заголовки граф таблицы по ключу графы (GroupColumn::key); нет ключа или пусто — по умолчанию.
    std::map<std::string, std::string> headers;
};

// Оформление листа: ЕСКД (рамка ГОСТ 2.301/2.104, основная надпись форм 1 и 2а) или ISO (рамка
// ISO 5457, основная надпись ISO 7200 со знаком метода проекций ISO 5456-2).
enum class SheetStyle { Eskd, Iso7200 };
const char* toString(SheetStyle style) noexcept;  // "eskd", "iso7200"
// Обозначение справочных размеров по оформлению листа: ЕСКД — «*», ISO — скобки.
annotations::ReferenceMark referenceMarkOf(SheetStyle style) noexcept;

struct ZoneSettings {
    bool enabled = false;
    double fieldLength = kZoneFieldLength;  // длина поля зоны, мм (25…75)
};

struct DrawingSettings {
    double lineThickness = 0.5;  // s, ГОСТ 2.303
    // Метод проекций (ГОСТ 2.305 — первый угол; ISO 128-30: E — первый, A — третий). Менять —
    // DrawingDocument::setProjectionMethod: проекционные виды переходят на противоположную
    // сторону родителя и сохраняют своё содержание (вид сверху остаётся видом сверху).
    views::ProjectionMethod projection = views::ProjectionMethod::FirstAngle;
    SheetStyle sheetStyle = SheetStyle::Eskd;
    double viewGap = 30.0;   // зазор между видами в проекционной связи, мм листа (место размеров)
    double margin = 15.0;    // отступ области видов от рамки, мм
    views::ScaleRatio maxScale{5, 1};  // наибольший масштаб при автоматическом выборе
    bool reducedAxonometry = true;     // приведённые коэффициенты ГОСТ 2.317 (1 по осям)
    // Шрифт текстов листа: однолинейный тип Б ГОСТ 2.304 (линиями во всех форматах экспорта,
    // метрики — для основной надписи, размеров и полок) или TrueType (DejaVu Sans и др.).
    TextFont textFont = TextFont::Gost2304;
    GroupDrawingSettings group;
    // Разметка зон на полях листа (ГОСТ 2.104; ISO 5457, п. 3.5) и графа «Зона» спецификации
    // ГОСТ 2.106 (DrawingDocument::positionZones). ЕСКД — русские буквы, полоса 5 мм у края листа,
    // деление от осей рамки; ISO — латинские буквы, полоса 10 мм, деление от меток центрирования.
    ZoneSettings zones;
    // Масса деталей в графе «Примечание» спецификации сборки (SpecificationSettings::massInNote
    // документа спецификации сеанса берётся отсюда — настройка хранится в файле чертежа).
    bool specificationMassInNote = false;
    // Assembly drawing drawn exploded (v3); empty - the assembled state.
    std::optional<AssemblyExplodeSetting> assemblyExplode;
};

// ---------------------------------------------------------------- результат обновления

struct ComputedView {
    ViewDef def;  // определение (родитель, плоскость, окружность выносного элемента)
    std::string id;
    ViewKind kind = ViewKind::Base;
    views::SheetView sheetView;  // рёбра вида, масштаб, привязка на листе
    std::shared_ptr<const views::SectionView> section;  // для Section
    views::ScaleRatio scale;
    std::string label;  // «А–А», «Б (4:1)»; пусто — без надписи
    std::string letter;
    views::CenterGeometry centers;
    // A1e: the axis of a half section as a segment in the coordinates of the view (the boundary of the two halves), drawn as a thin
    // chain line; the automatic axis that lies on it is dropped from `centers`.
    std::optional<std::pair<Point2, Point2>> halfSectionAxis;
    std::vector<annotations::ThreadImage> threads;  // резьбы ГОСТ 2.311 на виде
    std::vector<modeling::WeldSeam> welds;          // швы на виде: выноски строятся при выводе (проекция точки шва)
    std::vector<annotations::GearImage> gears;      // зубчатые венцы ГОСТ 2.402 на виде
    std::vector<annotations::GearMesh> gearMeshes;  // зацепления на виде (сборка)
    std::vector<annotations::BearingImage> bearings;  // подшипники ГОСТ 2.420 в разрезе
    std::vector<annotations::FastenerImage> fasteners;  // outline images of fasteners (GOST 2.315)
    std::vector<annotations::SpringImage> springs;      // compression springs (GOST 2.401)
    // Траектории разнесения (ModelSnapshot::explodeLines) в координатах вида, ГОСТ 2.303 (тонкая штрихпунктирная).
    std::vector<std::vector<Point2>> explodeLines;
    std::vector<annotations::FlatBendLine> bendLines;  // Flat: линии сгиба в координатах вида
    // Обозначение материала фигур сечения по номеру детали области (SectionView::regionOwner;
    // деталь — один элемент). Нет элемента — металл.
    std::vector<views::HatchMaterial> ownerMaterials;
    // v9: manual hatching of the regions of `section` (by SheetDef::sectionHatches, parallel to section->regions; empty - none).
    std::vector<views::RegionHatchOverride> hatchOverrides;
    // Auxiliary: поворот относительно ориентации по стрелке (0 — не повернут) и стрелка на parent.
    double rotationDeg = 0.0;
    std::optional<views::ViewArrowGeometry> arrow;
    bool fromCache = false;
    // v9 (A1b): area of the hatched figure of `section`, mm2 of the model: without the ribs and thin walls left unhatched and
    // without the regions that a SectionHatchItem leaves unhatched (hatchOverrides). 0 when the view is not a section.
    double hatchedAreaMm2() const;
};

// A part of a table placed in a column of the sheet (computed by update). Column 0 is at the right edge of the
// frame, the next ones to the left of it. offset: height used in the column above the part, mm; the top of the part is
// frame.y1 - offset. column -1: a free table placed at a point of the sheet. rows: indexes in the rows of the table
// (FreeTableDef::cells; TableSpec::rows for the other tables).
struct TablePart {
    int column = 0;
    int firstRow = 0;
    int lastRow = -1;
    double offset = 0.0;
    double height = 0.0;
    std::string caption;
    Point2 topLeft{0.0, 0.0};  // top left corner of the part with its caption, mm of the sheet
};

struct ComputedFreeTable {
    std::string id;
    annotations::FreeTableDef def;  // with the properties substituted
    annotations::FreeTableLayout layout;
    std::vector<TablePart> parts;
    bool carried = false;  // continued from an earlier sheet
};

struct ComputedSheet {
    std::string id;
    Sheet sheet;
    views::ScaleRatio scale;
    int index = 1;  // номер листа
    int count = 1;  // листов в чертеже
    TitleBlockData title;
    Iso7200Data isoTitle;  // основная надпись ISO 7200 (DrawingSettings::sheetStyle == Iso7200)
    std::optional<ZoneGrid> zones;  // сетка зон (DrawingSettings::zones.enabled)
    std::vector<ComputedView> views;
    std::vector<annotations::DimensionResult> dimensions;  // по SheetDef::dimensions
    std::vector<std::optional<annotations::SymbolGeometry>> roughness;  // nullopt — висячий
    std::vector<std::optional<annotations::SymbolGeometry>> tolerances;  // по SheetDef::tolerances
    std::vector<std::optional<annotations::SymbolGeometry>> datums;      // по SheetDef::datums
    std::vector<annotations::Balloon> balloons;  // автоматические позиции видов
    std::vector<std::string> balloonViews;       // вид каждой автоматической позиции (по balloons)
    // По balloons: полка перенесена мышью (ViewDef::balloonShelves), не стоит на линии полок.
    std::vector<bool> balloonMoved;
    // По SheetDef::balloons: номер, точка выноски и полка; nullopt — висячая позиция (ребро не
    // найдено или не видно, у его детали нет позиции в спецификации).
    std::vector<std::optional<annotations::Balloon>> manualBalloons;
    // По SheetDef::threadNotes; Dangling — грань не найдена, не резьба или резьба не на виде.
    std::vector<annotations::DimensionResult> threadNotes;
    std::optional<annotations::Specification> specification;  // для перечня ISO 7573
    std::vector<annotations::GearTableRow> gearTable;  // строки таблицы ГОСТ 2.403 (SheetDef::gearTable)
    std::optional<annotations::TableSpec> bendTable;   // таблица гибов (SheetDef::bendTable)
    // По SheetDef::holeTables: nullopt — таблица не построена (грань не найдена или отверстий нет,
    // причина — в UpdateReport::dangling).
    std::vector<std::optional<annotations::HoleTable>> holeTables;
    // По SheetDef::coordinateTables / holeNotes: nullopt — не построено (причина — в UpdateReport::dangling).
    std::vector<std::optional<annotations::CoordinateTable>> coordinateTables;
    std::vector<std::optional<annotations::HoleRecognition>> holeNotes;
    // By SheetDef::centerItems: the geometry in view coordinates; nullopt - dangling (the reason is in UpdateReport::dangling).
    std::vector<std::optional<views::CenterGeometry>> centerItems;
    // By SheetDef::areaHatches: the contours (view coordinates, even-odd), the area and the pitch used; nullopt - dangling.
    struct AreaHatchResult {
        std::vector<std::vector<Point2>> loops;
        double areaMm2 = 0.0;    // mm2 of the model in the view plane
        double spacingMm = 0.0;  // the hatching pitch on the sheet, mm
    };
    std::vector<std::optional<AreaHatchResult>> areaHatches;
    // By SheetDef::sectionHatches: the indices of the regions of the section the item applies to (SectionView::regions); nullopt - dangling.
    struct SectionHatchResult {
        std::vector<std::size_t> regions;
    };
    std::vector<std::optional<SectionHatchResult>> sectionHatches;
    // By SheetDef::sheetShapes: the points on the sheet (mm); nullopt - dangling (the reason is in UpdateReport::dangling).
    std::vector<std::optional<std::vector<Point2>>> sheetShapes;
    // Tables of the top right corner. tableColumnWidths: widths of the columns of the tables, from the right edge.
    // tableFlows: the other tables ("bend", "hole:<i>", "coordinate:<i>") that did not fit and were split into columns.
    std::vector<double> tableColumnWidths;
    std::map<std::string, std::vector<TablePart>> tableFlows;
    std::vector<ComputedFreeTable> freeTables;     // the tables of SheetDef::freeTables, in their order
    std::vector<ComputedFreeTable> carriedTables;  // rows transferred from earlier sheets
    double carriedTableHeight = 0.0;               // height of the carried parts in column 0, gaps included
};

// Графа таблицы исполнений. Ключи: «designation» — обозначение исполнения; «dim:<лист>/<размер>»
// — буквенный размер; «suppress:<операция>» — элемент, подавленный хотя бы в одном исполнении
// («есть»/«нет»); «mass» — масса, кг; «material» — материал.
struct GroupColumn {
    std::string key;
    std::string header;         // действующий заголовок
    std::string defaultHeader;  // заголовок по умолчанию
};

// Буквенный размер группового чертежа: значения по исполнениям (nullopt — размера нет в
// исполнении: элемент подавлен, ссылка не разрешилась).
struct GroupDimension {
    std::string sheet;
    std::string id;
    std::string letter;
    std::vector<std::optional<double>> values;
    std::vector<std::string> texts;  // ячейки таблицы («80», «–»)
};

// Результат группового чертежа (последнее обновление с DrawingSettings::group.enabled).
struct GroupDrawingResult {
    std::vector<std::string> designations;  // полные обозначения исполнений
    std::vector<GroupColumn> columns;
    annotations::GroupTable table;           // заголовки — действующие
    std::vector<GroupDimension> dimensions;  // только буквенные (различающиеся) размеры
    std::string baseDesignation;             // обозначение базового исполнения (основная надпись)
};

struct DimensionReport {
    std::string sheet;
    std::string id;
    annotations::DimensionState state = annotations::DimensionState::Dangling;
    std::optional<double> oldValue;
    double newValue = 0.0;
    bool changed = false;  // значение отличается от предыдущего (> 1e-9)
    modeling::ResolveMethod method = modeling::ResolveMethod::Broken;  // худший способ разрешения ссылок
    std::string reason;
};

struct BalloonReport {
    std::string sheet;
    std::string view;
    std::vector<std::pair<int, assembly_v2::DefinitionId>> placed;  // номер позиции → определение
    std::vector<assembly_v2::DefinitionId> withoutBalloon;  // составные части, не видимые ни на одном виде листа
    // Составные части, скрытые на этом виде, позиции которых поставлены на другом виде листа
    // (ближайшем разрезе): определение → вид.
    std::vector<std::pair<assembly_v2::DefinitionId, std::string>> movedTo;
    annotations::BalloonLine line = annotations::BalloonLine::Right;  // линия полок (большинства позиций)
    std::size_t lineCount = 1;  // линий полок вида (стороны вида — при разбиении)
    bool ordered = true;        // номера на полках по порядку
    std::vector<int> outOfOrder;  // номера не на своём месте (порядок уступил непересечению)
    std::size_t crossings = 0;  // пересечения линий-выносок (0 — разнесено)
    // Полок, задевающих размеры листа (линии и надписи): 0 — линия полок обошла размеры.
    std::size_t shelfHits = 0;
};

struct UpdateReport {
    bool modelChanged = false;
    std::string previousHash;
    std::string currentHash;
    std::uint32_t revision = 0;
    std::size_t viewsComputed = 0;   // HLR/разрезы, рассчитанные заново
    std::size_t viewsFromCache = 0;  // взятые из кэша
    std::vector<DimensionReport> dimensions;
    std::vector<std::string> stale;     // «S1/L: 60 → 80» — размеры с изменившимся значением
    std::vector<std::string> dangling;  // «S1/D: причина» — размеры и знаки без элемента модели
    std::vector<BalloonReport> balloons;
    std::vector<std::string> warnings;
    // Free tables with overflow "sheets" whose rows did not fit: the number of sheets to add (0: none).
    int tableSheetsNeeded = 0;
};

// Проверка без обновления: изменилась ли модель с последнего обновления.
struct StalenessReport {
    bool modelChanged = false;
    std::string storedHash;
    std::string currentHash;
    std::vector<std::string> staleViews;  // «S1/F» — виды, рассчитанные по прежней модели
    std::vector<std::string> dimensions;  // размеры, которые будут пересчитаны
};

// ---------------------------------------------------------------- документ

// Working state of DrawingDocument::update (document/document_internal.hpp): the model-wide part and
// the part of the sheet being computed. Private phases below share them.
struct UpdateCtx;
struct TitleValues;
struct SheetCtx;

class DrawingDocument {
public:
    // Версия 2: модель — объект {kind, path, resultHash, revision, properties}, формат листа —
    // объект; версия 1 (миграция при чтении): модель — строка пути + "modelKind", формат —
    // строка «A3L»/«A4P», ссылки размеров — только имена.
    // v3 - settings.assemblyExplode: the exploded view of an assembly drawing.
    // v4 - models[]: the list of linked models (exactly one entry is accepted); the writer also keeps "model"
    // (= models[0]) for older readers; ViewDef::model is an index into the list.
    // v5 - dimension level 2: types chamfer, arcLength, circleDistance, ordinate, taper, slope and the fields
    // half, circleMode, arrows, textPlacement, ordinateY, notation (written only when set); sheet items
    // coordinateTables, holeNotes, generalTolerances; dimension group mode "ordinate".
    // v6 - ViewDef::fasteners, springs: outline images of the fasteners and compression springs of an assembly (GOST 2.315, 2.401).
    // v7 (kFmtModelItems) - DimensionItem::source (the element of the model a dimension was made from) and
    // SheetDef::completenessIgnored; files without them read as before.
    static constexpr int kFmtModelItems = 7;

    // v8 - manual centre lines (SheetDef::centerItems), the hatching of an area of a view (SheetDef::areaHatches) and
    // ViewDef::centerSuppressed. The number is the constant kFmtManualCenters (serialization_common.hpp).
    // v9 (kFmtSectionsStage) - the sections of level 2 (docs/drawing/SECTIONS_LEVEL2.md): SectionHatchItem (sheet key
    // "sectionHatches"), the shift of the hatching (AreaHatchItem::shift), the materials stone, ceramic and soil,
    // ViewDef::blackenBelow; later steps of the stage add their keys under the same number. One number for the whole stage;
    // a merge takes the maximum.
    static constexpr int kFmtSectionsStage = 9;
    // W2-2 - free geometry of the sheet (SheetDef::sheetShapes, docs/drawing/SHEET_GEOMETRY.md). A merge takes the next free number.
    static constexpr int kFmtSheetShapes = 10;
    // W2-6 - free tables (SheetDef::freeTables, docs/drawing/SHEET_TABLES.md). A merge takes the next free number.
    static constexpr int kFmtFreeTables = 11;
    // W2-3 - broken and cropped views (ViewDef::breaks, crop). A merge takes the next free number.
    static constexpr int kFmtBrokenViews = 12;
    static constexpr int kFormatVersion = std::max({kFmtSectionsStage, kFmtSheetShapes, kFmtFreeTables, kFmtBrokenViews});

    // The main model, models()[0].
    ModelLink& model() { return models_.front(); }
    const ModelLink& model() const { return models_.front(); }
    // All linked models; validate() accepts exactly one entry (the format already stores a list).
    std::vector<ModelLink>& models() { return models_; }
    const std::vector<ModelLink>& models() const { return models_; }
    DrawingSettings& settings() { return settings_; }
    const DrawingSettings& settings() const { return settings_; }
    std::vector<SheetDef>& sheets() { return sheets_; }
    const std::vector<SheetDef>& sheets() const { return sheets_; }
    SheetDef* findSheet(const std::string& id);

    // Проверка определений: уникальность идентификаторов, связи видов (parent/markView —
    // существующий вид того же листа, объявленный раньше), вид размера существует.
    Status validate() const;

    StalenessReport checkModel(const ModelSnapshot& model) const;

    // Шрифт TrueType для ширины текстов размеров и знаков при обновлении (полки, размещение
    // числа), если DrawingSettings::textFont == TrueType; тот же шрифт следует передавать в
    // render. Не сохраняется в файле. Со шрифтом ГОСТ 2.304 метрики — gostStrokeFont().
    void setFont(const TrueTypeFont* font) { font_ = font; }
    // Метрики текста по настройке textFont: gostStrokeFont() или trueType.
    const TextMetrics* textMetrics(const TrueTypeFont* trueType) const;

    // Пересчёт: виды — через кэш (HLR — ViewCache, разрезы — кэш документа по хэшу формы и
    // параметрам), компоновка и масштабы, переразрешение ссылок размеров и знаков, позиции по
    // спецификации (spec; для сборки без spec — спецификация по умолчанию), основная надпись.
    Result<UpdateReport> update(const ModelSnapshot& model, views::ViewCache& cache,
                                const annotations::Specification* spec = nullptr);
    Result<UpdateReport> update(const ModelLoader& loader, views::ViewCache& cache,
                                const annotations::Specification* spec = nullptr);

    // Разнесение позиций листа (ГОСТ 2.109): ручные позиции листа (или только вида view, если он
    // задан) получают arranged = true — при обновлении их полки ставятся вместе с автоматическими
    // позициями своего вида на одну линию без пересечения выносок, по порядку номеров
    // (annotations::arrangeBalloons); полки автоматических позиций, перенесённые мышью
    // (ViewDef::balloonShelves), возвращаются на линию. Возвращает число ручных позиций и
    // возвращённых полок; после вызова нужен update. Ошибка InvalidInput — нет листа или вида.
    Result<std::size_t> arrangeBalloons(const std::string& sheet, const std::string& view = {});

    // Перенос полки автоматической позиции составной части definition на виде view (мышью):
    // at — начало полки на листе, nullopt — обратно на линию полок вида. Ошибка InvalidInput —
    // нет листа или вида, у вида нет позиций по спецификации (autoBalloons), точка не конечна.
    Status setAutoBalloon(const std::string& sheet, const std::string& view, assembly_v2::DefinitionId definition,
                          std::optional<Point2> at);

    // Автокомпоновка размеров вида (annotations::arrangeDimensions, ГОСТ 2.307): новые offset,
    // textShift и направление полок размеров вида view листа sheet по последнему обновлению;
    // model — тот же снимок, что в update. Определения меняются, после вызова нужен update.
    // Ошибка InvalidInput — документ не обновлён, нет листа или вида.
    Result<annotations::ArrangeResult> arrangeDimensions(const ModelSnapshot& model, const std::string& sheet,
                                                         const std::string& view,
                                                         const annotations::ArrangeOptions& options = {});

    // Перенос размера мышью (annotations::moveDimensionTo): число встаёт в точку target листа.
    // Размер группы (DimensionItem::group) переносит всю группу: цепочка — общая размерная линия
    // (offset всех размеров), от базы — все размерные линии на ту же величину, шаг сохраняется;
    // сдвиг вдоль линии (textShift) — только у перенесённого размера. Линии группы не переходят на
    // другую сторону (как у одиночного размера: линия, перешедшая бы на другую сторону, — в 2 мм
    // на прежней стороне). model — снимок последнего
    // обновления. Ошибка InvalidInput — документ не обновлён, нет листа или размера, размер висячий.
    Status moveDimension(const ModelSnapshot& model, const std::string& sheet, const std::string& id, Point2 target);

    // Справочный размер (ГОСТ 2.307 «*», ISO 129-1 — в скобках) на виде view листа sheet из
    // сохранённого измерения модели (ModelSnapshot::measurements, по ID): элементы измерения
    // сопоставляются с геометрией вида последнего обновления (annotations::referenceDimension),
    // значение — по виду, сверено с измерением. Новый размер (DimensionItem::measurement = ID
    // измерения, lastValue — значение по виду) добавляется к листу; на листе ЕСКД в технические
    // требования добавляется «* Размеры для справок.», если такого пункта нет. После вызова нужен
    // update. Ошибки: InvalidInput — документ не обновлён, нет листа, вида, измерения, ID занят,
    // измерение висячее; Unsupported — элемент не изображён на виде или величина не видна на нём в
    // натуральную величину (причина в сообщении); OperationFailed — значение вида расходится с
    // измерением.
    struct ReferenceDimensionRequest {
        std::string sheet;
        std::string view;
        std::string measurement;
        std::string id;          // пусто — «D<n>», не занятый размерами листов
        bool diameter = false;   // измерение радиуса — размер диаметра «⌀»
        double offset = 10.0;    // мм листа; угол — радиус дуги (≤ 0 — 15)
    };
    Result<std::string> addReferenceDimension(const ModelSnapshot& model, const ReferenceDimensionRequest& request);

    // W2-5 (annotations/model_dimensions.cpp): puts the elements of the model (ModelSnapshot::items) on the views of
    // a sheet as dimensions. Each item with geometry is tried on the views of the request in order and placed on the
    // first one where its supports are shown and the dimension measures the value of the item (to 1e-6 of it): a
    // sketch dimension on a view that looks along the plane of the sketch, a depth on a view across it. The
    // dimension keeps the source of the item and follows the model like any other. An item already placed (the
    // same source on the view, or the same supports with the same value) is not repeated. Not placed items are in
    // the report with the reason. Needs an updated drawing (update); after the call the drawing needs update.
    // Errors: InvalidInput - not updated, no sheet or view.
    Result<ModelTransferReport> transferModelItems(const ModelSnapshot& model, const ModelTransferRequest& request);

    // Basic automatic dimensioning of a view: the overall dimensions, the diameters of the holes and their positions
    // from the lower left corner (ordinate dimensions or a table of coordinates); what stands on the view is not
    // repeated. Not dimensioned: tolerances, roughness, threads beyond the recognized ones, assemblies.
    Result<AutoDimensionReport> autoDimension(const ModelSnapshot& model, const AutoDimensionRequest& request);

    // Which operations of the part have no dimension on the sheet (an element made by the operation, or by the
    // sketch it is made of, stands behind no dimension, hole note, hole table, coordinate table or thread note of
    // the sheet) and which dimensions of the sheet stand behind no element of the model. Needs an updated drawing.
    Result<CompletenessReport> completenessReport(const ModelSnapshot& model, const std::string& sheet) const;

    // Метод проекций документа: проекционные виды и разрезы в проекционной связи (side) переходят
    // на противоположную сторону родителя (сверху ↔ снизу, слева ↔ справа) — изображение каждого
    // вида не меняется, меняется раскладка (ГОСТ 2.305, разд. 5; ISO 128-30, п. 5). Положения
    // видов (position) сохраняются. Возвращает число перенесённых видов; после вызова нужен update.
    std::size_t setProjectionMethod(views::ProjectionMethod method);

    // Зоны позиций (графа «Зона» спецификации ГОСТ 2.106): для каждой составной части с позицией
    // на листе с разметкой зон — зона, в которой стоит номер позиции (центр номера на полке или в
    // кружке); на нескольких листах или видах — первая по порядку листов и позиций (автоматические
    // позиции видов, затем ручные). Пусто — зоны выключены или документ не обновлён.
    std::map<std::uint32_t, std::string> positionZones() const;

    bool computed() const { return !computed_.empty(); }
    // Групповой чертёж последнего обновления; nullptr — режим выключен или у модели нет исполнений.
    const GroupDrawingResult* groupDrawing() const { return group_ ? &*group_ : nullptr; }
    const std::vector<ComputedSheet>& computedSheets() const { return computed_; }

    // Листы чертежа (рамка, основная надпись форм 1/2а, виды, обозначения, размеры, знаки,
    // позиции, технические требования); Drawing::textFont() — по DrawingSettings::textFont.
    // font — шрифт TrueType (метрики при textFont == TrueType; со шрифтом ГОСТ не используется
    // и может быть nullptr). Ошибка InvalidInput — документ не обновлён.
    Result<std::vector<Drawing>> render(const TrueTypeFont* font) const;

    Result<std::string> toJson() const;
    static Result<DrawingDocument> fromJson(std::string_view json, int* loadedVersion = nullptr);
    Status saveFile(const std::string& path) const;
    static Result<DrawingDocument> loadFile(const std::string& path, int* loadedVersion = nullptr);

private:
    std::vector<ModelLink> models_ = std::vector<ModelLink>(1);
    DrawingSettings settings_;
    std::vector<SheetDef> sheets_;
    // Phases of update(), one sheet at a time (document_views / document_layout / document_annotations):
    // sheet format and zones; 1 view orientations; 2 HLR requests and sections; bend/hole tables;
    // 3 layout and scales; 4 computed views; 5 dimensions; 6 roughness, tolerances, datums;
    // 7 positions (manual, then automatic), tables, notes; 8 title block.
    Status updateSheetBegin(UpdateCtx& u, SheetCtx& c);
    Status updateOrientations(UpdateCtx& u, SheetCtx& c);
    Status updateViewRequests(UpdateCtx& u, SheetCtx& c);
    Status updateTables(UpdateCtx& u, SheetCtx& c);
    Status updateLayout(UpdateCtx& u, SheetCtx& c);
    Status updateComputedViews(UpdateCtx& u, SheetCtx& c);
    Status updateDimensions(UpdateCtx& u, SheetCtx& c);
    Status updateMarks(UpdateCtx& u, SheetCtx& c);
    Status updatePositions(UpdateCtx& u, SheetCtx& c);
    Status updateAutoPositions(UpdateCtx& u, SheetCtx& c);
    Status updateTitleBlock(UpdateCtx& u, SheetCtx& c);
    // The texts of the title block of a sheet that come from the model (also the properties of free tables).
    TitleValues titleValuesOf(const SheetDef& sd, const ModelSnapshot& model) const;
    // Вычисленное состояние (не сохраняется).
    std::vector<ComputedSheet> computed_;
    std::map<std::uint64_t, std::shared_ptr<const views::SectionView>> sectionCache_;
    const TrueTypeFont* font_ = nullptr;
    std::optional<GroupDrawingResult> group_;
    // Значения размеров каждого исполнения и буквы — до основного обновления (group_drawing.cpp).
    Result<GroupDrawingResult> computeGroup(const ModelSnapshot& model, views::ViewCache& cache) const;
    // Буква размера id листа sheet по group_ (пусто — числом).
    std::string groupLetterOf(const std::string& sheet, const std::string& id) const;
};

// ---------------------------------------------------------------- отмена и повтор

// Состояние правки документа чертежа: всё, что пользователь меняет в чертеже (листы, виды,
// размеры и знаки, основная надпись, настройки, свойства изделия для основной надписи). Модель
// (параметры детали, состав сборки) — не входит: её изменение приходит обновлением по модели.
struct DrawingEditState {
    std::vector<SheetDef> sheets;
    DrawingSettings settings;
    std::vector<ModelProperties> properties;  // properties of every models()[i], in order
};
DrawingEditState captureEditState(const DrawingDocument& doc);
void restoreEditState(DrawingDocument& doc, const DrawingEditState& state);

// История правок (транзакций) документа чертежа: record — состояние до успешной правки и её
// название; undo/redo — восстановление определений (после него нужен update). Новая правка
// очищает повтор; глубина ограничена limit (старые записи отбрасываются).
class DrawingHistory {
public:
    explicit DrawingHistory(std::size_t limit = 100) : limit_(limit == 0 ? 1 : limit) {}
    void record(DrawingEditState before, std::string label);
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    std::string undoLabel() const { return undo_.empty() ? std::string() : undo_.back().label; }
    std::string redoLabel() const { return redo_.empty() ? std::string() : redo_.back().label; }
    std::size_t undoDepth() const { return undo_.size(); }
    std::size_t redoDepth() const { return redo_.size(); }
    // Восстанавливает состояние до последней правки; текущее уходит в повтор. Возвращает название
    // отменённой правки. Ошибка InvalidInput — отменять нечего. Если обновление после undo не
    // удалось, redo возвращает документ в прежнее состояние (и наоборот).
    Result<std::string> undo(DrawingDocument& doc);
    Result<std::string> redo(DrawingDocument& doc);
    void clear();

private:
    struct Entry {
        DrawingEditState state;
        std::string label;
    };
    std::size_t limit_;
    std::vector<Entry> undo_, redo_;
};

// ---------------------------------------------------------------- спецификация

// Групповая спецификация ГОСТ 2.113 по составу всех исполнений сборки
// (assembly_v2::configurationBom, docs/drawing/SPECIFICATION.md, «Групповая спецификация»).
struct GroupSpecificationSettings {
    bool enabled = false;
    annotations::GroupSpecLayout layout = annotations::GroupSpecLayout::Columns;
    // Заголовки граф количества по исполнениям (по порядку таблицы); пусто — по умолчанию.
    std::vector<std::string> columnHeaders;
};

// Настройки спецификации; ключ составной части — её обозначение, а если его нет, наименование.
struct SpecificationSettings {
    std::map<std::string, std::string> formats;
    std::map<std::string, std::string> notes;
    std::map<std::string, annotations::SpecSection> sections;
    std::vector<annotations::SpecItem> documents;
    bool addAssemblyDrawing = true;
    std::string assemblyDrawingFormat = "А3";
    int reservePositions = 0;
    // Масса деталей в графе «Примечание» (annotations::SpecificationOptions::massInNote).
    bool massInNote = false;
    // «Разборные» подсборки (ключи составных частей): в спецификацию и позиции сборочного
    // чертежа входят их детали, а не сами подсборки (annotations::SpecificationOptions::dissolve).
    std::set<std::string> dissolved;
    TextFont textFont = TextFont::Gost2304;  // шрифт текстов листов спецификации
    GroupSpecificationSettings group;
};

// Спецификация ГОСТ 2.106 как отдельный документ (свой файл "bendcore-specification").
class SpecificationDocument {
public:
    static constexpr int kFormatVersion = 1;

    ModelLink& model() { return model_; }
    const ModelLink& model() const { return model_; }
    SpecificationSettings& settings() { return settings_; }
    const SpecificationSettings& settings() const { return settings_; }
    TitleFields& title() { return title_; }
    const TitleFields& title() const { return title_; }

    // Состав из BOM сборки. Ошибки: модель — не сборка; ошибки buildSpecification.
    // Возвращает true, если состав (позиции, обозначения, количества) изменился.
    // Групповой режим (settings().group.enabled): состав всех исполнений — configurationBom с
    // loadOptions(); specification() — спецификация активного исполнения с номерами позиций
    // групповой (позиции сборочного чертежа), render() — листы групповой спецификации.
    Result<bool> update(const ModelSnapshot& model);
    const annotations::Specification* specification() const { return spec_ ? &*spec_ : nullptr; }
    const annotations::GroupSpecification* groupSpecification() const { return group_ ? &*group_ : nullptr; }
    // Графа «Зона» (ГОСТ 2.106): зоны составных частей по определению (DrawingDocument::positionZones
    // сборочного чертежа). Сохраняются в документе (не в файле) и применяются при каждом update;
    // позиции групповой спецификации получают зону по номеру позиции. Возвращает true, если графа
    // изменилась.
    bool setPositionZones(std::map<std::uint32_t, std::string> zones);
    // Загрузка исполнений компонентов для configurationBom (не сохраняется в файле).
    void setLoadOptions(assembly_v2::LoadOptions options) { loadOptions_ = std::move(options); }
    const assembly_v2::LoadOptions& loadOptions() const { return loadOptions_; }

    // Листы формы 1 (А4, основная надпись форм 2 и 2а); шрифт — SpecificationSettings::textFont
    // (font — TrueType, нужен только для textFont == TrueType). Ошибка — документ не обновлён.
    Result<annotations::SpecDocument> render(const TrueTypeFont* font) const;

    Result<std::string> toJson() const;
    static Result<SpecificationDocument> fromJson(std::string_view json);

private:
    ModelLink model_;
    SpecificationSettings settings_;
    TitleFields title_;
    std::optional<annotations::Specification> spec_;
    std::optional<annotations::GroupSpecification> group_;
    assembly_v2::LoadOptions loadOptions_;
    std::map<std::uint32_t, std::string> zones_;
    bool applyZones();
    Result<bool> updateGroup(const ModelSnapshot& model, const annotations::SpecificationOptions& base);
};

// ---------------------------------------------------------------- экспорт комплекта

struct ExportKitOptions {
    std::string directory;
    std::string baseName = "drawing";
    // Шрифт TrueType: обязателен, если чертёж или спецификация выводятся шрифтом TrueType; при
    // шрифте ГОСТ 2.304 — необязателен (невидимый текстовый слой PDF для поиска).
    const TrueTypeFont* font = nullptr;
    bool pdf = true;
    bool dxf = true;
    bool svg = true;
};

struct ExportedFile {
    std::string path;
    std::string format;  // "pdf", "dxf", "svg"
    std::string sheet;   // идентификатор листа чертежа, «SP<n>» — лист спецификации, пусто — PDF
    std::size_t bytes = 0;
};

struct ExportKitResult {
    std::vector<ExportedFile> files;
    int drawingPages = 0;
    int specificationPages = 0;
};

// Комплект: один многостраничный PDF (листы чертежа, затем листы спецификации) и по файлу DXF
// и SVG на каждый лист: <base>.pdf, <base>_<лист>.dxf/.svg, <base>_SP<n>.dxf/.svg.
Result<ExportKitResult> exportKit(const DrawingDocument& drawing, const SpecificationDocument* specification,
                                  const ExportKitOptions& options);

}  // namespace bendcore::drawing_v2::document
