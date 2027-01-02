#pragma once

// Размещение видов на листе (ГОСТ 2.302 — масштабы, ГОСТ 2.305 — проекционная связь),
// вывод в модель чертежа с типами линий ГОСТ 2.303, штриховка ГОСТ 2.306, осевые линии и
// центровые метки, обозначения разрезов, видов и выносных элементов.

#include <bendcore/drawing_v2/sections.hpp>
#include <bendcore/drawing_v2/text_font.hpp>

#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace bendcore::drawing_v2::views {

// --- Масштабы ГОСТ 2.302-68, п. 2 ---
struct ScaleRatio {
    int num = 1;  // num:den, например 1:2 → {1, 2}, 2:1 → {2, 1}
    int den = 1;
    double value() const { return double(num) / double(den); }
    std::string label() const;  // "1:2", "2,5:1" (запятая — десятичный знак ЕСКД)
};
// Ряд ГОСТ 2.302 в порядке убывания: 100:1 … 1:1000 (2,5 записан как {5, 2}/{2, 5}).
const std::vector<ScaleRatio>& gostScales();
// Наибольший масштаб ряда, при котором габарит w×h (мм модели) помещается в W×H листа.
Result<ScaleRatio> chooseGostScale(double w, double h, double availW, double availH);

// --- Broken and cropped views (docs/drawing/VIEWS.md, "Breaks" and "Cropped view") ---

// Coordinate of the view that a break cuts: X - the break removes the strip from < x < to.
enum class BreakAxis { X, Y };
// Lines drawn on the two edges of a break (an assumption, to be checked against the standard by a person).
enum class ViewBreakStyle { Straight, Wavy, Zigzag };
// Default gap of the picture in a break, mm of the sheet (an assumption).
inline constexpr double kBreakGapDefault = 5.0;
// Most breaks of one view (an assumption).
inline constexpr std::size_t kMaxViewBreaks = 4;
// Extension of the straight and zigzag break lines beyond the outline, mm of the sheet.
inline constexpr double kBreakLineOvershoot = 3.0;

struct ViewBreak {
    BreakAxis axis = BreakAxis::X;
    double from = 0.0, to = 0.0;  // the two break lines, mm of the model in view coordinates, from < to
    ViewBreakStyle style = ViewBreakStyle::Wavy;
    std::optional<double> gap;  // mm of the sheet; empty - kBreakGapDefault
    double gapMm() const { return gap.value_or(kBreakGapDefault); }
};

// Вид на листе: точка вида p → anchor + scale·p (мм листа).
struct SheetView {
    ProjectedView view;
    double scale = 1.0;
    Point2 anchor;
    // Breaks and the crop contour (view coordinates); both empty - the picture is the plain linear one.
    std::vector<ViewBreak> breaks{};
    std::vector<Point2> crop{};

    Point2 toSheet(Point2 p) const {
        if (breaks.empty()) return {anchor.x + scale * p.x, anchor.y + scale * p.y};
        return {anchor.x + scale * mapAxis(BreakAxis::X, p.x), anchor.y + scale * mapAxis(BreakAxis::Y, p.y)};
    }
    // Coordinate after the breaks, mm of the model: a value beyond a break moves towards the origin by (removed - gap / scale),
    // a value inside a removed strip is squeezed into the gap (so that the map is continuous and monotonic).
    double mapAxis(BreakAxis axis, double t) const;
    // Inverse of toSheet (the points of a gap are mapped into the removed strip).
    Point2 fromSheet(Point2 q) const;
    // The point of the view is not drawn: strictly inside a removed strip, or outside the crop contour.
    bool removedByBreak(Point2 p) const;
    bool outsideCrop(Point2 p) const;
    bool hidden(Point2 p) const { return removedByBreak(p) || outsideCrop(p); }
    bool cut() const { return !breaks.empty() || !crop.empty(); }
    // Bounds of what is drawn, view coordinates (the bounds of the view limited by the box of the crop contour).
    Box2 visibleBounds() const;
    Box2 sheetBounds() const;
};

// Проекционная связь: точка привязки дочернего вида, поставленного со стороны side
// родительского вида с зазором gap между габаритами (мм листа), с выравниванием по общей
// оси (Above/Below — по x, LeftOf/RightOf — по y). Масштаб дочернего вида — scale.
Point2 alignedAnchor(const SheetView& parent, const ProjectedView& child, double scale,
                     SheetSide side, double gap);
