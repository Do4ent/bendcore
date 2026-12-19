#pragma once

// Проверка пересечений деталей сборки (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 6):
// предварительный отбор пар по габаритам (Bnd_Box, сортировка и проход по оси X), затем по
// габаритам граней; крупные детали разрезаются сеткой на куски, и пара считается только по
// кускам рядом с другой деталью. Объём пересечения — kernel::booleanOp(Common), касание —
// нулевой объём при расстоянии BRepExtrema_DistShapeShape не больше contactTolerance.

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/kernel/boolean.hpp>

#include <cstddef>
#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

// Interference — объём пересечения больше допуска; Touching — нулевой объём, расстояние не больше
// допуска касания. Классы уровня 2 (docs/assembly/ANALYSIS.md, раздел 4) появляются только при
// включённых опциях: FastenerThread — пересечение крепежа с резьбовым отверстием (кольцо между
// диаметром отверстия и номинальным диаметром стержня), не ошибка; CoincidentFaces — касание,
// при котором грани деталей совпадают на площади (общая плоскость, цилиндр, сфера).
enum class ContactKind { Interference, Touching, FastenerThread, CoincidentFaces };

const char* toString(ContactKind kind) noexcept;

struct InterferenceOptions {
    double volumeTolerance = 1e-6;   // мм³: объём не больше — не пересечение
    double contactTolerance = 1e-6;  // мм: расстояние не больше — касание
    bool reportTouching = true;
    // Проверять пары деталей внутри одного вхождения верхнего уровня (подсборки).
    bool includeSameTopLevel = true;
    // Пары на потоках пула OCCT (OSD_ThreadPool::DefaultPool()), каждый поток — по своим копиям
    // деталей; отчёт тот же, что при false (последовательно, в вызывающем потоке, без копий).
    bool parallelPairs = true;
    // ---- уровень 2 (docs/assembly/ANALYSIS.md, раздел 4)
    // Крепёж в отверстиях: пара «стандартное изделие — деталь» с объёмом, лежащим целиком в
    // кольце между радиусом отверстия (соосного оси стержня) и радиусом стержня и с глубиной
    // резьбы не больше threadDepthRatio·радиус стержня, получает вид FastenerThread и не входит
    // в totalVolume. Стандартное изделие — PlacedOccurrence::fastener или определение из
    // fastenerDefinitions.
    bool fastenerFilter = false;
    double threadDepthRatio = 0.3;
    double threadAxisTolerance = 1e-3;  // мм: допустимое смещение оси отверстия от оси стержня
    std::vector<DefinitionId> fastenerDefinitions;
    // Касание с совпадающими гранями — вид CoincidentFaces (площадь не меньше coincidentAreaTolerance).
    bool separateCoincidentFaces = false;
    double coincidentAreaTolerance = 1e-6;  // мм²
    // Порядок пар в отчёте: по умолчанию — порядок кандидатов; иначе пересечения по убыванию
    // объёма, затем резьбовые по убыванию объёма, совпадающие грани по убыванию площади, касания.
    bool sortByVolume = false;
    kernel::BooleanOptions boolean = defaultBooleanOptions();

    static kernel::BooleanOptions defaultBooleanOptions() {
        kernel::BooleanOptions o;
        o.checkInputs = false;
        o.simplifyResult = false;
        return o;
    }
};

struct InterferencePair {
    std::size_t a = 0;  // индексы в InterferenceReport::parts
    std::size_t b = 0;
    ContactKind kind = ContactKind::Interference;
    double volume = 0.0;    // мм³
    double distance = 0.0;  // мм (0 при пересечении)
    double coincidentArea = 0.0;  // мм²: площадь совпадающих граней (только CoincidentFaces)
};

struct InterferenceReport {
    std::vector<PlacedOccurrence> parts;
    std::vector<InterferencePair> pairs;
    std::size_t totalPairs = 0;      // n(n−1)/2 (с учётом includeSameTopLevel)
    std::size_t candidatePairs = 0;  // прошли отбор по габаритам
    double totalVolume = 0.0;  // только пары Interference
    double fastenerVolume = 0.0;  // объём резьбовых пересечений (FastenerThread)
};

// Ошибки: InvalidInput (параметры), ошибки развёртки документа и booleanOp.
kernel::Result<InterferenceReport> checkInterference(const AssemblyDocument& document,
                                                     const InterferenceOptions& options = {});

// То же для готового списка деталей в мировой СК.
kernel::Result<InterferenceReport> checkInterference(std::vector<PlacedOccurrence> parts,
                                                     const InterferenceOptions& options = {});

}  // namespace bendcore::assembly_v2
