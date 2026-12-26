#pragma once

// Таблица отверстий (ГОСТ 2.307 — размеры отверстий таблицей; ГОСТ 2.109): отверстия
// выбранной плоской грани (или всех граней, обращённых к наблюдателю) по геометрии модели —
// сквозные и глухие, цековки и зенковки, ступенчатые и конические, резьбовые (атрибуты «thread.*»
// граней, modeling::threadsOf, мастер отверстий docs/modeling/HOLES.md): координаты центров от
// выбранной базы, обозначения A1, A2… (по типоразмеру A, B, C…), описание, количество; метки у
// отверстий на виде. Документация — docs/drawing/SHEET_METAL_VIEWS.md, раздел «Таблица отверстий».

#include <bendcore/drawing_v2/dimensions.hpp>
#include <bendcore/drawing_v2/sheet_tables.hpp>
#include <bendcore/drawing_v2/views.hpp>
#include <bendcore/modeling/part_document.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

enum class HoleHead { None, Counterbore, Countersink };

// Участок стенки отверстия: диаметры в начале и конце, глубина от входа вдоль оси.
struct HoleSegment {
    double z0 = 0.0, z1 = 0.0;        // глубина начала и конца участка, мм
    double d0 = 0.0, d1 = 0.0;        // диаметры в начале и в конце, мм (цилиндр — равны)
};

struct HoleInfo {
    std::uint32_t entryFace = 0;      // грань входа (индекс TopologyIndex)
    std::vector<std::uint32_t> faces;  // грани отверстия (стенки, дно, ступени)
    views::Vec3 center;               // центр входной окружности (мм модели)
    views::Vec3 axis;                 // направление в материал (единичный вектор)
    Point2 position;                  // центр на виде (мм модели, ViewFrame::project)
    bool through = true;              // сквозное
    bool drillPoint = false;          // дно — конус сверла (глубина — по цилиндрической части)
    double drillAngleDeg = 0.0;       // полный угол конуса дна
    double diameter = 0.0;            // основной диаметр: узкая часть без головки (резьбовое — сверло)
    double depth = 0.0;               // глубина основной части от входа; сквозное — длина стенки
    HoleHead head = HoleHead::None;
    double headDiameter = 0.0;        // цековка/зенковка: диаметр у входа
    double headDepth = 0.0;           // цековка: глубина; зенковка — глубина конуса
    double headAngleDeg = 0.0;        // зенковка: полный угол конуса
    std::vector<HoleSegment> steps;   // ступенчатое отверстие: цилиндры по глубине (иначе пусто)
    bool conical = false;             // коническая стенка без цилиндрической части
    std::optional<modeling::ThreadSpec> thread;  // условная резьба стенки
    std::string description;          // «⌀6,6 сквозное», «M6-6H глуб. 10, отв. 12 …»
};

struct HoleRecognitionOptions {
    // Грань входа (индекс TopologyIndex); пусто — все плоские грани, обращённые к наблюдателю.
    std::optional<std::uint32_t> face;
    double angularTolerance = 1e-6;   // |cos| оси к нормали грани
    // Поле допуска внутренней метрической резьбы в обозначении (ГОСТ 16093: 6H — средний класс);
    // пусто — без поля.
    std::string threadTolerance = "6H";
    int decimals = 2;                 // знаков после запятой в размерах описания
};

struct HoleRecognition {
    std::vector<HoleInfo> holes;       // в порядке граней и контуров
    std::size_t skipped = 0;           // контуров не круглой формы (пазы, вырезы) — не отверстия таблицы
    std::vector<std::uint32_t> entryFaces;  // грани, на которых найдены отверстия
};

// Отверстия грани или граней вида. Ошибки: InvalidInput — грань вне topology или не плоская.
Result<HoleRecognition> recognizeHoles(const kernel::TopologyIndex& topology, const std::vector<modeling::ThreadInfo>& threads,
                                       const views::ViewFrame& frame, const HoleRecognitionOptions& options = {});

// Способ обозначения: по отверстиям (A1, A2 … — буква типоразмера и номер внутри типоразмера,
// таблица с координатами) или по типоразмерам (A, B, C … — строка на типоразмер с количеством).
enum class HoleMarking { PerHole, ByType };
const char* toString(HoleMarking marking) noexcept;