// The same for a child that has breaks or a crop contour (its anchor is ignored).
Point2 alignedAnchor(const SheetView& parent, const SheetView& child, SheetSide side, double gap);

struct LayoutEntry {
    const ProjectedView* view = nullptr;
    int parent = -1;  // индекс родителя в списке (первый элемент — главный вид, parent = -1)
    SheetSide side = SheetSide::Below;
};
struct Layout {
    ScaleRatio scale;
    std::vector<Point2> anchors;
    Box2 bounds;  // габарит компоновки на листе
};
// Подбирает наибольший масштаб ГОСТ 2.302, при котором связанные виды с зазорами gap
// помещаются в области area, и центрирует компоновку в ней.
Result<Layout> layoutViews(const std::vector<LayoutEntry>& entries, const Box2& area,
                           double gap);

// --- Вывод в Drawing ---
struct RenderOptions {
    bool hidden = true;  // невидимые линии — штриховая (ГОСТ 2.303, табл. 1, п. 4)
    bool smooth = true;  // линии перехода — сплошная тонкая (п. 2)
    std::string visibleLayer = "VISIBLE";
    std::string hiddenLayer = "HIDDEN";
    std::string thinLayer = "THIN";
    std::string centerLayer = "CENTER";
    std::string hatchLayer = "HATCH";
    std::string symbolLayer = "SYMBOLS";
    double centerOvershoot = 3.0;  // выход осевых за контур, мм листа (ГОСТ 2.303: 2…5)
    double letterHeight = 7.0;     // буквы обозначений (ГОСТ 2.305: ≈ 2× цифр размеров 3,5)
    // A1d: the visible outline is drawn solid thin (an overlaid section: GOST 2.305, sect. 7) instead of solid thick.
    bool thinOutline = false;
};

// Создаёт слои вида (если их нет): VISIBLE 7, HIDDEN 1, THIN 3, CENTER 4, HATCH 8, SYMBOLS 2.
Status ensureViewLayers(Drawing& drawing, const RenderOptions& options = {});

// Рёбра вида: видимые резкие и очерковые — SolidThick, линии перехода — SolidThin,
// невидимые — Dashed. Ломаные ребра выводятся Polyline, отрезки — LineSeg, дуги — Arc.
Status renderView(Drawing& drawing, const SheetView& view, const RenderOptions& options = {});

// Шаг штриховки по площади фигуры сечения на листе (ГОСТ 2.306, п. 4: 1…10 мм в
// зависимости от площади): round(√A / 10) до 0,5 мм, в пределах 1…10.
double gostHatchSpacing(double sheetAreaMm2);

// Штриховка одной детали в разрезе: наклон и множитель шага.
struct HatchPattern {
    double angleDeg = 45.0;
    double spacingFactor = 1.0;
    // Manual shift of the pattern along the normal of its lines, mm of the sheet (format v9); 0 - as before.
    double shiftMm = 0.0;
};

// Штриховки деталей разреза (по SectionView::regionOwner): у всех фигур одной детали — одна
// штриховка (ГОСТ 2.306-68, п. 4); у смежных деталей (контуры касаются, допуск tol мм модели) —
// разная: наклон вправо и влево (45° и 135°), затем — другой шаг при том же наклоне (×0,6; ×1,6;
// ×0,4; ×2,2). Раскраска — жадная по графу смежности в порядке номеров деталей. Возвращает
// узор для каждой области.
std::vector<HatchPattern> hatchPatterns(const SectionView& section, double tol = 1e-3);

