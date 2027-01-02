#pragma once

// Обозначение сварных швов на чертеже по ГОСТ 2.312-72 и строки спецификации для списка отрезков рамы
// (docs/modeling/FRAMES.md, этап C2b): линия-выноска со стрелкой на шве и полкой, над полкой (видимый шов) или под
// ней (невидимый) — обозначение стандарта с типом соединения, знак углового шва с катетом и прерывистостью;
// окружность на изломе — шов по замкнутому контуру, флажок — монтажный шов. Нормативные размеры знаков
// ГОСТ 2.312 требуют сверки человеком (docs/STANDARDS_VERIFICATION.md).

#include <bendcore/drawing_v2/annotations.hpp>
#include <bendcore/drawing_v2/specification.hpp>
#include <bendcore/modeling/part_document.hpp>

#include <functional>
#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

struct WeldSymbolSpec {
    std::string standardText;  // «ГОСТ 5264-80-Т1»
    std::string sizeText;      // «4», «4-50Z100»
    bool fillet = true;        // перед катетом — знак углового шва (треугольник)
    bool contour = false;      // замкнутый контур: окружность Ø3,5 на изломе
    bool field = false;        // монтажный шов: флажок на изломе
    bool visible = true;       // видимый шов — надпись над полкой, невидимый — под полкой
};

// Выноска от target (стрелка на шве) через излом knee с полкой от излома в сторону от target. Ошибки: пустой
// текст, излом в точке target.
Result<SymbolGeometry> weldSymbol(Point2 target, Point2 knee, const WeldSymbolSpec& spec, const AnnotationStyle& style = {});

// Обозначения швов списка на виде: projectPoint переводит точку модели в точку листа; выноски расходятся
// вверх вправо ступенями step, чтобы не накладываться. Один шов — одна выноска.
struct WeldMarkLayout {
    double dx = 15.0, dy = 10.0;  // излом относительно точки шва, мм листа
    double step = 8.0;            // сдвиг каждой следующей выноски по вертикали
};
Result<std::vector<SymbolGeometry>> weldMarks(const std::vector<modeling::WeldSeam>& welds,
                                              const std::function<Point2(const gp_Pnt&)>& projectPoint,
                                              const WeldMarkLayout& layout = {}, const AnnotationStyle& style = {});

// Строки спецификации (раздел «Детали») для списка отрезков: профиль «Сортамент типоразмер L=длина», заглушки,
// косынки и накладки «Заглушка 40x40x3 t=5»; позиции с firstPosition.
std::vector<SpecItem> cutListSpecItems(const std::vector<modeling::CutListRow>& rows, int firstPosition = 1);

}  // namespace bendcore::drawing_v2::annotations
