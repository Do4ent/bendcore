#pragma once

// Подложка листа чертежа: геометрия, импортированная из DXF (чертёж-образец, контур от
// поставщика, старый чертёж из другой системы), лежит на листе тонкими линиями на своём слое и
// выводится вместе с листом во все форматы экспорта. Подложка — часть определения листа
// (SheetDef::underlays): хранится в файле чертежа в миллиметрах DXF, на лист переносится
// сдвигом position и масштабом scale. Документация — docs/drawing/DXF_IMPORT.md, «Подложка листа
// чертежа», и docs/drawing/DRAWING_DOCUMENT.md, «Подложка DXF».

#include <bendcore/drawing_v2/model.hpp>
#include <bendcore/drawing_v2/text_font.hpp>
#include <bendcore/drawing_v2/title_block.hpp>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace bendcore::drawing_v2::document {

// Слой подложки в листе: ACI 8 (серый), отдельно от слоёв видов и аннотаций.
inline constexpr const char* kUnderlayLayer = "UNDERLAY";

struct UnderlayItem {
    std::string id;
    std::string source;      // имя исходного файла (справочно, в окне свойств)
    Point2 position{0, 0};   // точка листа, в которую переходит начало координат DXF, мм
    double scale = 1.0;      // мм листа на 1 мм DXF (> 0)
    // Примитивы в мм DXF: LineSeg, Arc, Circle, Polyline, Text (высота — высота из DXF, мм; на
    // листе — ближайшая высота ряда ГОСТ 2.304 к scale·height). Entity::layer — имя слоя DXF
    // (справочно), Entity::lineType — тонкая линия по типу линии DXF (underlayLineType).
    std::vector<Entity> entities;
};

// Тип линии подложки по имени типа линии DXF (без учёта регистра): CONTINUOUS и прочие —
// сплошная тонкая; содержит DASHDOT/CENTER — штрихпунктирная тонкая; PHANTOM/DIVIDE — с двумя
// точками; DASH/HIDDEN — штриховая (ГОСТ 2.303, табл. 1: линии 2, 4, 5, 9).
LineType underlayLineType(std::string_view dxfLinetype);

struct UnderlayImportOptions {
    std::string id = "U1";
    std::string source;
    // Миллиметров в единице чертежа DXF, если в файле нет $INSUNITS (или чтобы переопределить):
    // пусто — по $INSUNITS, без единиц — миллиметры с предупреждением.
    std::optional<double> unitMm;
    // Слои DXF, которые берутся в подложку; пусто — все видимые (не замороженные, не выключенные).
    std::set<std::string> layers;
    double tolerance = 0.01;  // отклонение ломаной от сплайна, мм DXF
};

struct UnderlayImport {
    UnderlayItem item;  // position = 0, scale = 1
    // Прочитано по видам: "LINE", "ARC", "CIRCLE", "POLYLINE", "SPLINE", "TEXT".
    std::map<std::string, int> counts;
    // Не взято: примитивы, которые не читает bendcore_dxf (Document::skipped), а также
    // "paper space", "layer off" (слой заморожен, выключен или не выбран), "empty text".
    std::map<std::string, int> skipped;
    std::vector<std::string> warnings;
    std::optional<Rect> bounds;  // габарит примитивов в мм DXF; пусто — нечего взять
};

// Разбор DXF и перенос примитивов пространства модели в подложку. Ошибки: ParseError и
// Unsupported — от parseDxf; InvalidInput — неверные id, unitMm, tolerance; в файле нет
// примитивов, которые можно взять.
kernel::Result<UnderlayImport> underlayFromDxf(std::string_view dxfText, const UnderlayImportOptions& options);

// Габарит примитивов подложки в мм DXF (дуги — по крайним точкам); пусто — нет примитивов.
std::optional<Rect> underlayBounds(const UnderlayItem& item);

// Положение, при котором габарит bounds, умноженный на scale, стоит по центру прямоугольника
// area листа.
Point2 centeredUnderlayPosition(const Rect& bounds, double scale, const Rect& area);

// Примитивы подложки на листе (слой kUnderlayLayer создаётся при необходимости): координаты —
// position + scale·p, высоты текстов — ряд ГОСТ 2.304, знаки, которых нет в шрифте metrics, —
// «?» (metrics == nullptr — без проверки).
Status addUnderlay(Drawing& d, const UnderlayItem& item, const TextMetrics* metrics);

}  // namespace bendcore::drawing_v2::document
