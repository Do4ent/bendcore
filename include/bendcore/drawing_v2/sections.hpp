#pragma once

// Разрезы, сечения и выносные элементы (фаза 4, п. 3; ГОСТ 2.305-2008, разделы 6–8):
// полный разрез одной плоскостью, ступенчатый (несколько параллельных плоскостей), местный
// (замкнутая область на виде и глубина), условности разрезов сборок (детали, которые не
// рассекаются, — ГОСТ 2.305, разд. 9; ГОСТ 2.109), разная штриховка смежных деталей (ГОСТ 2.306).

#include <bendcore/drawing_v2/views.hpp>

namespace bendcore::drawing_v2::views {

// Секущая плоскость: точка и направление взгляда sight (от наблюдателя к модели, по
// стрелкам обозначения). Удаляется часть модели между наблюдателем и плоскостью:
// {x : (x − point)·sight < 0}.
struct CuttingPlane {
    Vec3 point;
    Vec3 sight{0, 1, 0};
};

enum class SectionKind {
    Cut,    // разрез: фигура сечения и всё, что за плоскостью (ГОСТ 2.305, разд. 6)
    Slice,  // сечение: только фигура в секущей плоскости (ГОСТ 2.305, разд. 7)
};

// The line that bounds a local section (A1f, format v9): a solid thin wavy line (GOST 2.303, table 1) or a solid thin line with
// breaks (zigzag; the clause is not verified, docs/drawing/SECTIONS_LEVEL2.md, section 11).
enum class BreakStyle {
    Wavy,
    Zigzag,
};

// A region of a section split into the hatched part and the unhatched parts (ribs, thin walls): contours in view coordinates,
// one contour list (even-odd) per piece.
struct RegionSplit {
    std::size_t region = 0;
    std::vector<std::vector<std::vector<Point2>>> hatched;
    std::vector<std::vector<std::vector<Point2>>> unhatched;
    double unhatchedArea = 0.0;
};

// A1c (format v9): one segment of a broken section - the part of the model that the plane of this segment cuts, its view frame and
// the shift that moved its image into the common picture (`x_common = x_segment + shiftX`; the vertical coordinate is shared).
struct SectionSegment {
    kernel::Shape remaining;  // what is left of the model in the strip of the segment (for centre lines)
    ViewFrame frame;
    double shiftX = 0.0;
};

struct SectionView {
    ProjectedView view;  // рёбра в системе координат вида; привязка — к исходной форме
    // Контуры фигуры сечения в координатах вида (по одному списку контуров на грань сечения;
    // внешний и внутренние контуры — по правилу чётности, как в Hatch).
    std::vector<std::vector<std::vector<Point2>>> regions;
    // Для каждой области — номер детали (дочерней формы компаунда при SectionParts::perChild),
    // которой принадлежит грань сечения; 0 — форма рассекается как одна деталь.
    std::vector<int> regionOwner;
    double sectionArea = 0.0;  // площадь фигуры сечения, мм² модели (BRepGProp)
    kernel::Shape remaining;   // оставшаяся часть модели (для осевых линий)
    // Местный разрез: участки границы области, под которыми есть материал (там, где граница
    // пересекает модель), — ломаные в координатах вида; выводятся сплошной волнистой линией
    // (ГОСТ 2.303, табл. 1, п. 3). Замкнутый участок — первая точка повторена в конце.
    std::vector<std::vector<Point2>> breakLines;
    // A1f: the style of every line of breakLines (empty or shorter - wavy).
    std::vector<BreakStyle> breakStyles;
    // A1f (cutaway in an axonometric view): the angle of the hatching of region i on the view, degrees (empty or nullopt - automatic).
    std::vector<std::optional<double>> regionAngleDeg;
    // W2-4 (cutaway): |normal . toward| of the face of region i where the face is foreshortened on the view (empty - every region
    // is seen in its true size). The area of a contour in `regions` divided by it is the area of the face in the model.
    std::vector<double> regionForeshortening;
    // A1b (format v9): parts of the regions that are not hatched - ribs and thin walls in a longitudinal section (see
    // splitRibRegions). Set by the document after the conventions of assemblies have changed `regions`; indices refer to it.
    std::vector<RegionSplit> splits;
    // A1c: the segments of a broken section (empty for the other sections); `view`, `regions` and `breakLines` are already in
    // the common (unfolded) coordinates of the first segment, `remaining` is the remainder of the first segment.
    std::vector<SectionSegment> segments;
    double unhatchedAreaMm2 = 0.0;  // total area of the unhatched parts, mm2 of the model
    // Area of the hatched figure, mm2 of the model: sectionArea without the ribs and thin walls left unhatched.
    double hatchedAreaMm2() const { return sectionArea - unhatchedAreaMm2; }
};

// Result of splitRibRegions: the splits, the lines where a rib meets the hatched part (class SectionCut, to be added to the view:
// the boundary of the hatched part stays a visible line), and the number of rib faces that took part.
struct RibSplitResult {
    std::vector<RegionSplit> splits;
    std::vector<ViewEdge> boundary;
    double unhatchedArea = 0.0;
    std::size_t ribFaces = 0;
};

// Longitudinal section: the figure of a rib or a thin wall is not hatched (GOST 2.305-2008, sect. 6; the clause is not verified, see
// docs/STANDARDS_VERIFICATION.md). sideFaces are the indices (kernel::TopologyIndex of `shape`) of the side faces of ribs and
// thin walls. A face counts when it is planar, parallel to the section plane (|n x toward| <= parallelTolerance, the threshold
// of the axial rule of assemblies) and some plane of planePoints passes between it and the parallel face that faces it (the
// nearest planar face with the opposite normal and an overlapping projection): the plane cuts the wall lengthwise. The part
// of each region inside the projected outline of such a face is unhatched; the rest stays hatched. Faces that do not
// qualify are ignored (a cross section hatches the whole figure).
Result<RibSplitResult> splitRibRegions(const SectionView& section, const kernel::Shape& shape, const ViewFrame& frame,
                                       const std::vector<Vec3>& planePoints, const std::vector<std::uint32_t>& sideFaces,
                                       double curveDeflection = 0.01, double parallelTolerance = 0.1);

// Разрез сборки (ГОСТ 2.305-2008, разд. 9; ГОСТ 2.109-73; ISO 128-50): детали,
// которые в разрезе показываются нерассечёнными. perChild — дочерние формы компаунда
// (TopoDS_Iterator, порядок развёртки сборки) — отдельные детали: фигура сечения каждой получает
// свой номер (regionOwner) и свою штриховку; keepWhole[i] — дочерняя форма i не рассекается
// (крепёж, валы, оси при продольном разрезе, шарики). Пустой keepWhole — рассекаются все.
struct SectionParts {
    bool perChild = false;
    std::vector<bool> keepWhole;
};

// Полный разрез/сечение одной плоскостью. Плоскость вида должна быть параллельна секущей
// плоскости (frame.toward = −sight, допуск 1e-9), иначе InvalidInput. Плоскость, не
// пересекающая модель, — InvalidInput. Отрезание — BRepAlgoAPI_Cut ящиком со стороны
// наблюдателя; фигура сечения — грани результата, лежащие в секущей плоскости.
Result<SectionView> sectionShape(const kernel::Shape& shape, const ViewFrame& frame,
                                 const CuttingPlane& plane, SectionKind kind = SectionKind::Cut,
                                 const HlrOptions& options = {}, const SectionParts& parts = {});

// Ступенчатый разрез (ГОСТ 2.305-2008, разд. 6 — сложный разрез из параллельных плоскостей):
// плоскости проходят через planePoints, все параллельны плоскости вида (взгляд −frame.toward).
// stepAxis — направление в плоскости вида, вдоль которого плоскости сменяют друг друга (след
// ступенчатой линии на виде обозначения): точки упорядочиваются по stepAxis, плоскость i
// действует в полосе между серединами соседних точек, крайние — до бесконечности. По ГОСТ 2.305
// разрез изображается совмещённым в одну плоскость: линии уступов (стенки между плоскостями) не
// изображаются, фигуры сечения соседних плоскостей штрихуются как одна. Ошибки InvalidInput: меньше
// двух точек, stepAxis не перпендикулярен направлению взгляда, две точки в одной полосе
// (совпадают по stepAxis), плоскости не пересекают модель.
Result<SectionView> steppedSectionShape(const kernel::Shape& shape, const ViewFrame& frame,
                                        const std::vector<Vec3>& planePoints, Vec3 stepAxis,
                                        SectionKind kind = SectionKind::Cut,
                                        const HlrOptions& options = {},
                                        const SectionParts& parts = {});

// Broken section and a section by a plane at an angle (A1c, format v9; GOST 2.305-2008, sect. 6; the clause is not verified, see
// docs/STANDARDS_VERIFICATION.md). The cutting line is a polyline `path` in the coordinates of the marking view `mark` (mm of the
// model); it is the trace of vertical planes - planes parallel to `mark.toward` - one per segment. Two points: one plane at any
// angle to the axes of the marking view; three or more: a broken section. With `flip` the path is walked from the last point to the
// first, so the sight is the opposite one.
//
// Segment i looks along sight = mark.toward x direction (the viewer stands on the left of the walk seen from the marking view
// when the view is looked at from the front), its view has `right` = the direction of the segment and `up` = mark.toward, so the
// vertical of the pictures of all segments is the same. The plane of a segment works in the strip between the bisector planes
// of the neighbouring bends (perpendicular to the marking view, through the bend, along the mean of the two directions); the first and
// the last strip are open. Every strip is cut and projected on its own (the model outside the strip does not appear, the walls of
// the strip are not drawn), then the pictures are joined: the part of segment i is moved along `right` by the lengths of the
// previous segments - the turn of the plane round the axis of the bend is a shift in the picture. Edges keep their references
// to the model (indices of the source shape), the figures of the segments are separate regions (hatched alike).
struct BrokenSegment {
    Point2 from, to;   // the ends of the segment in the coordinates of the marking view (mm of the model)
    Vec3 direction;    // unit direction of the segment in space
    Vec3 sight;        // direction of looking (from the viewer to the model)
    ViewFrame frame;   // frame of the view of the segment
    double length = 0.0;
    double offset = 0.0;  // total length of the previous segments
};

// The segments of a path. Errors (InvalidInput): fewer than two points, a point that is not finite, coincident neighbouring
// points, a turn back (the directions of neighbouring segments sum to less than 0.1).
Result<std::vector<BrokenSegment>> brokenSectionSegments(const ViewFrame& mark, const std::vector<Point2>& path, bool flip);

// The section by the strips of the path. `parts` - one SectionParts per segment (the conventions of assemblies depend on the
// sight), or empty. Errors as of sectionShape; in addition: the bisector planes of two neighbouring bends cross inside the model
// (the strips overlap) and a segment whose plane does not cut the model. The result has `segments`.
Result<SectionView> brokenSectionShape(const kernel::Shape& shape, const ViewFrame& mark, const std::vector<Point2>& path, bool flip,
                                       SectionKind kind = SectionKind::Cut, const HlrOptions& options = {},
                                       const std::vector<SectionParts>& parts = {});

// A1e: the tool "quarter" - the wedge {p : (p - edgePoint).a >= 0 and (p - edgePoint).b >= 0} (a and b are unit and orthogonal) is
// cut out of the model. The face of the wedge in the plane (p - edgePoint).b = 0 is always a section (its image is hatched); the
// face in the plane (p - edgePoint).a = 0 is a wall (its edges are not drawn) unless `wallIsSection` (A1f, cutaway: both faces are
// hatched). The shared code of the half section (A1e) and the cutaway (A1f).
struct QuarterCut {
    Vec3 edgePoint;
    Vec3 a, b;
    bool wallIsSection = false;
    // A1f: the hatching of the two faces follows the diagonals of the coordinate planes (SectionView::regionAngleDeg; an assumption
    // of docs/drawing/SECTIONS_LEVEL2.md, section 11.3). Set for axonometric views.
    bool diagonalHatch = false;
};
Result<SectionView> quarterSection(const kernel::Shape& shape, const ViewFrame& frame, const QuarterCut& quarter, SectionKind kind,
                                   const HlrOptions& options, const SectionParts& parts);

// Half view and half section of a symmetric part (A1e, format v9; GOST 2.305-2008, sect. 6 - the clause is not verified, see
// docs/STANDARDS_VERIFICATION.md; docs/drawing/SECTIONS_LEVEL2.md, section 10). The axis of symmetry is a vertical or a
// horizontal line of the view through `point`; the section is on one side of it: to the right of a vertical axis, below a horizontal one
// (`flip` - to the left, above). The quarter of the body that lies on that side and in front of the plane through the axis parallel
// to the view is removed (quarterSection, the tool that the cutaway of A1f shares): the figure of the section is the
// cut of that plane (the wall of the tool at the axis is not drawn), the other half of the view shows the outside of the body. Hidden
// lines are not drawn on either half (the result has none).
struct HalfSection {
    Vec3 point;               // a point of the axis, mm of the model; the cutting plane passes through it parallel to the view
    bool horizontal = false;  // the axis is horizontal in the view (along `right`) instead of vertical (along `up`)
    bool flip = false;        // the section is on the other side of the axis
};

// The side of the axis (unit vector in the view plane) on which the section lies.
Vec3 halfSectionSide(const ViewFrame& frame, const HalfSection& half);

// The axis as a segment in the coordinates of the view that covers `bounds` (the bounds of the picture).
std::pair<Point2, Point2> halfSectionAxis(const ViewFrame& frame, const HalfSection& half, const Box2& bounds);

// Half section of the model. Errors (InvalidInput): null shape, a point that is not finite, an axis plane that does not
// cut the model on that side (no figure of the section).
Result<SectionView> halfSectionShape(const kernel::Shape& shape, const ViewFrame& frame, const HalfSection& half,
                                     const HlrOptions& options = {}, const SectionParts& parts = {});

// Cutaway of a quarter (A1f, format v9; GOST 2.305-2008, sect. 6 and 2.317 - the clauses are not verified, see
// docs/STANDARDS_VERIFICATION.md; docs/drawing/SECTIONS_LEVEL2.md, section 12). The wedge {p : (p - point).a >= 0 and (p - point).b >= 0}
// is cut out of the body (the tool of the half section, quarterSection); both faces of the wedge are sections and are hatched. `a`
// and `b` are perpendicular directions of the model (unit after normalisation); both must point toward the viewer or lie in the plane
// of the view (a.toward >= 0 and b.toward >= 0, not both zero), otherwise a face would be turned away from the viewer. On an
// axonometric view (diagonalHatch) the faces are hatched along the diagonals of the coordinate planes (an assumption).
struct Cutaway {
    Vec3 point;  // a point of the edge of the wedge, mm of the model
    Vec3 a, b;   // the two directions that bound the wedge
};

// The cutaway of the model. Errors (InvalidInput): null shape, a point or a direction that is not finite, a zero or not perpendicular
// pair, a wedge turned away from the viewer, a wedge that does not meet the model.
Result<SectionView> cutawayShape(const kernel::Shape& shape, const ViewFrame& frame, const Cutaway& cutaway,
                                 bool diagonalHatch = false, const HlrOptions& options = {}, const SectionParts& parts = {});

// Граница местного разреза — замкнутый контур в координатах вида (мм модели): ломаная по
// вершинам или замкнутый интерполяционный кубический сплайн через точки (spline = true,
// GeomAPI_Interpolate, периодический). Не менее 3 точек, контур без самопересечений.
struct LocalBoundary {
    std::vector<Point2> points;
    bool spline = false;
};

// Местный разрез (ГОСТ 2.305-2008, разд. 6, «местный разрез»; номер пункта — docs/STANDARDS_VERIFICATION.md):
// внутри области boundary материал удаляется от наблюдателя до плоскости, параллельной
// плоскости вида, на глубине depth (мм модели от самой близкой к наблюдателю точки модели);
// внутри — фигура сечения со штриховкой и то, что за плоскостью, снаружи — исходный вид.
struct LocalSection {
    LocalBoundary boundary;
    double depth = 0.0;
    BreakStyle breakStyle = BreakStyle::Wavy;  // A1f (format v9): the line of the boundary
};

// Контур границы в координатах вида: вершины ломаной или точки сплайна с прогибом deflection.
// Ошибки InvalidInput: меньше 3 точек, нечисловые координаты, совпадающие соседние точки,
// самопересечение, нулевая площадь.
Result<std::vector<Point2>> localBoundaryLoop(const LocalBoundary& boundary, double deflection = 0.01);

// Вид с местными разрезами (один или несколько на виде). Рёбра, лежащие на стенках выреза
// (проекция — граница области), не выводятся; вместо них — breakLines. Ошибки InvalidInput:
// неверная граница, depth ≤ 0 или за моделью, разрез не задевает модель.
//
// A1f (format v9): with `base` the local sections are made on a section view - the view of the model cut by the plane `base`
// (sight = -frame.toward); the depth is then measured from that plane (mm of the model, behind it), not from the nearest point of
// the model, and the figure of the plane is hatched with the floors of the pockets. Also on an axonometric view: the floor of a
// pocket is parallel to the plane of the view (an assumption, docs/drawing/SECTIONS_LEVEL2.md, section 11.1).
Result<SectionView> localSectionShape(const kernel::Shape& shape, const ViewFrame& frame,
                                      const std::vector<LocalSection>& cuts,
                                      const HlrOptions& options = {},
                                      const SectionParts& parts = {},
                                      const CuttingPlane* base = nullptr);

// Расстояние вдоль frame.toward от начала координат до самой близкой к наблюдателю точки
// модели (max x·toward по точному габариту BRepBndLib::AddOptimal в системе вида).
Result<double> frontExtent(const kernel::Shape& shape, const ViewFrame& frame);

// След секущей плоскости на виде parent (координаты вида): отрезок прямой пересечения,
// продлённый до границ bounds. Плоскость должна быть перпендикулярна плоскости вида
// (sight ⟂ parent.toward), иначе InvalidInput.
struct CuttingTrace {
    Point2 a, b;     // концы следа на границе bounds
    Point2 sight2d;  // единичное направление взгляда в плоскости вида parent
};
Result<CuttingTrace> cuttingTrace(const ViewFrame& parent, const Box2& bounds,
                                  const CuttingPlane& plane);

// Выносной элемент (ГОСТ 2.305, раздел 8): рёбра вида parent, отсечённые окружностью
// (center, radius) в координатах вида. Дуги и окружности отсекаются точно, ломаные — по
// звеньям. Привязка рёбер к модели сохраняется. Габарит (bounds) включает окружность
// ограничения.
Result<ProjectedView> detailView(const ProjectedView& parent, Point2 center, double radius);

}  // namespace bendcore::drawing_v2::views
