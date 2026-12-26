#pragma once

// Размеры по ГОСТ 2.307-2011 / ISO 129-1 с привязкой к 2D-рёбрам вида (фаза 4, п. 5):
// линейные (горизонтальные, вертикальные, параллельные), радиальные, диаметральные, угловые,
// цепочкой и от общей базы; допуски ISO 286 в размерной надписи; ассоциативность с моделью
// через индексы kernel::TopologyIndex и топологическое именование (modeling::TopoReference).
// Документация — docs/drawing/ANNOTATIONS.md.

#include <bendcore/drawing_v2/annotation_style.hpp>
#include <bendcore/drawing_v2/tolerances.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>
#include <bendcore/modeling/naming.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

using views::SheetView;

enum class RefKind { Face, Edge, Vertex };

// Ссылка на элемент модели: индекс TopologyIndex текущей формы и устойчивое имя с
// геометрической сигнатурой для перепривязки после перестроения.
struct ModelRef {
    RefKind kind = RefKind::Edge;
    std::uint32_t index = 0;
    modeling::TopoReference persistent;  // name пусто — разрешение только по сигнатуре
};

// Форма модели с картой имён. Индексы карты совпадают с TopologyIndex той же формы.
class ModelBinding {
public:
    // Форма из документа детали (карта имён с историей операций).
    static Result<ModelBinding> fromNamedShape(const modeling::NamedShape& named);
    // Форма без истории: ссылки получают пустое имя и разрешаются после изменения формы
    // только по геометрической сигнатуре.
    static Result<ModelBinding> fromShape(const kernel::Shape& shape);

    const kernel::Shape& shape() const { return *shape_; }
    const kernel::TopologyIndex& topology() const { return *topology_; }
    const modeling::NamedShape& named() const { return *named_; }
    bool hasHistoryNames() const { return historyNames_; }

    // Ссылка на элемент по индексу TopologyIndex. Ошибка InvalidInput — индекс вне формы.
    Result<ModelRef> ref(RefKind kind, std::uint32_t index) const;

private:
    std::shared_ptr<const kernel::Shape> shape_;
    std::shared_ptr<const kernel::TopologyIndex> topology_;
    std::shared_ptr<const modeling::NamedShape> named_;
    bool historyNames_ = false;
};

// Точка привязки размера на виде.
enum class AnchorKind {
    Start,   // начало ребра (TopExp::FirstVertex), совмещённое с концом 2D-участка ребра на виде
    End,     // конец ребра
    Center,  // центр окружности: ребро-окружность/дуга или цилиндрическая грань (ось)
    Point,   // вершина
    // Точка контура фигуры сечения или разреза (ГОСТ 2.305, разд. 6, 7), порождённого гранью
    // модели ref (ссылка — грань; связь линии сечения с гранью — история булевой операции,
    // ViewEdge::faceIndex у рёбер класса SectionCut): ближайшая к at точка линий сечения этой
    // грани; на дуге и окружности — крайняя точка по оси x или y вида (квадрант), если она на
    // дуге и не дальше 10° от ближайшей. После обновления at переносится в найденную точку.
    Section,
};

struct Anchor {
    ModelRef ref;
    AnchorKind kind = AnchorKind::Start;
    Point2 at{};  // Section: подсказка выбора точки, координаты вида (мм модели)
};

enum class DimensionType {
    Horizontal,  // проекция расстояния на ось x листа
    Vertical,    // на ось y листа
    Aligned,     // параллельно отрезку между точками привязки
    Radius,      // «R…»: ребро-окружность/дуга или цилиндрическая грань
    Diameter,    // «⌀…»: окружность на виде или цилиндр сбоку (между очерковыми линиями)
    Angle,       // угол между двумя прямолинейными рёбрами вида
    // --- Уровень 2 (формат чертежа v5; ГОСТ 2.307-2011, разд. 5; ISO 129-1:2018) ---
    // Фаска «c×α°»: anchors[0] — ребро фаски или коническая грань фаски (очерк), anchors[1] — смежное ребро или грань, вдоль
    // которого отсчитывается катет c; α — острый угол между ними. offset — длина выноски, leaderAngleDeg — её
    // направление от середины ребра фаски.
    Chamfer,
    // Длина дуги «∩L» (знак дуги — U+2229, см. ANNOTATIONS.md): anchors[0] — ребро-дуга, видимая в натуральную величину; L = R·α;
    // offset — радиус размерной дуги сверх радиуса дуги изображения (мм листа).
    ArcLength,
    // Расстояние между окружностями (circleMode): anchors[0], anchors[1] — рёбра-окружности или
    // цилиндрические грани, ось которых вдоль луча зрения; размерная линия ∥ линии центров.
    CircleDistance,
    // Координатный (ординатный) размер ISO 129-1, разд. 7: anchors[0] — начало отсчёта,
    // anchors[1] — точка; значение — координата точки от начала (по x вида, при ordinateY — по y),
    // линия без стрелок, число — вдоль выносной линии. offsetFrom задаёт общий уровень надписей.
    Ordinate,
    // Конусность «▷1:n» (ГОСТ 2.307): anchors[0] — коническая грань, ось которой не вдоль
    // луча зрения; значение K = (D − d)/L = 2·tg(полуугла).
    Taper,
    // Уклон «∠1:n»: anchors[0] — наклонная прямая, anchors[1] — базовая прямая; i = tg угла между ними.
    Slope,
};