// Графические обозначения материалов в сечениях — ГОСТ 2.306-68, табл. 1 (ISO 128-50 — общий
// узор; обозначения материалов ISO не устанавливает).
enum class HatchMaterial {
    Metal,     // п. 1 — металлы и твёрдые сплавы: линии под 45°
    NonMetal,  // п. 2 — неметаллические материалы (пластмассы, резина, …): сетка 45° и 135°
    Wood,      // п. 3 — древесина: волнистые линии вдоль волокон
    Glass,     // п. 7 — стекло и другие светопрозрачные материалы: группы коротких штрихов под 45°
    Concrete,  // п. 6 — бетон: точки и мелкие треугольники (щебень)
    Liquid,    // п. 8 — жидкости: горизонтальные штрихи рядами со сдвигом
    // Format v9 (docs/drawing/SECTIONS_LEVEL2.md): the drawings are working assumptions and wait for the check of a person
    // against the table of the standard (docs/qa/HUMAN_VERIFICATION.md).
    Stone,    // natural stone: rows of lines with short vertical joints, the joints of the neighbour rows shifted by half a pitch
    Ceramic,  // ceramics: lines at the pattern angle with short transverse ticks
    Soil,     // soil: rows of short strokes at 45 degrees, the rows shifted
};
const char* toString(HatchMaterial m) noexcept;  // "metal", "nonmetal", "wood", "glass", "concrete", "liquid", "stone", "ceramic", "soil"
std::optional<HatchMaterial> hatchMaterialFromString(std::string_view text) noexcept;

// Обозначение по наименованию материала (ключевые слова по-русски и по-английски, без учёта
// регистра: «полиамид», «капролон», «резина», «PA6», «ABS» — неметалл; «сосна», «фанера», «wood» —
// древесина; «стекло» (кроме органического), «оргстекло», «PMMA», «glass» — стекло; «бетон» —
// бетон; «вода», «масло», «жидкость» — жидкость). Неизвестное наименование и пустое — металл.
// Материалы библиотеки ядра по id/наименованию — document::hatchMaterialOf.
HatchMaterial hatchMaterialByName(std::string_view material);
// True for the materials added by format v9 (stone, ceramic, soil): a file older than v9 has no such names.
bool isSectionsStageMaterial(HatchMaterial m) noexcept;

// Линии обозначения материала в области (контуры в мм листа, внешний и внутренние — по правилу
// чётности, как у Hatch): металл — один Hatch (наклон pattern.angleDeg, шаг spacing); неметалл —
// два Hatch (pattern.angleDeg и +90°; у смежных деталей отличается шаг); остальные — отрезки,
// ломаные и точки, обрезанные по области (элементы-знаки — только целиком внутри области).
// spacing — шаг линий, 1…10 мм (ГОСТ 2.306, п. 4). Пустая область — пустой результат.
struct MaterialHatchGeometry {
    std::vector<Hatch> hatches;
    std::vector<LineSeg> lines;
    std::vector<Polyline> polylines;
    std::vector<Circle> dots;
};
Result<MaterialHatchGeometry> materialHatchGeometry(const std::vector<std::vector<Point2>>& loops, HatchMaterial material,
                                                    const HatchPattern& pattern, double spacing);

// Штриховка фигуры сечения: металл — 45° к рамке (ГОСТ 2.306, табл. 1, п. 1), сплошная
// тонкая; смежные детали разреза сборки — по hatchPatterns. spacing ≤ 0 — по gostHatchSpacing
// суммарной площади (шаг с множителем ограничивается 1…10 мм). materials — обозначение материала
// для каждой области (по SectionView::regions; пусто или короче — металл), materialHatchGeometry.
// Возвращает базовый шаг.
//
// Manual hatching of a region (format v9; SectionHatchItem): overrides[i] applies to section.regions[i] (empty or shorter -
// automatic). The angle, the pitch (1...10 mm, not multiplied by the factor of the pattern), the shift along the normal of the
// lines and the material replace the automatic ones; hatched = false leaves the region without hatching. blackenBelowMm
// (ViewDef::blackenBelow): a region whose width on the sheet is below the threshold is filled instead of hatched
// (thinnestWidth, blackenRegion).
struct RegionHatchOverride {
    std::optional<double> angleDeg;
    std::optional<double> spacing;
    std::optional<double> shift;
    std::optional<HatchMaterial> material;
    bool hatched = true;
    std::string layer;  // empty - RenderOptions::hatchLayer
};
Result<double> renderSectionHatch(Drawing& drawing, const SheetView& view,
                                  const SectionView& section, double spacing = 0.0,
                                  const RenderOptions& options = {},
                                  const std::vector<HatchMaterial>& materials = {},
                                  const std::vector<RegionHatchOverride>& overrides = {},
                                  std::optional<double> blackenBelowMm = std::nullopt);

