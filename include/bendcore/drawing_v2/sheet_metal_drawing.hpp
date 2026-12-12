#pragma once

// Вид «Развёртка» листовой детали (ГОСТ 2.109 — чертёж детали из листа: развёртка, линии сгиба; ГОСТ 2.303,
// табл. 1, п. 9; ГОСТ 2.305 — надпись над видом): плоский образец из узла развёртки детали
// (modeling::documentFlatPattern), линии сгиба — тонкая штрихпунктирная с двумя точками, выноски с
// номерами гибов и таблица гибов. Документация — docs/drawing/SHEET_METAL_VIEWS.md.
//
// Вид строится как проекция развёрнутого тела (пластина толщины s) на плоскость развёртки: контур
// и отверстия — рёбра HLR, линии сгиба — отрезки в координатах вида (ViewFrame::project).

#include <bendcore/drawing_v2/sheet_tables.hpp>
#include <bendcore/drawing_v2/view_sheet.hpp>
#include <bendcore/drawing_v2/views.hpp>
#include <bendcore/modeling/sheet_document.hpp>

#include <string>
#include <vector>

namespace bendcore::drawing_v2::annotations {

// Ориентация вида «Развёртка»: rotationDeg — поворот изображения против часовой стрелки (0, 90,
// 180, 270); flip — вид со стороны B листа (сторона A развёртки — та, на которую смотрит
// наблюдатель при flip = false); изображение при этом зеркально отражено относительно оси X
// развёртки, направление гибов «вверх/вниз» меняется на обратное.
struct FlatOrientation {
    int rotationDeg = 0;
    bool flip = false;
};

// Ориентация кадра вида по плоскости развёртки (frame развёртки: Z — к наблюдателю со стороны A).
// Ошибка InvalidInput — поворот не кратен 90°.
Result<views::ViewFrame> flatPatternFrame(const modeling::FlatPattern& pattern, const FlatOrientation& orientation = {});

// Линия сгиба в координатах вида (мм модели, ViewFrame::project).
struct FlatBendLine {
    int number = 0;         // номер гиба в таблице: 1, 2, … по порядку обхода от неподвижной грани
    std::string id;         // «B1», … (modeling::BendLine::id)
    Point2 a, b;            // концы осевой линии зоны гиба
    bool up = true;         // гиб к наблюдателю (с учётом flip)
    double angleDeg = 0.0;  // угол гиба
    double innerRadius = 0.0;
    double kFactor = 0.0;
    double allowance = 0.0;  // BA = π(R + K·s)·α/180, мм
    double deduction = 0.0;  // BD, мм
    double length = 0.0;     // длина линии гиба, мм
};

// Линии сгиба развёртки на виде с кадром frame. flip — как в FlatOrientation.
std::vector<FlatBendLine> flatBendLines(const modeling::FlatPattern& pattern, const views::ViewFrame& frame, bool flip);

// Строки таблицы гибов (ГОСТ 2.109 — таблица гибов на чертеже развёртки): №, направление
// («Вверх»/«Вниз»), угол, внутренний радиус, длина линии сгиба, K-фактор, припуск BA.
// Числа — ЕСКД (десятичная запятая): угол — формат «90°», радиус и длина — 0,01 мм, K — 0,001,
// припуск — 0,01 мм.
TableSpec bendTableSpec(const std::vector<FlatBendLine>& bends);

// Вывод линий сгиба на лист: сплошная тонкая штрихпунктирная с двумя точками (ГОСТ 2.303, п. 9)
// на слое BEND от конца до конца осевой линии зоны гиба + выноска номера (линия-выноска ГОСТ 2.316
// с точкой на линии сгиба у её начала, полка и номер h = 3,5): номера нечётных гибов — у начала
// линии, чётных — у конца, наружу от изображения вдоль линии на 6 мм листа. Возвращает точки
// номеров на листе (центры надписей) по порядку bends.
struct BendLeaderGeometry {
    Point2 dot;    // точка выноски на линии сгиба (лист)
    Point2 elbow;  // конец наклонной части
    Point2 shelfEnd;
    Point2 label;  // центр номера
};
Result<std::vector<BendLeaderGeometry>> renderBendLines(Drawing& drawing, const views::SheetView& view,
                                                        const std::vector<FlatBendLine>& bends,
                                                        const views::RenderOptions& options = {},
                                                        const TextMetrics* font = nullptr);

// Надпись над видом «Развёртка» со знаком «развёрнуто» (ГОСТ 2.305, п. 5.6 — знак как у
// «повёрнуто»), масштаб в скобках, если отличается от масштаба листа.
std::string flatViewLabel(const std::string& scaleLabel, bool scaleDiffers);

}  // namespace bendcore::drawing_v2::annotations