// Расстояние между окружностями (DimensionType::CircleDistance).
enum class CircleDistanceMode {
    Centers,   // между центрами
    Nearest,   // кратчайшее между окружностями (внешние, не пересекающиеся)
    Farthest,  // наибольшее: от дальней точки первой до дальней точки второй
};

// Расположение стрелок линейного размера: Auto — снаружи, если между выносными линиями тесно
// (ГОСТ 2.307), Inside/Outside — принудительно.
enum class ArrowPlacement { Auto, Inside, Outside };

// Расположение размерного числа линейного размера: Auto — над размерной линией, при тесноте — на её
// продолжении; Between — всегда над размерной линией; Extension — на продолжении; Shelf — на полке
// выноски от середины размерной линии (малые размеры в цепочке, ГОСТ 2.307).
enum class TextPlacement { Auto, Between, Extension, Shelf };

// Знак перед числом без нового типа размера: «Сфера » (ГОСТ 2.307, разд. 5), «□» квадрат, «s» толщина
// (листа), «глуб. » глубина.
enum class DimensionNotation { None, Sphere, Square, Thickness, Depth };

struct DimensionDef {
    DimensionType type = DimensionType::Horizontal;
    // Horizontal/Vertical/Aligned — 2 точки; Radius/Diameter — 1 ссылка (вид привязки не
    // используется); Angle — 2 прямолинейных ребра.
    std::vector<Anchor> anchors;
    // Линейные: расстояние размерной линии от крайней точки привязки, мм листа; знак — сторона:
    // Horizontal «+» вверх, Vertical «+» влево, Aligned «+» влево от направления a→b.
    // Diameter цилиндра сбоку — вылет размерной линии за концы очерка: «+» — за верхний конец
    // (для горизонтального очерка — за правый), «−» — за нижний. Angle — радиус дуги.
    double offset = 10.0;
    // Точки, от крайней из которых отсчитывается offset (размеры цепочкой и от базы задают
    // общий отсчёт для всей группы); пусто — собственные точки привязки.
    std::vector<Anchor> offsetFrom;
    // Radius/Diameter на окружности: направление размерной линии, градусы от оси x листа.
    double leaderAngleDeg = 45.0;
    // Сдвиг размерного числа вдоль размерной линии от середины, мм листа.
    double textShift = 0.0;
    // Ручная надпись: «<>» заменяется вычисленным значением; без «<>» — заменяет его целиком.
    std::optional<std::string> textOverride;
    std::optional<ToleranceClass> tolerance;
    ToleranceDisplay toleranceDisplay = ToleranceDisplay::ClassOnly;
    std::string prefix;  // перед числом, например «2 отв. »
    std::string suffix;
    int decimals = 2;    // округление линейного значения
    // Групповой чертёж ГОСТ 2.113: буквенное обозначение вместо числа («A», «⌀B», «R C»);
    // значения — в таблице исполнений. Допуск при букве — только поле (ToleranceDisplay::ClassOnly):
    // отклонения зависят от значения исполнения. Не сохраняется в файле: ставится при обновлении
    // документа чертежа (DrawingSettings::group).
    std::string letter;
    // Справочный размер (ГОСТ 2.307-2011, разд. 4; ISO 129-1:2018, auxiliary dimension): не выполняется по
    // чертежу, дан для удобства. Надпись — число со знаком «*» (ЕСКД) или в скобках (ISO), по
    // AnnotationStyle::referenceMark; допуска не имеет (tolerance при reference — InvalidInput).
    bool reference = false;
    // Angle: размер дополнительного угла — дуга между лучом первой прямой и продолжением второй
    // за точку пересечения (180° − угол между лучами к рёбрам).
    bool supplementary = false;
    // --- Уровень 2 (формат v5); поля добавлены в конец структуры ---
    // Половинный размер (ГОСТ 2.307-2011): Horizontal/Vertical/Aligned; anchors[0] — точка оси,
    // anchors[1] — точка контура; значение — удвоенное расстояние, размерная линия — за ось, стрелка одна.
    bool half = false;
    CircleDistanceMode circleMode = CircleDistanceMode::Centers;
    ArrowPlacement arrows = ArrowPlacement::Auto;
    TextPlacement textPlacement = TextPlacement::Auto;
    bool ordinateY = false;  // Ordinate: координата по y вида (иначе по x)
    DimensionNotation notation = DimensionNotation::None;
};