// --- Blackened narrow sections (views/section_blacken.cpp; format v9) ---
// Width of a region on the sheet: the diameter of the largest circle that fits into the figure (contours in mm of the sheet,
// even-odd rule). The threshold of ViewDef::blackenBelow is compared with it; an error of the search is below 1e-3 mm.
double thinnestWidth(const std::vector<std::vector<Point2>>& sheetLoops);
// Convex parts (triangles) of a region given by contours (even-odd, holes allowed); their areas add up to the area of the region.
Result<std::vector<std::vector<Point2>>> convexParts(const std::vector<std::vector<Point2>>& sheetLoops);
// Distance between two regions on the sheet, mm (0 when the contours touch or cross).
double regionGap(const std::vector<std::vector<Point2>>& a, const std::vector<std::vector<Point2>>& b);
// Minimum gap between the fills of neighbouring narrow sections, mm of the sheet (an assumption, docs/drawing/SECTIONS_LEVEL2.md).
inline constexpr double kBlackenMinGap = 0.8;

// Сплошная волнистая линия вдоль ломаной path (мм листа): синусоида с амплитудой amplitude по
// нормали к ломаной и длиной волны около wavelength (число полуволн округляется, чтобы концы
// лежали на ломаной; замкнутая ломаная — целое число волн). ГОСТ 2.303, табл. 1, п. 3.
Result<Polyline> makeWavyPath(const std::vector<Point2>& path, double amplitude = 1.0, double wavelength = 8.0);

// A1f (format v9): a solid thin line with breaks along the polyline `path` (mm of the sheet): the path itself, and at every break
// (a zigzag of `zigWidth` along the line and `zigHeight` across it, as makeZigzagLine) that replaces the piece of the path.
// The number of breaks is max(1, floor(L / pitch)) for a run of length L (an assumption: one break per `pitch` mm, docs/drawing/
// SECTIONS_LEVEL2.md, section 11.2), they are spread evenly (centres at L (k + 1/2) / count). A run shorter than two breaks'
// width stays a plain polyline. The vertices of the path inside a break are dropped.
Result<Polyline> makeZigzagPath(const std::vector<Point2>& path, double pitch = 30.0, double zigHeight = 5.0, double zigWidth = 4.0);

// Граница местного разреза (SectionView::breakLines) — сплошная волнистая тонкая (ГОСТ 2.303,
// табл. 1, п. 3; ГОСТ 2.305, разд. 6), слой THIN. A1f: with BreakStyle::Zigzag (SectionView::breakStyles) - a line with breaks
// (LineType::SolidThinZigzag, makeZigzagPath).
Status renderBreakLines(Drawing& drawing, const SheetView& view, const SectionView& section,
                        const RenderOptions& options = {}, double amplitude = 1.0,
                        double wavelength = 8.0);

// --- Breaks and crop (views/view_cuts.cpp) ---

// Cuts the entities that drawing holds from index `first` on (the picture of one view, drawn with the linear transform, that is
// with view.breaks and view.crop cleared): first to the crop contour (the contour itself is added as thin solid lines), then to
// the strips of the breaks, moving the parts beyond every break together. Lines, polylines, hatches and fills are divided; a
// circle or an arc is divided by the crop contour, but must not cross a break ("an arc or circle crosses the break"). Texts of
// a removed part are dropped.
Status applyViewCuts(Drawing& drawing, std::size_t first, const SheetView& view, const RenderOptions& options = {});

// The break lines of a view: two per break, across the outline of the visible edges (StraightLine, wavy or zigzag).
Status renderViewBreakLines(Drawing& drawing, const SheetView& view, const RenderOptions& options = {});

// Checks the breaks and the crop contour against the view: at most kMaxViewBreaks, from < to, no overlap of the breaks of one
// axis, inside the bounds, every break removes more than its gap and crosses the outline; the contour has at least 3 points,
// no self-intersection and holds a part of the view. No drawn circle or arc of the view (hidden ones count if `hidden`) may cross
// a removed strip, so that a view which passes can be drawn. The message has no prefix of a sheet or a view.
Status checkViewCuts(const SheetView& view, bool hidden = true);

// The parts of a view edge that a broken or cropped view draws, in view coordinates (the edge itself for other views).
std::vector<Curve2> shownCurves(const SheetView& view, const Curve2& curve);

// Parts of the region given by the loops (even-odd) that lie inside the simple polygon `clip`, as loops (even-odd).
std::vector<std::vector<Point2>> clipLoops(const std::vector<std::vector<Point2>>& loops, const std::vector<Point2>& clip);