// Таблица отверстий на виде.
struct HoleTableDef {
    std::string id;
    std::string view;
    // Грань входа (имя из истории операций + сигнатура); пусто — все грани, обращённые к
    // наблюдателю.
    std::optional<modeling::TopoReference> face;
    HoleMarking marking = HoleMarking::PerHole;
    // База координат: вершина или центр окружности модели (точка привязки размера); пусто —
    // левый нижний угол граней отверстий на виде. originShift — сдвиг базы в координатах вида, мм.
    std::optional<Anchor> origin;
    Point2 originShift{0.0, 0.0};
    std::string threadTolerance = "6H";
    int decimals = 2;
    bool marks = true;  // метки у отверстий на виде
};

struct HoleTableRowData {
    std::string mark;        // «A1», «A»
    std::size_t type = 0;    // индекс типоразмера
    std::size_t hole = 0;    // индекс отверстия (PerHole); у ByType — первого отверстия типа
    double x = 0.0, y = 0.0;  // от базы, мм (PerHole)
    std::string description;
    std::size_t count = 1;    // количество в типоразмере
};

struct HoleTable {
    std::vector<HoleInfo> holes;       // в порядке строк таблицы (по типоразмерам, затем по координатам)
    std::vector<std::string> marks;    // метка каждого отверстия (по holes)
    std::vector<std::size_t> typeOf;   // типоразмер каждого отверстия (по holes)
    std::vector<std::string> typeMarks;  // «A», «B», … по типоразмерам
    std::vector<std::string> typeDescriptions;
    std::vector<std::size_t> typeCounts;
    std::vector<HoleTableRowData> rows;
    Point2 origin;                     // база на виде (мм модели)
    HoleMarking marking = HoleMarking::PerHole;
    TableSpec spec;                    // готовая таблица
};

// Таблица по распознанным отверстиям: origin — база на виде (координаты вида). Отверстия
// группируются по описанию в типоразмеры в порядке первой встречи при обходе по координатам (x, затем y).
// Ошибка InvalidInput — нет отверстий.
Result<HoleTable> buildHoleTable(const HoleRecognition& recognition, HoleMarking marking, Point2 origin, int decimals = 2);

// Левый нижний угол граней отверстий на виде (база по умолчанию).
Point2 defaultHoleOrigin(const HoleRecognition& recognition, const kernel::TopologyIndex& topology, const views::ViewFrame& frame);

// Метки у отверстий на виде: тонкая линия-выноска под 45° от окружности входа и надпись (h = 3,5)
// на слое SYMBOLS; для цековки и зенковки — от окружности головки. Возвращает центры надписей на
// листе по table.holes.
Result<std::vector<Point2>> renderHoleMarks(Drawing& drawing, const views::SheetView& view, const HoleTable& table,
                                            const views::RenderOptions& options = {}, const TextMetrics* font = nullptr);

// Упрощённое обозначение одинаковых отверстий (ГОСТ 2.318, ГОСТ 2.307): одна выносная надпись на группу
// «N отв. ⌀6,6» вместо размера каждого отверстия. Группа — отверстия с одним описанием; сквозное
// отверстие в надписи без слова «сквозное» (так принято по умолчанию), N = 1 — без «N отв.».
struct SimplifiedHoleNote {
    std::string text;                  // «2 отв. ⌀6,6»
    std::size_t count = 0;             // отверстий в группе
    std::vector<std::size_t> holes;    // индексы в HoleRecognition::holes, в порядке распознавания
};

// Группы в порядке первой встречи. Нет отверстий — пустой список.
std::vector<SimplifiedHoleNote> simplifiedHoleNotes(const HoleRecognition& recognition);

// Выводит надписи: выноска под 45° от окружности первого отверстия группы, полка с надписью
// (h = 3,5) на слое SYMBOLS; несколько групп — каждая от своего отверстия. Возвращает центры надписей
// на листе по группам simplifiedHoleNotes.
Result<std::vector<Point2>> renderSimplifiedHoleNotes(Drawing& drawing, const views::SheetView& view,
                                                      const HoleRecognition& recognition,
                                                      const views::RenderOptions& options = {},
                                                      const TextMetrics* font = nullptr);

}  // namespace bendcore::drawing_v2::annotations
