#pragma once

// Листовой металл (docs/modeling/SHEET_METAL.md, план docs/modeling/PART_LEVEL2_PLAN.md, этап A1).
//
// Листовое тело — тело постоянной толщины s из плоских стенок и гибов (цилиндрических зон с
// внутренним радиусом R). Сторона A листа — грани, связанные с неподвижной гранью по
// касательным рёбрам; сторона B — противоположная; остальные грани — торцы (толщина).
// Развёртка: стенки переносятся жёсткими преобразованиями, зона гиба разворачивается в полосу
// шириной по нейтральному слою L = (R + K·s)·α (α в радианах; L = π·(R + K·s)·α°/180).
// Кривые на цилиндре гиба переносятся точно: отображение (u, v) → (ρ·u, v), ρ = R + K·s,
// аффинное в параметрах поверхности, применяется к полюсам B-сплайнов.

#include <bendcore/modeling/features.hpp>

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax3.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bendcore::modeling {

// ---------------------------------------------------------------- параметры листа

enum class KFactorSource {
    Value,     // K задан явно
    Din6935,   // K = (0,65 + 0,5·lg(R/s)) / 2, не больше 0,5 (DIN 6935, R/s ≤ 5)
};

enum class BendReliefType {
    Rectangular,  // прямоугольный вырез шириной w на глубину R + s + d за линию гиба
    Obround,      // то же со скруглённым концом (радиус w/2)
    Tear,         // рваная: без выреза, материал разделяется по краю гиба
};

enum class CornerReliefType {
    Circular,  // круг с центром на пересечении средних линий зон гибов
    Square,    // квадрат от пересечения начальных линий зон гибов
};

struct SheetParams {
    double thickness = 1.0;  // s, мм
    double radius = 1.0;     // R — внутренний радиус гиба по умолчанию, мм (≥ 0)
    double kFactor = 0.44;   // K (KFactorSource::Value), (0, 1)
    KFactorSource kSource = KFactorSource::Value;
    BendReliefType relief = BendReliefType::Rectangular;
    double reliefWidth = 0.0;   // w, мм; 0 — s
    double reliefDepth = 0.0;   // d — запас за зоной гиба, мм; 0 — s/2
    std::string material;       // класс материала для проверки минимального радиуса (minimumBendRadius)
};

// Проверка параметров листа. InvalidInput с причиной.
Result<std::monostate> validateSheetParams(const SheetParams& params);

// K-фактор по DIN 6935: k = 0,65 + 0,5·lg(R/s) — поправочный коэффициент положения нейтрального
// слоя относительно s/2; K = k/2, ограничен сверху 0,5 (R/s > 5) и снизу k = 0 (R/s < 0,05).
double kFactorDin6935(double radius, double thickness);
// K-фактор гиба радиуса radius по параметрам листа (Value или DIN 6935).
double effectiveKFactor(const SheetParams& params, double radius);
// Длина зоны гиба по нейтральному слою: (R + K·s)·α, α — рад.
double bendAllowance(double radius, double kFactor, double thickness, double angle);
// Вычет на гиб BD = 2·(R + s)·tg(α/2) − BA (α ≤ 180°): разница между суммой наружных
// отрезков до виртуальной вершины и длиной развёртки.
double bendDeduction(double radius, double kFactor, double thickness, double angle);
// Минимальный внутренний радиус гиба (холодная гибка поперёк проката) для класса материала:
// steel — 0,5·s, stainless — 1,0·s, aluminium — 1,0·s, copper — 0,25·s, brass — 0,5·s
// (справочник, docs/STANDARDS_VERIFICATION.md). nullopt — класс неизвестен.
std::optional<double> minimumBendRadius(const std::string& material, double thickness);
// Ближайшая толщина листа сортамента ГОСТ 19903 (горячекатаный) / ГОСТ 19904 (холоднокатаный)
// и отклонение; используется для предупреждения о нестандартной толщине.
struct GaugeMatch {
    double nearest = 0.0;
    bool standard = false;  // |s − nearest| ≤ 1e-6
};
GaugeMatch nearestSheetGauge(double thickness);

// Атрибуты «sheet.*» граней листового тела ↔ SheetParams.
std::vector<std::pair<std::string, std::string>> sheetAttributes(const SheetParams& params);
Result<SheetParams> sheetFromAttributes(const std::vector<std::pair<std::string, std::string>>& attributes);

// ---------------------------------------------------------------- распознавание листового тела

enum class SheetRegionKind { Wall, Bend };

// Зона листового тела: стенка или гиб. Отображение в плоскость развёртки: для стенки и
// несогнутого гиба — жёсткое преобразование toFlat; для разворачиваемого гиба — развёртка
// цилиндра: точка (u, v, глубина) → origin + σ·ρ·(u − u0)·along + v·axis − глубина·n.
struct SheetRegion {
    SheetRegionKind kind = SheetRegionKind::Wall;
    int parent = -1;                       // индекс родительской зоны (−1 — неподвижная стенка)
    std::vector<TopoDS_Face> sideA;        // грани стороны A зоны
    std::vector<TopoDS_Face> sideB;        // грани стороны B зоны
    gp_Trsf toFlat;                        // жёсткое отображение (стенка, несогнутый гиб)
    // Стенка: плоскость стороны A с внешней нормалью.
    gp_Ax3 plane;
    // Гиб: система координат цилиндра (параметризация поверхности стороны A), радиусы, угол.
    gp_Ax3 frame;
    double radiusA = 0.0;      // радиус стороны A
    double radiusB = 0.0;      // радиус стороны B
    double innerRadius = 0.0;  // R = min(radiusA, radiusB)
    double u0 = 0.0;           // параметр u на линии примыкания к родителю
    double sigma = 1.0;        // направление обхода u от родителя (±1)
    double angle = 0.0;        // α, рад
    double kFactor = 0.44;
    double neutral = 0.0;      // ρ = R + K·s
    double vMin = 0.0, vMax = 0.0;  // протяжённость вдоль оси
    bool unfolded = true;           // гиб разворачивается
    gp_Pnt devOrigin;               // образ точки (u0, v = 0) стороны A в развёртке
    gp_Vec devAlong, devAxis;       // единичные направления в плоскости развёртки
    bool up = true;                 // гиб «вверх»: дочерняя часть уходит в сторону +n развёртки
};

struct SheetAnalysis {
    TopoDS_Shape body;
    double thickness = 0.0;
    gp_Ax3 flatFrame;  // плоскость развёртки: сторона A неподвижной грани, Z — внешняя нормаль
    std::vector<SheetRegion> regions;  // regions[0] — неподвижная стенка
    std::vector<TopoDS_Face> lateral;  // торцы
    std::vector<TopoDS_Face> forms;    // грани формующих элементов (атрибут sheet.form)
    std::vector<std::string> warnings;
};

struct SheetAnalysisOptions {
    double thickness = 0.0;    // 0 — измерить по неподвижной грани
    double kFactor = 0.44;     // K гибов без собственного значения
    // K отдельных гибов: грань гиба (сторона A или B) → K.
    std::vector<std::pair<TopoDS_Shape, double>> bendKFactors;
    // Гибы, которые разворачиваются (любая грань гиба); пусто — все.
    std::vector<TopoDS_Shape> bendsToUnfold;
    // Грани формующих элементов: исключаются из сторон A/B.
    std::vector<TopoDS_Shape> formFaces;
    // Развёртка с формующими элементами: true — элементы не переносятся (их проёмы в стенках
    // закрываются, центры — метки FlatPattern::formMarks); false — ошибка Unsupported.
    bool dropForms = false;
};

// Распознаёт листовое тело, содержащее плоскую грань fixedFace (она становится стороной A).
// Ошибки InvalidInput: грань не плоская; нет противоположной грани на постоянной толщине;
// гиб не цилиндрический или не соосен паре; замкнутый контур гибов (нужен разрез);
// неразвёртываемая грань стороны (сфера, тор, конус, B-сплайн) с указанием грани.
Result<SheetAnalysis> analyzeSheet(const TopoDS_Shape& body, const TopoDS_Face& fixedFace,
                                   const SheetAnalysisOptions& options = {});

// Неподвижная грань по умолчанию: наибольшая плоская грань тела, у которой есть
// противоположная параллельная грань. Ошибка — такой грани нет.
Result<TopoDS_Face> defaultFixedFace(const TopoDS_Shape& body);

// Отображение точки зоны в развёртку и обратно (глубина — от стороны A внутрь материала).
gp_Pnt sheetToFlat(const SheetAnalysis& analysis, const SheetRegion& region, const gp_Pnt& point);
gp_Pnt sheetFromFlat(const SheetAnalysis& analysis, const SheetRegion& region, const gp_Pnt& flatPoint);

// ---------------------------------------------------------------- развёртка

struct BendLine {
    int region = -1;   // индекс зоны гиба в SheetAnalysis
    std::string id;    // B1, B2, … в порядке обхода от неподвижной грани
    gp_Pnt start, end; // осевая линия зоны гиба в развёртке (s = L/2), мм
    bool up = true;
    double angle = 0.0;        // рад
    double innerRadius = 0.0;  // мм
    double kFactor = 0.0;
    double allowance = 0.0;    // BA, мм
    double deduction = 0.0;    // BD, мм (α ≤ 180°; иначе 0)
    double length = 0.0;       // длина линии гиба, мм
};

struct FlatPattern {
    TopoDS_Shape shape;   // развёрнутое тело (пластина толщины s)
    opencascade::handle<BRepTools_History> history;  // от граней листового тела к граням развёртки
    gp_Ax3 frame;         // плоскость развёртки (сторона A — Z = 0, материал Z < 0)
    std::vector<BendLine> bends;
    // Габарит в плоскости развёртки (оси frame), мм.
    double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
    double area = 0.0;    // площадь стороны A развёртки, мм²
    // Контур развёртки и отверстия: рёбра стороны A (в 3D, плоскость frame).
    std::vector<TopoDS_Shape> outline;
    // Метки формующих элементов: центр в развёртке и тип.
    std::vector<std::pair<gp_Pnt, std::string>> formMarks;
    std::vector<std::string> warnings;
    // Данные для обратного сгибания (fold): сериализованные зоны (см. foldFlat).
    std::string foldData;
};

// Развёртка (все гибы или options.bendsToUnfold): тело, история, линии и таблица гибов, габарит.
// Ошибки: распознавание (analyzeSheet); формующие элементы в разворачиваемой части
// (Unsupported — развернуть до формовки); пересечение развёрнутых зон (InvalidInput «развёртка
// перекрывается»).
Result<FlatPattern> unfoldSheet(const TopoDS_Shape& body, const TopoDS_Face& fixedFace,
                                const SheetAnalysisOptions& options = {});

// Обратное сгибание развёрнутого тела flat (возможно, изменённого вырезами) по данным foldData
// развёртки: каждая часть стороны A относится к зоне по контурам зон, стенки переносятся
// обратно жёстко, полосы гибов наворачиваются на цилиндры, части утолщаются на s и
// объединяются. Ошибки: часть развёртки вне зон (материал добавлен вне развёрнутых зон),
// повреждённые данные.
// bendIds — какие из развёрнутых гибов сгибаются (B1, B2, … в порядке таблицы гибов развёртки);
// пусто — все. Остальные остаются плоскими полосами, стенки за ними следуют за родительской
// стенкой. Ошибка InvalidInput — идентификатор не среди развёрнутых гибов (перечень в сообщении).
Result<FeatureResult> foldFlat(const TopoDS_Shape& flat, const std::string& foldData, const std::vector<std::string>& bendIds = {});

// ---------------------------------------------------------------- операции

// Положение фланца относительно исходного торца (ребра).
enum class FlangePosition {
    MaterialInside,   // наружная грань фланца по торцу: стенка укорачивается на R + s
    MaterialOutside,  // внутренняя грань фланца по торцу: стенка укорачивается на R
    BendOutside,      // гиб начинается от торца: стенка не меняется
};

// Длина фланца отсчитывается от …
enum class FlangeLength {
    OuterVirtualSharp,  // наружной виртуальной вершины (α ≤ 90°; при α > 90° — от касательной наружной поверхности)
    InnerVirtualSharp,  // внутренней виртуальной вершины (α ≤ 90°; при α > 90° — от касательной внутренней)
    Tangent,            // конца гиба: длина прямой части
};

struct BaseFlangeParams {
    SheetParams sheet;
    double depth = 0.0;           // разомкнутый профиль: длина выдавливания, мм
    bool reversed = false;        // толщина (пластина) / выдавливание (профиль) против нормали эскиза
    bool thicknessLeft = true;    // разомкнутый профиль: толщина слева от направления обхода
};

// Базовый фланец. Замкнутый профиль → пластина толщины s (BRepPrimAPI_MakePrism);
// разомкнутая ломаная → профиль с гибами радиуса R в вершинах ломаной (стенки — призмы,
// гибы — тела вращения, объединение). Линия эскиза — сторона A листа.
// Роли: A, B (пластина), W<k>.A/B (стенки профиля), G<k>.A/B (гибы), Edge.<k> (торцы).
Result<FeatureResult> baseFlange(const Profile& closed, const BaseFlangeParams& params);
Result<FeatureResult> baseFlangeOpen(const std::vector<gp_Pnt>& polyline, const gp_Ax3& placement,
                                     const BaseFlangeParams& params);

struct EdgeFlangeParams {
    SheetParams sheet;
    double length = 20.0;       // мм
    double angle = M_PI / 2;    // рад, (0, π)
    double radius = 0.0;        // 0 — радиус листа
    double offsetStart = 0.0;   // отступ от начала ребра, мм
    double offsetEnd = 0.0;     // отступ от конца ребра, мм
    FlangePosition position = FlangePosition::MaterialInside;
    FlangeLength lengthType = FlangeLength::OuterVirtualSharp;
    bool flip = false;          // гиб в сторону, противоположную грани ребра
};

// Фланец по ребру: ребро — прямое ребро между плоской гранью листа (сторона A или B) и торцом.
// Стенка укорачивается по положению фланца, у неполного по ширине фланца — разгрузки гиба;
// гиб и фланец объединяются со стенкой. Ошибка «flanges intersect» — фланец пересекает тело.
// Роли: Bend.Outer, Bend.Inner, Bend.Side1, Bend.Side2, Flange.Outer, Flange.Inner, Flange.End.
Result<FeatureResult> edgeFlange(const TopoDS_Shape& body, const TopoDS_Shape& edge, const EdgeFlangeParams& params);

// Контурный фланец: разомкнутый профиль (ломаная в плоскости, перпендикулярной первому ребру
// цепочки, в координатах x — от торца наружу, y — от стороны ребра) вдоль цепочки прямых рёбер
// одной грани; в общих вершинах цепочки — стык по биссектрисе с зазором gap.
struct ContourFlangeParams {
    SheetParams sheet;
    std::vector<std::pair<double, double>> profile;
    double gap = 0.0;
    bool flip = false;
};
Result<FeatureResult> contourFlange(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges,
                                    const ContourFlangeParams& params);

enum class BendLinePosition {
    Centerline,      // линия эскиза — середина зоны гиба в развёртке
    MaterialInside,  // линия — наружная граница гиба (виртуальная вершина снаружи)
    MaterialOutside, // линия — внутренняя граница
    BendOutside,     // гиб начинается от линии
};

struct SketchedBendParams {
    SheetParams sheet;
    double angle = M_PI / 2;
    double radius = 0.0;          // 0 — радиус листа
    BendLinePosition position = BendLinePosition::Centerline;
    bool flipSide = false;        // гнётся часть слева от направления линии p1 → p2 при взгляде со стороны нормали грани (false), справа (true)
    bool flipDirection = false;   // гиб против внешней нормали грани
};

// Гиб по линии эскиза на плоской грани face: часть тела по одну сторону линии поворачивается,
// полоса развёртки (её вырезы сохраняются) наворачивается на цилиндр гиба.
Result<FeatureResult> sketchedBend(const TopoDS_Shape& body, const TopoDS_Face& face, const gp_Pnt& p1,
                                   const gp_Pnt& p2, const SketchedBendParams& params);

enum class HemType { Closed, Open, Teardrop, Rolled };

struct HemParams {
    SheetParams sheet;
    HemType type = HemType::Closed;
    double length = 10.0;   // прямая часть (Closed/Open/Teardrop), мм
    double gap = 0.5;       // Open: зазор между слоями, мм
    double radius = 2.0;    // Teardrop/Rolled: внутренний радиус, мм
    double angle = 4.71238898038469;  // Teardrop/Rolled: угол гиба, рад (Teardrop (π, 2π), Rolled (0, 2π))
    double offsetStart = 0.0, offsetEnd = 0.0;
    bool bendOutside = false;  // false — материал внутри (стенка укорачивается)
    bool flip = false;
};
// Подгибка по ребру. Закрытая — гиб 180° с технологическим зазором 0,001 мм (внутренний
// радиус 0,0005 мм), чтобы слои оставались отдельными гранями; открытая — гиб 180° радиуса
// gap/2; каплевидная — гиб angle радиуса radius и прямая часть к стенке; рулон — гиб angle.
Result<FeatureResult> hem(const TopoDS_Shape& body, const TopoDS_Shape& edge, const HemParams& params);

struct JogParams {
    SheetParams sheet;
    double offset = 5.0;          // смещение между одноимёнными сторонами, мм
    double angle = M_PI / 2;      // угол гибов
    double radius = 0.0;
    bool flipSide = false;
    bool flipDirection = false;
};
// Ступенька по линии на плоской грани: два противоположных гиба и наклонная стенка, длина
// развёртки сохраняется. Ошибка — смещение меньше, чем дают два гиба.
Result<FeatureResult> jog(const TopoDS_Shape& body, const TopoDS_Face& face, const gp_Pnt& p1, const gp_Pnt& p2,
                          const JogParams& params);

// Вырез по нормали: профиль проецируется на сторону A по нормали эскиза, вырез строится
// перпендикулярно листу в каждой зоне (в стенке — призма, в гибе — радиальное утолщение).
Result<FeatureResult> normalCut(const TopoDS_Shape& body, const TopoDS_Face& fixedFace, const Profile& profile,
                                double thickness);

// Разгрузка угла двух гибов с общей родительской стенкой (грани гибов bendA, bendB):
// вырез в развёртке (круг или квадрат) переносится на согнутое тело.
Result<FeatureResult> cornerRelief(const TopoDS_Shape& body, const TopoDS_Face& fixedFace,
                                   const TopoDS_Shape& bendA, const TopoDS_Shape& bendB, CornerReliefType type,
                                   double size, const SheetAnalysisOptions& options = {});

// Tab: sheet material over the closed contour `profile`, flush with the flat side `face` of the
// sheet (side A or B of a wall), `thickness` deep into the material (against the outward normal of
// the face), fused with the body. The contour plane is parallel to the face; the contour may leave
// the wall (this is how a sheet grows at an edge). InvalidInput errors: the face is not planar or
// not a side of a sheet of this thickness (an end face); the contour is not parallel to the face;
// the tab adds no material; the tab does not touch the sheet (a separate solid); the tab reaches
// a bend zone (the area of the curved faces changed). Naming of the tab faces: by the sketch.
Result<FeatureResult> sheetTab(const TopoDS_Shape& body, const TopoDS_Face& face, const Profile& profile, double thickness);

enum class CornerClosure { Gap, Overlap, Butt };
// Замыкание угла: торцы endA и endB двух фланцев продлеваются: Gap — оба до внутренней
// плоскости соседа с зазором; Overlap — A до наружной плоскости B, B до внутренней плоскости A
// с зазором; Butt — оба до биссекторной плоскости с зазором gap/2 с каждой стороны.
Result<FeatureResult> closeCorner(const TopoDS_Shape& body, const TopoDS_Shape& endA, const TopoDS_Shape& endB,
                                  CornerClosure type, double gap, double thickness);

// SM-2: corners of walls of constant thickness (docs/modeling/SHEET_METAL_SM2.md).
// A corner of two planar walls: the edge of a face pair and the edge of the opposite faces (the
// sheet thickness away). `outer` is the convex edge (material inside the dihedral angle), `inner`
// the concave one; the selected edge is either of them.
struct WallCorner {
    TopoDS_Edge outer, inner;
    double thickness = 0.0;   // distance between the opposite faces of the wall
    double separation = 0.0;  // distance between the outer and the inner edge: thickness / cos(alpha / 2)
    gp_Dir along;             // direction of the edges
    gp_Dir inward;            // unit vector from the outer edge to the inner edge, normal to `along`
    gp_Pnt outerOrigin;       // a point of the outer edge; the interval bounds below are measured from it along `along`
    double outerLo = 0.0, outerHi = 0.0, innerLo = 0.0, innerHi = 0.0;
};
// Finds the partner edge of `edge` and the thickness of the walls. InvalidInput when the edge is
// not a straight corner of two planar walls of equal constant thickness, when no edge of the
// body matches the opposite corner, or when several do.
Result<WallCorner> wallCorner(const TopoDS_Shape& body, const TopoDS_Shape& edge);

// Rip: a slit of width `gap` along every corner in `edges`, through the wall thickness and only
// over the length where the outer and the inner edge both exist (a floor under the corner stays).
// Result: body with slits; `tool` - the slit prisms.
Result<FeatureResult> ripCorners(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges, double gap);

// Insert bends: every corner in `edges` becomes a bend of inner radius `radius` (the outer edge is
// filleted with radius + t, the inner one with radius, both arcs share the axis). The thickness t
// is measured on the body.
struct InsertBendsResult {
    FeatureResult result;
    double thickness = 0.0;
};
Result<InsertBendsResult> insertBends(const TopoDS_Shape& body, const std::vector<TopoDS_Shape>& edges, double radius);

// Weld corner: a fillet weld of triangular section with legs `leg` on the planar faces faceA and
// faceB in the concave corner they form (the closed corner of two flanges, also with a gap between
// them). Length = the overlap of the faces along the corner line. Volume added: leg^2 sin(phi) / 2 * length,
// phi - the angle between the outward normals (leg^2 / 2 * length for a right angle).
Result<FeatureResult> weldCorner(const TopoDS_Shape& body, const TopoDS_Shape& faceA, const TopoDS_Shape& faceB, double leg);

enum class FormType { Louver, Dimple, ExtrudedHole, Bead };

struct FormParams {
    FormType type = FormType::Dimple;
    double thickness = 1.0;
    double length = 20.0;   // Louver: длина прорези; Bead: длина ребра
    double width = 6.0;     // Louver: ширина прорези
    double height = 3.0;    // Louver: подъём; Dimple: глубина; ExtrudedHole: высота отбортовки
    double diameter = 10.0; // Dimple: диаметр по стороне грани; ExtrudedHole: внутренний диаметр; Bead: ширина (2r)
    double angleDeg = 0.0;  // поворот вокруг нормали (Louver, Bead)
    bool reversed = false;  // в сторону против внешней нормали грани
};
// Формующий элемент на плоской грани face с центром center. Ошибка InvalidInput «forming
// tools only on flat faces», если грань не плоская (гиб). Роли: Form.<k>.
Result<FeatureResult> formTool(const TopoDS_Shape& body, const TopoDS_Face& face, const gp_Pnt& center,
                               const FormParams& params);

// Преобразование твёрдого тела постоянной толщины в листовое: распознавание (analyzeSheet)
// с измеренной толщиной; гибы — цилиндрические зоны. ripEdges — рёбра разреза: по каждому
// прямому ребру вырезается щель шириной ripGap через толщину. Результат — то же тело (или
// тело с разрезами) и найденные толщина и радиусы.
struct ConvertResult {
    FeatureResult result;
    double thickness = 0.0;
    std::vector<double> radii;  // внутренние радиусы найденных гибов
};
Result<ConvertResult> convertToSheet(const TopoDS_Shape& body, const TopoDS_Face& fixedFace,
                                     const std::vector<TopoDS_Shape>& ripEdges, double ripGap);

// ---------------------------------------------------------------- плоский шаблон: параметры, таблица гибов, DXF

// Развёртка по параметрам листа: K-фактор — значение params.kFactor или (kSource = Din6935) K по
// DIN 6935 для радиуса каждого гиба отдельно. Остальные поля options сохраняются.
Result<FlatPattern> unfoldSheetByParams(const TopoDS_Shape& body, const TopoDS_Face& fixedFace, const SheetParams& params,
                                        SheetAnalysisOptions options = {});

// Строка таблицы гибов плоского шаблона (ГОСТ 2.109, таблица гибов на чертеже развёртки).
struct BendTableRow {
    std::string id;           // B1, B2, …
    bool up = true;           // направление гиба относительно стороны A развёртки
    double angleDeg = 0.0;    // угол гиба, °
    double innerRadius = 0.0; // внутренний радиус, мм
    double kFactor = 0.0;
    double allowance = 0.0;   // длина зоны по нейтральному слою, мм
    double deduction = 0.0;   // вычет на гиб, мм
    double length = 0.0;      // длина линии гиба, мм
};
std::vector<BendTableRow> bendTable(const FlatPattern& pattern);
// CSV (разделитель «;», десятичная точка): id;direction;angle;radius;k;allowance;deduction;length.
std::string bendTableCsv(const FlatPattern& pattern);

// Контур и отверстия плоского шаблона ломаными в плоскости шаблона: начало в левом нижнем углу
// габарита, мм (для предпросмотра и таблицы). Ломаная на ребро; кривые — с допуском tolerance.
std::vector<std::vector<std::pair<double, double>>> flatPatternOutline(const FlatPattern& pattern, double tolerance = 0.05);
// Линия гиба в тех же координатах: {x0, y0, x1, y1}.
std::array<double, 4> flatBendLine2d(const FlatPattern& pattern, const BendLine& bend);

struct FlatDxfOptions {
    bool bendLines = true;   // линии гибов на слоях BEND_UP / BEND_DOWN (штрихпунктирная тонкая, ГОСТ 2.303)
    bool table = true;       // таблица гибов и габарит текстом на слое NOTES (только ASCII)
    double tolerance = 0.01; // допуск замены кривых общего вида ломаной, мм
};
// DXF R12 (AC1009), мм, начало координат в левом нижнем углу габарита, ось Y вверх. Контур и
// отверстия — слой CUT: LINE, CIRCLE, ARC; прочие кривые — POLYLINE с допуском tolerance.
// Ошибки: пустой контур.
Result<std::string> flatPatternDxf(const FlatPattern& pattern, const FlatDxfOptions& options = {});

}  // namespace bendcore::modeling