// --- Осевые линии и центровые метки ---
struct CenterMark {
    Point2 center;  // координаты вида
    double radius = 0.0;
    // Грань (цилиндр, конус) или ребро (окружность, дуга), по которой найдена метка; у метки по
    // ребру faceIndex = UINT32_MAX.
    std::uint32_t faceIndex = 0;
    std::optional<std::uint32_t> edgeIndex;
    // Элемент кругового массива (CenterGeometry::circles): единичное направление от центра
    // массива — метка изображается радиальной линией, вторую линию даёт осевая окружность.
    std::optional<Point2> radial;
};
struct AxisLine {
    Point2 a, b;  // проекция образующей по оси между торцами, координаты вида
    double radius = 0.0;
    std::uint32_t faceIndex = 0;
};
// Осевая окружность центров кругового массива отверстий (ГОСТ 2.305, п. 4.3; ГОСТ 2.307 —
// размер диаметра окружности центров): центр массива и радиус в координатах вида, метки массива.
struct PitchCircle {
    Point2 center;
    double radius = 0.0;
    std::vector<std::size_t> members;  // индексы CenterGeometry::marks
};
struct CenterGeometry {
    std::vector<CenterMark> marks;
    std::vector<AxisLine> axes;
    std::vector<PitchCircle> circles;
};
// Центровые метки и осевые линии вида:
// - цилиндрические и конические грани: ось ∥ направлению взгляда — центровая метка, ось ⟂ —
//   осевая линия (наклонные оси пропускаются); соосные грани одного радиуса объединяются
//   (у конуса — по оси, радиус наибольший);
// - круговые рёбра (окружности и дуги), плоскость которых ⟂ направлению взгляда, — центровая
//   метка: отверстия и бобышки на торцевом виде, дуги контура (пазы, скругления);
// элемент учитывается, если суммарный угловой охват (у ребра — дуг одной окружности) ≥ minSweepRad
// (по умолчанию π: метка ставится у дуг не меньше 180°, у скруглений с охватом < 180° — нет).
// Метки с совпадающим центром — одна, по наибольшему радиусу (зенковка, ступень, фланец с
// отверстием). Круговой массив: ≥ 3 метки на одном расстоянии d от центра другой метки (d больше
// их радиуса) — осевая окружность радиуса d (circles), метки массива получают radial.
Result<CenterGeometry> findCenterGeometry(const kernel::Shape& shape, const ViewFrame& frame,
                                          double minSweepRad = 3.141592653589793);

// Штрихпунктирная тонкая (ГОСТ 2.303, табл. 1, п. 5), выход за контур overshoot (2…5 мм).
// Центровые линии строятся от центра двумя половинами — пересекаются штрихами; вылет
// подбирается в 2…5 мм так, чтобы линия кончалась штрихом. Окружность диаметром на листе
// < 12 мм — сплошные тонкие (ГОСТ 2.303, требования к линиям, пп. 5–7). Метка элемента
// кругового массива — радиальная линия через центр отверстия (выход 2…5 мм за контур);
// осевая окружность центров — штрихпунктирная тонкая окружность (сплошная тонкая при диаметре
// на листе < 12 мм).
Status renderCenterLines(Drawing& drawing, const SheetView& view, const CenterGeometry& g,
                         const RenderOptions& options = {});

// A1e: the axis of a half section - the boundary between the half view and the half section (GOST 2.305, sect. 6; not verified):
// a thin chain line along the segment [a, b] (coordinates of the view) that reaches past the picture by the overshoot of centre lines.
Status renderHalfSectionAxis(Drawing& drawing, const SheetView& view, Point2 a, Point2 b, const RenderOptions& options = {});

