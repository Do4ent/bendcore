#pragma once

// Граничная операция (B3, docs/modeling/LOFT_BOUNDARY.md): поверхность или тело по сети кривых в
// двух направлениях либо по замкнутому контуру из N кривых с условиями G0/G1/G2 к смежным граням.

#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/features.hpp>

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>

#include <vector>

namespace bendcore::modeling {

// Непрерывность с смежной гранью вдоль кривой.
enum class BoundaryContinuity {
    G0,  // общая граница
    G1,  // касание: нормали поверхности и грани совпадают вдоль кривой
    G2,  // касание и кривизна (только MakeFilling: контур из N кривых или один участок 2x2)
};

// Кривая граничной операции: цепочка рёбер или проволока (кривая в порядке обхода).
struct BoundaryCurve {
    TopoDS_Shape curve;  // Wire или Edge
    BoundaryContinuity continuity = BoundaryContinuity::G0;
    TopoDS_Face support;  // смежная грань для G1 и G2 (кривая лежит на ней)
};

enum class BoundaryLayout {
    // Сеть: направление 1 — кривые dir1 (>= 2), направление 2 — dir2 (0 или >= 2). Каждая кривая
    // направления 2 пересекает каждую кривую направления 1 (в пределах допуска касания).
    // Результат — Кунс-поверхность на каждом ячейке сети. Если все кривые dir1 замкнуты —
    // труба: ячейки обходят замкнутые контуры циклически.
    Network,
    // Контур: dir1 — замкнутая цепочка N >= 3 кривых, dir2 — внутренние ограничения (кривые,
    // через которые должна пройти поверхность, C0). BRepOffsetAPI_MakeFilling.
    Loop,
};

enum class BoundaryResult {
    Surface,  // свободные грани (поверхностный результат)
    Solid,    // замкнутая оболочка из поверхностей и плоских торцов; иначе диагностированная ошибка
};

struct BoundaryParams {
    FeatureMode mode = FeatureMode::NewBody;  // для результата Solid: слияние с целью / вычитание
    BoundaryLayout layout = BoundaryLayout::Network;
    BoundaryResult result = BoundaryResult::Surface;
    std::vector<BoundaryCurve> dir1;
    std::vector<BoundaryCurve> dir2;
    double tolerance = 1e-6;  // относительный допуск сборки (к размеру кривых)
};

// Граничная операция. Результат Surface: shape — цель (если есть) и новые грани в одном составе,
// tool — только новые грани. Результат Solid: тело, применённое к цели как Boss/Cut/NewBody.
// Ошибки: InvalidInput — входные кривые не образуют сеть/контур; Unsupported — комбинация не
// поддержана (G2 в сети больше одного участка, Solid с открытой поверхностью); OperationFailed —
// ядро не построило поверхность.
Result<FeatureResult> boundary(const TopoDS_Shape& target, const BoundaryParams& params);

}  // namespace bendcore::modeling
