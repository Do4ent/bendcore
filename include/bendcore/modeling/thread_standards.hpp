#pragma once

// Таблицы резьб мастера отверстий (docs/modeling/HOLES.md, этап A4): метрическая ISO 261 /
// ГОСТ 24705 (features.hpp, metricThread), трубная цилиндрическая ГОСТ 6357 (ISO 228-1),
// трубная коническая ГОСТ 6211 (ISO 7-1), коническая дюймовая ГОСТ 6111 (NPT) и метрическая
// коническая ГОСТ 25229. Значения набраны вручную, verified = false; построчная сверка с
// текстом стандарта - задача человека (docs/STANDARDS_VERIFICATION.md). Размер вне ряда -
// Unsupported со списком размеров.

#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/hole_standards.hpp>

#include <string>
#include <vector>

namespace bendcore::modeling {

enum class ThreadFamily {
    Metric,        // ISO 261 / ГОСТ 24705, размер - номинал мм ("10"), шаг - из таблицы
    PipeParallel,  // ГОСТ 6357 (ISO 228-1): G 1/2
    PipeTaper,     // ГОСТ 6211 (ISO 7-1): R/Rc 1/2, конусность 1:16
    InchTaper,     // ГОСТ 6111 (NPT): K 1/2, конусность 1:16
    MetricTaper,   // ГОСТ 25229: MK12x1.5, конусность 1:16
};

const char* toString(ThreadFamily family) noexcept;  // "metric", "pipeG", "pipeTaper", "inchTaper", "metricTaper"
std::optional<ThreadFamily> threadFamilyFromString(const std::string& text) noexcept;
// Стандарт семейства для атрибута «thread.standard»: "ISO 261", "GOST 6357", "GOST 6211",
// "GOST 6111", "GOST 25229".
const char* threadStandardName(ThreadFamily family) noexcept;

// Типоразмер резьбы. Для конической резьбы nominal, pitch, minor и drill относятся к плоскости
// входа (у внутренней резьбы - основная плоскость ГОСТ 6211 / ГОСТ 25229; ГОСТ 6111 - плоскость
// ручного свинчивания E1), taper - изменение диаметра на единицу длины (1/16).
struct ThreadSize {
    ThreadFamily family = ThreadFamily::Metric;
    std::string standard;      // "GOST 6357"
    std::string label;         // размер в таблице: "10", "1/2", "12"
    double nominal = 0.0;      // наружный диаметр d (D), мм
    double pitch = 0.0;        // P, мм
    double minor = 0.0;        // внутренний диаметр d1 (D1) внутренней резьбы, мм
    double drill = 0.0;        // диаметр отверстия под резьбу у входа, мм
    double taper = 0.0;        // 0 - цилиндрическая, 1/16 - коническая
    double gaugeLength = 0.0;  // базорасстояние ГОСТ 6211, мм (0 - не задано)
};

// Таблицы резьб базы (для docs/STANDARDS_VERIFICATION.md и интерфейса).
std::vector<StandardTableInfo> threadStandardTables();

// Размеры семейства по возрастанию. Metric: номиналы из таблицы ISO 261 ("1" ... "48").
std::vector<std::string> threadSizeLabels(ThreadFamily family);
// Типоразмер. Metric: label = "10", pitch = 0 - крупный шаг; прочие семейства: label из
// threadSizeLabels, pitch игнорируется. Ошибка Unsupported перечисляет допустимые размеры.
Result<ThreadSize> threadSize(ThreadFamily family, const std::string& label, double pitch = 0.0);

// Обозначение на чертеже по ГОСТ 2.311 (без поля допуска): M10, M10x1.25, G1/2, Rc1/2 / R1/2,
// K1/2, MK12x1.5; левая резьба - суффикс LH. internal выбирает Rc вместо R у ГОСТ 6211.
std::string threadSizeDesignation(const ThreadSize& size, ThreadHand hand, bool internal);

// ---------------------------------------------------------------- резьбовое отверстие любого стандарта

struct TappedHoleParams {
    ThreadSize size;
    ThreadHand hand = ThreadHand::Right;
    ThreadEnd end = ThreadEnd::Blind;
    double threadLength = 10.0;           // мм; Blind: <= drillDepth; Through: 0 - на всю длину отверстия
    double drillDepth = 0.0;              // мм, Blind: глубина отверстия под резьбу; 0 - threadLength + 3*P
    std::optional<double> drillDiameter;  // диаметр у входа вместо size.drill (свободный ввод)
    bool drillPoint = true;               // конус сверла на дне глухого отверстия
};

// Отверстие под резьбу (цилиндрическое или коническое с конусностью size.taper) и условная
// резьба на его стенке (FeatureResult::threads, атрибуты thread.*). Роли граней инструмента
// (FeatureResult::roles): Wall - стенка с резьбой, Tip - конус сверла, Bottom - плоское дно.
// Коническая резьба: диаметр отверстия убывает с глубиной на size.taper на единицу длины.
Result<FeatureResult> tappedHole(const TopoDS_Shape& target, const TopoDS_Face& face, const gp_Pnt& point,
                                 const TappedHoleParams& params,
                                 const std::optional<gp_Dir>& direction = std::nullopt);

// ---------------------------------------------------------------- косметическая резьба на грани

struct CosmeticThreadParams {
    ThreadSize size;
    ThreadHand hand = ThreadHand::Right;
    double length = 0.0;     // мм вдоль оси от входа; 0 - на всю длину грани
    bool reversed = false;   // вход со стороны большей координаты вдоль оси грани
};

// Условная резьба на цилиндрических (конических у конических семейств) гранях target: наружная
// (грань обращена от оси) или внутренняя (к оси) определяется по ориентации грани. Диаметр
// грани должен лежать между внутренним диаметром и наружным диаметром резьбы (у конической -
// с учётом конусности по длине резьбы). Вход - торец грани с меньшей координатой вдоль оси
// (reversed - с большей); ось поверхности направлена по оси резьбы. Ошибки: InvalidInput
// (грань не из target, не цилиндр / конус, диаметр не подходит резьбе, длина больше грани),
// Unsupported (несоответствие типа грани семейству резьбы).
Result<std::vector<ThreadedFace>> cosmeticThreads(const TopoDS_Shape& target, const std::vector<TopoDS_Face>& faces,
                                                  const CosmeticThreadParams& params);

}  // namespace bendcore::modeling