// --- Manual centre lines (views/center_manual.cpp; GOST 2.303, table 1; GOST 2.305) ---
// Axis midway between two straight view edges (view coordinates, mm of the model). Parallel edges: the middle line
// over the common part of the edges, `radius` = half of the distance between them. Edges that meet: the bisector of the angle
// that contains the edges, from their meeting point over the shorter of the two edges (the corner of two edges seen from
// that point), `radius` = half of that length. Edges that lie on one line or do not overlap: an error.
Result<AxisLine> axisBetweenEdges(const LineSeg& a, const LineSeg& b);
// Axis through two points; `radius` decides the line type as for the automatic axes (a short axis is solid thin).
Result<AxisLine> axisThroughPoints(Point2 a, Point2 b, double radius);
// Centre circle through three or more centres (the circle through the first three non-collinear ones; the others must lie
// on it within 1e-5 of the radius). The result has no members.
Result<PitchCircle> pitchCircleThrough(const std::vector<Point2>& centers);
// Removes the automatic marks and axes made by the faces `faces` or by the edges `edges` (indices of the topology of the
// model). A circle of centres that keeps fewer than three marks is removed and its remaining marks become ordinary
// ones. Returns the number of marks and axes removed.
std::size_t suppressCenters(CenterGeometry& g, const std::set<std::uint32_t>& faces, const std::set<std::uint32_t>& edges);
// The automatic centre mark or axis nearest to the point `p` (view coordinates) within `tolerance` (mm of the view),
// as {is a mark, index}; nullopt - nothing near. A mark is measured by its two lines (a radial mark by its one), an axis
// by its segment; `reach` extends the lines of a mark past the contour (mm of the view).
std::optional<std::pair<bool, std::size_t>> nearestCenter(const CenterGeometry& g, Point2 p, double tolerance, double reach);

// --- Region of a view (views/view_regions.cpp; the area hatching of GOST 2.306) ---
// The closed region of a view that contains `seed`: the visible edges (not hidden, not the smooth transition lines) are cut at
// their crossings (arcs and circles are polylines within `sagitta` of the curve), the plane graph is traced into
// faces, and the face with the seed is the smallest closed cycle around the seed; the contours that lie directly
// inside it (holes, islands are not taken) are its inner loops. loops[0] is the outer loop (counter-clockwise), the others are
// holes (clockwise); filling is by the even-odd rule. An error: the seed is on an edge or outside every closed area.
struct ViewRegion {
    std::vector<std::vector<Point2>> loops;
    double area = 0.0;  // outer area minus the holes, mm2 of the view
};
Result<ViewRegion> regionAtPoint(const std::vector<ViewEdge>& edges, Point2 seed, double sagitta);
// Hatching lines of a region given in sheet coordinates (the contours by the even-odd rule): the material mark of GOST 2.306
// (table 1) at the angle `angleDeg` and the pitch `spacing` (1...10 mm); the layer is created when it is missing.
Status renderRegionHatch(Drawing& drawing, const std::vector<std::vector<Point2>>& sheetLoops, HatchMaterial material,
                         double angleDeg, double spacing, const std::string& layer, double shift = 0.0);

// --- Обозначения ---
// Буквы русского алфавита для обозначений без Ё, З, Й, О, Х, Ъ, Ы, Ь (ГОСТ 2.316): index 0 → «А».
std::string designationLetter(int index);

// Надпись над видом (по центру габарита, отступ 5 мм): «А–А», «А (2:1)», «Б».
Status renderViewLabel(Drawing& drawing, const SheetView& view, const std::string& text,
                       const RenderOptions& options = {});

// Знак «повернуто» ГОСТ 2.305-2008 (п. 5.6, рис. 8): дуга окружности 270° диаметром, равным
// высоте букв h, со стрелкой на конце (головка h/2 × h/4), сплошная тонкая; направление стрелки —
// направление поворота (против часовой стрелки при rotationDeg > 0).
struct RotationSignGeometry {
    Arc arc;
    Polyline head;  // замкнутый треугольник
    Point2 center;
};
RotationSignGeometry rotationSignGeometry(Point2 center, double h, bool counterClockwise);

// Надпись дополнительного вида над изображением: буква (и масштаб) по центру габарита, как
// renderViewLabel; повернутый вид (rotationDeg ≠ 0) — знак «повернуто» справа от надписи на
// расстоянии h/2. Возвращает геометрию знака (nullopt — без знака).
Result<std::optional<RotationSignGeometry>> renderAuxiliaryLabel(Drawing& drawing, const SheetView& view,
                                                                 const std::string& text, double rotationDeg,
                                                                 const TextMetrics* font,
                                                                 const RenderOptions& options = {});