enum class DimensionState {
    Ok,
    Dangling,  // «висячий»: ссылка не разрешилась или элемент не изображён на виде
};

struct DimensionLabel {
    Point2 position;
    double rotationDeg = 0.0;
    std::string text;
    double height = 3.5;
    HAlign hAlign = HAlign::Left;
};

struct DimensionGeometry {
    std::vector<LineSeg> extensionLines;
    std::vector<LineSeg> dimensionLines;  // в т. ч. полки
    std::vector<Arc> dimensionArcs;
    std::vector<SolidFill> arrows;
    std::vector<DimensionLabel> labels;
};

struct DimensionResult {
    DimensionState state = DimensionState::Dangling;
    std::string reason;   // для Dangling: почему; для Ok — примечание о перепривязке (может быть пусто)
    double value = 0.0;   // мм модели (линейные, радиус, диаметр) или градусы (Angle)
    std::string text;     // основная надпись: «60», «⌀10H7», «R5», «30°»
    bool overridden = false;
    std::optional<LimitDeviations> deviations;
    DimensionGeometry geometry;  // мм листа
};

// Значение и геометрия размера на виде. Значение берётся из 2D-рёбер вида, привязанных к
// элементам модели (ViewEdge::edgeIndex / faceIndex); элемент, не изображённый на виде,
// делает размер висячим. Ошибки (Result) — только неверное определение размера (число
// точек, тип ссылки).
Result<DimensionResult> evaluateDimension(const DimensionDef& def, const ModelBinding& model,
                                          const SheetView& view, const AnnotationStyle& style = {});

// Вывод размера в чертёж: выносные и размерные линии — сплошная тонкая (ГОСТ 2.303, табл. 1,
// п. 2), стрелки — заливка, текст — шрифт ГОСТ 2.304. Висячий размер — ошибка InvalidInput.
Status renderDimension(Drawing& drawing, const DimensionResult& result, const AnnotationStyle& style = {});

// Геометрия размера с готовой надписью text (обозначение резьбы и т. п., ГОСТ 2.311) в
// координатах листа, оформление — как у evaluateDimension:
//   линейный: измерение между a и b вдоль a→b, размерная линия ∥ a→b на расстоянии offset за
//   крайней из точек в направлении side (единичный вектор ⟂ a→b), выносные линии от a и b;
//   по окружности: размерная линия через центр под angleDeg, стрелки на окружности radius.
DimensionGeometry labelledLinearGeometry(Point2 a, Point2 b, Point2 side, double offset, const std::string& text,
                                         double textShift, const AnnotationStyle& style = {});
DimensionGeometry labelledDiameterGeometry(Point2 center, double radius, double angleDeg, const std::string& text,
                                           const AnnotationStyle& style = {});

// Перенос размера мышью (интерфейс чертежа): размерная линия (дуга) и число переносятся так,
// чтобы размерное число встало в точку target листа. Линейные, угловой размер и диаметр цилиндра
// сбоку — новые offset и textShift (решение линейной системы по приращениям положения числа при
// изменении offset и textShift на 1 мм); размерная линия не переходит на другую сторону
// изображения: при смене знака offset остаётся на прежней стороне в 2 мм. Радиус и диаметр
// окружности — направление размерной линии leaderAngleDeg на target от центра. Ошибка
// InvalidInput — размер висячий или не имеет надписи.
Result<DimensionDef> moveDimensionTo(const DimensionDef& def, const ModelBinding& model, const SheetView& view,
                                     Point2 target, const AnnotationStyle& style = {});

// --- Ассоциативность ---

struct RebindResult {
    bool ok = false;
    modeling::ResolveMethod method = modeling::ResolveMethod::Broken;
    std::string detail;
};

// Переводит ссылку на новую форму (после перестроения модели): имя → история → сигнатура
// (modeling::resolveReference). Ссылка, разрешившаяся в несколько элементов (расщепление),
// считается сломанной. При успехе обновляются индекс и сохранённое имя/сигнатура.
RebindResult rebindRef(ModelRef& ref, const ModelBinding& model);

struct DimensionUpdate {
    DimensionState state = DimensionState::Dangling;
    std::optional<double> oldValue;
    double newValue = 0.0;
    std::string reason;
};

// Набор размеров одного вида с пересчётом после изменения модели.
class DimensionSet {
public:
    std::size_t add(DimensionDef def);
    const std::vector<DimensionDef>& definitions() const { return defs_; }
    const std::vector<DimensionResult>& results() const { return results_; }