// Стрелка направления взгляда дополнительного вида на виде parent (ГОСТ 2.305-2008, п. 5.4;
// размеры — как у стрелок секущей плоскости, разд. 6: стержень 12 мм, головка 5 × 2,5 мм):
// arrow — направление взгляда на листе (единичный вектор, координаты вида parent). Острие — на
// 3 мм вне габарита изображения parent со стороны наблюдателя, стрелка смотрит на изображение
// через его центр; буква — у середины стержня сбоку (выше или правее стрелки), на расстоянии
// полуширины головки + 1,5 мм + 0,75h (буква не заходит на стрелку при любом её наклоне).
struct ViewArrowGeometry {
    LineSeg shaft;
    Polyline head;   // замкнутый треугольник
    Point2 tip;
    Point2 letterPos;  // центр буквы (VAlign::Middle, HAlign::Center)
    Point2 direction;
};
Result<ViewArrowGeometry> viewArrowGeometry(const SheetView& parent, Point2 arrow, double letterHeight = 7.0);
Status renderViewArrow(Drawing& drawing, const ViewArrowGeometry& arrow, const std::string& letter,
                       const RenderOptions& options = {});

// Обозначение секущей плоскости на виде parent (ГОСТ 2.305, разд. 6): разомкнутые
// штрихи длиной strokeLen (8…20 мм) у концов следа вне габарита, стрелки направления
// взгляда на расстоянии 2…3 мм от внешнего конца штриха, буквы у стрелок.
struct SectionMarkGeometry {
    LineSeg strokes[2];
    LineSeg arrowShafts[2];
    Polyline arrowHeads[2];
    Point2 letterPos[2];
};
Result<SectionMarkGeometry> renderCuttingPlaneMark(Drawing& drawing, const SheetView& parent,
                                                   const CuttingPlane& plane,
                                                   const std::string& letter,
                                                   double strokeLen = 12.0,
                                                   const RenderOptions& options = {});

// Обозначение ступенчатого разреза (ГОСТ 2.305, разд. 6: штрихи разомкнутой линии у концов и в
// местах перегибов следа): planes — параллельные плоскости, все перпендикулярны плоскости вида
// parent; на parent след плоскости i действует между серединами соседних плоскостей вдоль следа.
// У концов — штрихи и стрелки как у renderCuttingPlaneMark (по крайним плоскостям); в каждом
// перегибе — штрих strokeLen вдоль следа до угла с каждой стороны и штрих по перемычке между
// следами (длиной перемычки, если она 8…20 мм; длиннее — по штриху от каждого угла; короче —
// 8 мм по середине перемычки). Возвращает число штрихов.
Result<int> renderSteppedPlaneMark(Drawing& drawing, const SheetView& parent,
                                   const std::vector<CuttingPlane>& planes, const std::string& letter,
                                   double strokeLen = 12.0, const RenderOptions& options = {});

// Mark of a broken section or of a section by a plane at an angle (A1c; GOST 2.305-2008, sect. 6; the clause is not verified):
// `segments` are from brokenSectionSegments (coordinates of the marking view `parent`). The ends get what renderCuttingPlaneMark
// gives (stroke outside the bounds of the marking view, arrow of the sight of the end segment, letter); at each bend there is a
// stroke along both adjoining segments, strokeLen long, or half of the segment when that is shorter (not below 8 mm, the limit of an open-line stroke; no steps, unlike
// renderSteppedPlaneMark). Returns the number of the marks made (two ends and two strokes per bend).
Result<int> renderBrokenPlaneMark(Drawing& drawing, const SheetView& parent, const std::vector<BrokenSegment>& segments,
                                  const std::string& letter, double strokeLen = 12.0, const RenderOptions& options = {});

// Centre marks and axes of a broken section: findCenterGeometry of every segment on the remainder of its strip, moved into the common
// picture (SectionSegment::shiftX). Pitch-circle members are renumbered.
Result<CenterGeometry> brokenCenterGeometry(const SectionView& section, double minSweepRad = 3.141592653589793);

// Обозначение выносного элемента на виде parent: окружность сплошной тонкой линией,
// линия-выноска с полкой и буквой (ГОСТ 2.305, разд. 8).
Status renderDetailMark(Drawing& drawing, const SheetView& parent, Point2 center, double radius,
                        const std::string& letter, const RenderOptions& options = {});

// Граница выносного элемента на его изображении — сплошная тонкая окружность
// (ГОСТ 2.303, табл. 1, п. 2: «линии ограничения выносных элементов»).
Status renderDetailBoundary(Drawing& drawing, const SheetView& detail, Point2 center,
                            double radius, const RenderOptions& options = {});

}  // namespace bendcore::drawing_v2::views