    // Вычисляет все размеры на виде.
    Status evaluate(const ModelBinding& model, const SheetView& view, const AnnotationStyle& style = {});
    // После перестроения: все ссылки переводятся на новую форму, размеры пересчитываются;
    // неразрешённые помечаются висячими с причиной. Возвращает отчёт по каждому размеру.
    Result<std::vector<DimensionUpdate>> update(const ModelBinding& model, const SheetView& view,
                                                const AnnotationStyle& style = {});
    // Выводит неповисшие размеры; число выведенных.
    Result<std::size_t> render(Drawing& drawing, const AnnotationStyle& style = {}) const;

private:
    std::vector<DimensionDef> defs_;
    std::vector<DimensionResult> results_;
};

// Размеры цепочкой (ГОСТ 2.307): точки сортируются вдоль оси (Horizontal — x листа,
// Vertical — y), соседние пары дают размеры на одной размерной линии.
Result<std::vector<DimensionDef>> chainDimensions(DimensionType type, const std::vector<Anchor>& points,
                                                  const ModelBinding& model, const SheetView& view,
                                                  double offset);

// Координатные размеры от начала origin: по одному Ordinate на точку (по x вида, при alongY — по y);
// offsetFrom — все точки и начало, чтобы надписи стояли на общем уровне offset. Ошибки: InvalidInput —
// нет точек; точка вне вида — как у anchorPoint.
Result<std::vector<DimensionDef>> ordinateDimensions(bool alongY, const Anchor& origin, const std::vector<Anchor>& points,
                                                     const ModelBinding& model, const SheetView& view, double offset);

// Размеры от общей базы: от base до каждой точки; меньшие размеры ближе к контуру, шаг между
// размерными линиями spacing (≥ 7 мм).
Result<std::vector<DimensionDef>> baselineDimensions(DimensionType type, const Anchor& base,
                                                     const std::vector<Anchor>& points,
                                                     const ModelBinding& model, const SheetView& view,
                                                     double firstOffset, double spacing = 7.0);

// --- Автокомпоновка размеров (ГОСТ 2.307-2011, разд. 4: от контура до первой размерной линии
// не менее 10 мм, между параллельными размерными линиями не менее 7 мм; пересечение размерных и
// выносных линий нежелательно) ---

struct ArrangeOptions {
    double firstOffset = 10.0;  // от габарита изображения до первой размерной линии, мм листа
    double spacing = 7.0;       // между параллельными размерными линиями, мм листа
    double clearance = 1.5;     // зазор между надписями и размерными линиями на одном ряду
    int maxTiers = 12;          // рядов с каждой стороны вида
};

struct ArrangeResult {
    std::vector<DimensionDef> defs;  // в порядке входа; висячие и неподдерживаемые — без изменений
    std::size_t arranged = 0;        // размеров с новыми offset/textShift/leaderAngleDeg
    std::size_t crossings = 0;       // оставшихся пересечений выносных линий с размерными
    std::size_t collisions = 0;      // оставшихся касаний надписей с надписями и контуром
};

// Габарит надписей размера на листе: прямоугольник строки (по ширине метрик шрифта, по высоте —
// от −0,3h до h от основания) после поворота — описанный прямоугольник по осям листа.
std::vector<views::Box2> labelBoxes(const DimensionGeometry& g, const AnnotationStyle& style = {});

// Расстановка размеров одного вида:
//  * линейные Horizontal/Vertical — на рядах вне габарита изображения с той стороны, где они
//    стоят (знак offset; offset 0 — сторона ближе к точкам привязки): первый ряд — firstOffset от
//    габарита, следующие — через spacing. Размеры каждой стороны — от коротких к длинным (меньший
//    размер ближе к контуру); размер занимает самый близкий ряд, где его размерная линия и надпись
//    не перекрываются с уже поставленными (с зазором clearance) и его выносные линии не пересекают
//    размерные линии ближних рядов (если такого ряда нет в пределах двух следующих — ближний
//    свободный). При тесноте надпись переносится на продолжение размерной линии с другой стороны
//    (textShift), если так размер помещается на более близкий ряд. offsetFrom очищается.
//  * радиус и диаметр окружности — направление размерной линии из ряда 45°, 135°, 225°, 315°,
//    30°, 60°, … без пересечения надписи с линиями изображения и надписями других размеров;
//  * Aligned, угловые, диаметр цилиндра сбоку и висячие — без изменений (их надписи учитываются).
Result<ArrangeResult> arrangeDimensions(const std::vector<DimensionDef>& defs, const ModelBinding& model,
                                        const SheetView& view, const AnnotationStyle& style = {},
                                        const ArrangeOptions& options = {});

// Точка привязки на виде (мм модели в плоскости вида), для построения цепочек и тестов.
Result<Point2> anchorPoint(const Anchor& anchor, const ModelBinding& model, const views::ProjectedView& view);

}  // namespace bendcore::drawing_v2::annotations
