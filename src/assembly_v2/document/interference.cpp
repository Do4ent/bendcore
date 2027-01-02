// Проверка пересечений (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 6).

#include <bendcore/assembly_v2/interference.hpp>

#include "cylinders.hpp"
#include "pair_runner.hpp"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <gp_Ax2.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <OSD_ThreadPool.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepGProp.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Sphere.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_List.hxx>
#include <gp_Pln.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

const char* toString(ContactKind kind) noexcept {
    switch (kind) {
        case ContactKind::Interference: return "Interference";
        case ContactKind::Touching: return "Touching";
        case ContactKind::FastenerThread: return "FastenerThread";
        case ContactKind::CoincidentFaces: return "CoincidentFaces";
    }
    return "Unknown";
}


namespace {

// Детали с числом граней больше этого обрезаются габаритом пары перед Common и расстоянием.
constexpr int kClipFaceCount = 32;

// Габариты граней детали (вычисляются один раз на деталь, по требованию).
struct PartFaces {
    bool ready = false;
    bool onlySolids = false;  // каждая грань принадлежит телу (классификация точки корректна)
    int count = 0;
    std::vector<Bnd_Box> boxes;
};

void prepareFaces(const TopoDS_Shape& shape, double enlarge, PartFaces& pf) {
    if (pf.ready) return;
    pf.ready = true;
    int inSolids = 0;
    for (TopExp_Explorer s(shape, TopAbs_SOLID); s.More(); s.Next())
        for (TopExp_Explorer f(s.Current(), TopAbs_FACE); f.More(); f.Next()) ++inSolids;
    for (TopExp_Explorer f(shape, TopAbs_FACE); f.More(); f.Next()) {
        Bnd_Box b;
        BRepBndLib::AddOptimal(f.Current(), b, false, false);
        b.Enlarge(enlarge);
        pf.boxes.push_back(b);
    }
    pf.count = static_cast<int>(pf.boxes.size());
    pf.onlySolids = pf.count > 0 && inSolids == pf.count;
}

bool anyFaceTouches(const PartFaces& pf, const Bnd_Box& box) {
    for (const Bnd_Box& b : pf.boxes)
        if (!b.IsVoid() && !b.IsOut(box)) return true;
    return false;
}

// Точка формы (первая вершина) внутри тел other (или на границе).
bool pointInside(const TopoDS_Shape& shape, const TopoDS_Shape& other) {
    TopExp_Explorer v(shape, TopAbs_VERTEX);
    if (!v.More()) return true;  // нечего классифицировать — считать возможным пересечением
    BRepClass3d_SolidClassifier cls(other, BRep_Tool::Pnt(TopoDS::Vertex(v.Current())), Precision::Confusion());
    return cls.State() != TopAbs_OUT;
}

// Крупная деталь, разрезанная сеткой плоскостей на куски (BRepAlgoAPI_Splitter, один раз на
// деталь): объединение кусков — сама деталь, куски не перекрываются. Для пары берутся только
// куски, габарит которых пересекает габарит другой детали.
struct Piece {
    TopoDS_Shape shape;
    Bnd_Box box;
};

std::vector<Piece> splitByGrid(const TopoDS_Shape& shape, const Bnd_Box& box, int faceCount, double enlarge) {
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    double ext[3] = {x1 - x0, y1 - y0, z1 - z0};
    const double lo[3] = {x0, y0, z0};
    // Около kClipFaceCount / 8 граней на ячейку; тонкие направления не делятся.
    const double cells = std::max(1.0, 8.0 * faceCount / kClipFaceCount);
    int cnt[3] = {1, 1, 1};
    bool thin[3] = {false, false, false};
    for (int pass = 0; pass < 3; ++pass) {
        double vol = 1.0;
        int dims = 0;
        for (int k = 0; k < 3; ++k)
            if (!thin[k]) { vol *= ext[k]; ++dims; }
        if (dims == 0 || !(vol > 0)) break;
        const double step = std::pow(vol / cells, 1.0 / dims);
        bool changed = false;
        for (int k = 0; k < 3; ++k)
            if (!thin[k] && ext[k] < step) { thin[k] = true; changed = true; }
        if (changed) continue;
        for (int k = 0; k < 3; ++k) cnt[k] = thin[k] ? 1 : std::max(1, int(std::lround(ext[k] / step)));
        break;
    }
    std::vector<Piece> pieces;
    if (cnt[0] * cnt[1] * cnt[2] < 2) return pieces;
    NCollection_List<TopoDS_Shape> args, tools;
    args.Append(shape);
    const double pad = 0.1 * std::sqrt(box.SquareExtent()) + 1.0;
    for (int k = 0; k < 3; ++k) {
        for (int c = 1; c < cnt[k]; ++c) {
            gp_Pnt o(x0, y0, z0);
            o.SetCoord(k + 1, lo[k] + ext[k] * c / cnt[k]);
            const gp_Dir n(k == 0 ? 1 : 0, k == 1 ? 1 : 0, k == 2 ? 1 : 0);
            const gp_Pln pln(o, n);
            // Плоскость с запасом за габарит детали.
            BRepBuilderAPI_MakeFace mf(pln, -pad - 2 * std::max({ext[0], ext[1], ext[2]}),
                                       pad + 2 * std::max({ext[0], ext[1], ext[2]}),
                                       -pad - 2 * std::max({ext[0], ext[1], ext[2]}),
                                       pad + 2 * std::max({ext[0], ext[1], ext[2]}));
            if (!mf.IsDone()) return {};
            tools.Append(mf.Face());
        }
    }
    BRepAlgoAPI_Splitter splitter;
    splitter.SetArguments(args);
    splitter.SetTools(tools);
    splitter.SetRunParallel(true);
    splitter.SetNonDestructive(true);
    splitter.SetToFillHistory(false);
    splitter.Build();
    if (!splitter.IsDone() || splitter.HasErrors()) return {};
    for (TopExp_Explorer ex(splitter.Shape(), TopAbs_SOLID); ex.More(); ex.Next()) {
        Piece pc{ex.Current(), {}};
        BRepBndLib::AddOptimal(pc.shape, pc.box, false, false);
        pc.box.Enlarge(enlarge);
        pieces.push_back(std::move(pc));
    }
    // Объём кусков должен совпасть с объёмом детали, иначе куски не используются.
    GProp_GProps whole, parts;
    BRepGProp::VolumeProperties(shape, whole);
    for (const Piece& pc : pieces) {
        GProp_GProps g;
        BRepGProp::VolumeProperties(pc.shape, g);
        parts.Add(g);
    }
    if (pieces.size() < 2 || std::abs(whole.Mass() - parts.Mass()) > 1e-9 * std::max(1.0, std::abs(whole.Mass())))
        return {};
    return pieces;
}


// Резьбовое пересечение крепежа (docs/assembly/ANALYSIS.md, раздел 4): ось и радиусы кольца, в котором
// должно лежать всё пересечение стандартного изделия и детали с соосным отверстием.
struct ThreadRing {
    Vec3 point = Vec3::Zero();
    Vec3 direction = Vec3::UnitZ();
    double outer = 0.0;  // радиус стержня
    double inner = 0.0;  // радиус отверстия
    double lo = 0.0;     // протяжённость по оси от point, мм
    double hi = 0.0;
};

constexpr double kMinHoleCoverage = 3.1;  // рад (чуть меньше π): половины разрезного отверстия тоже отверстие

std::optional<ThreadRing> findThreadRing(const std::vector<detail::CylinderGroup>& shafts,
                                         const std::vector<detail::CylinderGroup>& holes,
                                         const InterferenceOptions& options) {
    const detail::CylinderGroup* shank = nullptr;
    for (const detail::CylinderGroup& g : shafts)
        if (!shank || g.tMax - g.tMin > shank->tMax - shank->tMin) shank = &g;
    if (!shank) return std::nullopt;
    std::optional<ThreadRing> best;
    for (const detail::CylinderGroup& h : holes) {
        if (std::abs(std::abs(h.direction.dot(shank->direction)) - 1.0) > 1e-9) continue;
        if (detail::distanceToLine(h.point, shank->point, shank->direction) > options.threadAxisTolerance) continue;
        if (!(h.radius < shank->radius) || h.radius < shank->radius * (1.0 - options.threadDepthRatio)) continue;
        const double shift = (h.point - shank->point).dot(shank->direction);
        const bool same = h.direction.dot(shank->direction) > 0.0;
        const double lo = same ? shift + h.tMin : shift - h.tMax;
        const double hi = same ? shift + h.tMax : shift - h.tMin;
        if (hi < shank->tMin || lo > shank->tMax) continue;  // отверстие не там, где стержень
        if (best && best->inner <= h.radius) continue;
        ThreadRing r;
        r.point = shank->point;
        r.direction = shank->direction;
        r.outer = shank->radius;
        r.inner = h.radius;
        r.lo = std::min(shank->tMin, lo) - 1.0;
        r.hi = std::max(shank->tMax, hi) + 1.0;
        best = r;
    }
    return best;
}

// Объём части пересечения вне кольца ring (снаружи цилиндра радиуса outer и внутри цилиндра
// радиуса inner); ошибка булевой операции — вся часть вне кольца.
double volumeOutsideRing(const TopoDS_Shape& common, const ThreadRing& ring, const kernel::BooleanOptions& boolean,
                         double commonVolume) {
    const double eps = 1e-5 * std::max(1.0, ring.outer);
    auto cylinder = [&](double radius) {
        const gp_Pnt o(ring.point.x() + ring.direction.x() * ring.lo, ring.point.y() + ring.direction.y() * ring.lo,
                       ring.point.z() + ring.direction.z() * ring.lo);
        return BRepPrimAPI_MakeCylinder(gp_Ax2(o, gp_Dir(ring.direction.x(), ring.direction.y(), ring.direction.z())),
                                        radius, ring.hi - ring.lo)
            .Shape();
    };
    double outside = 0.0;
    auto big = kernel::booleanOp(kernel::BooleanType::Cut, common, cylinder(ring.outer + eps), boolean);
    if (!big) return commonVolume;
    outside += big.value().volume;
    if (ring.inner - eps > 0.0) {
        auto small = kernel::booleanOp(kernel::BooleanType::Common, common, cylinder(ring.inner - eps), boolean);
        if (!small) return commonVolume;
        outside += small.value().volume;
    }
    return outside;
}

// Площадь, на которой грани деталей a и b совпадают (одна плоскость, цилиндр, сфера или конус в
// пределах tolerance). Формы — копии потока.
double coincidentFaceArea(const TopoDS_Shape& a, const TopoDS_Shape& b, double tolerance) {
    struct Face {
        TopoDS_Face face;
        Bnd_Box box;
        GeomAbs_SurfaceType type;
    };
    auto collect = [&](const TopoDS_Shape& shape) {
        std::vector<Face> out;
        for (TopExp_Explorer e(shape, TopAbs_FACE); e.More(); e.Next()) {
            Face f;
            f.face = TopoDS::Face(e.Current());
            const GeomAbs_SurfaceType t = BRepAdaptor_Surface(f.face).GetType();
            if (t != GeomAbs_Plane && t != GeomAbs_Cylinder && t != GeomAbs_Sphere && t != GeomAbs_Cone) continue;
            f.type = t;
            BRepBndLib::AddOptimal(f.face, f.box, false, false);
            f.box.Enlarge(tolerance);
            out.push_back(std::move(f));
        }
        return out;
    };
    auto sameSurface = [&](const Face& x, const Face& y) {
        const BRepAdaptor_Surface sx(x.face), sy(y.face);
        auto vec = [](const gp_Pnt& p) { return Vec3(p.X(), p.Y(), p.Z()); };
        auto dir = [](const gp_Dir& d) { return Vec3(d.X(), d.Y(), d.Z()); };
        switch (x.type) {
            case GeomAbs_Plane: {
                const gp_Pln px = sx.Plane(), py = sy.Plane();
                const Vec3 n = dir(px.Axis().Direction());
                return std::abs(std::abs(n.dot(dir(py.Axis().Direction()))) - 1.0) < 1e-9 &&
                       std::abs((vec(py.Location()) - vec(px.Location())).dot(n)) <= tolerance;
            }
            case GeomAbs_Cylinder: {
                const gp_Cylinder cx = sx.Cylinder(), cy = sy.Cylinder();
                const Vec3 d = dir(cx.Axis().Direction());
                return std::abs(cx.Radius() - cy.Radius()) <= tolerance &&
                       std::abs(std::abs(d.dot(dir(cy.Axis().Direction()))) - 1.0) < 1e-9 &&
                       detail::distanceToLine(vec(cy.Location()), vec(cx.Location()), d) <= tolerance;
            }
            case GeomAbs_Sphere: {
                const gp_Sphere qx = sx.Sphere(), qy = sy.Sphere();
                return std::abs(qx.Radius() - qy.Radius()) <= tolerance &&
                       (vec(qx.Location()) - vec(qy.Location())).norm() <= tolerance;
            }
            case GeomAbs_Cone: {
                const gp_Cone kx = sx.Cone(), ky = sy.Cone();
                const Vec3 d = dir(kx.Axis().Direction());
                return std::abs(std::abs(kx.SemiAngle()) - std::abs(ky.SemiAngle())) < 1e-9 &&
                       std::abs(std::abs(d.dot(dir(ky.Axis().Direction()))) - 1.0) < 1e-9 &&
                       (vec(kx.Apex()) - vec(ky.Apex())).norm() <= tolerance;
            }
            default: return false;
        }
    };
    const std::vector<Face> fa = collect(a), fb = collect(b);
    double area = 0.0;
    for (const Face& x : fa)
        for (const Face& y : fb) {
            if (x.type != y.type || x.box.IsOut(y.box) || !sameSurface(x, y)) continue;
            BRepAlgoAPI_Common common(x.face, y.face);
            if (!common.IsDone() || common.Shape().IsNull()) continue;
            GProp_GProps g;
            BRepGProp::SurfaceProperties(common.Shape(), g);
            area += g.Mass();
        }
    return area;
}

}  // namespace

Result<InterferenceReport> checkInterference(const AssemblyDocument& document, const InterferenceOptions& options) {
    auto parts = document.placedParts();
    if (!parts) return parts.error();
    return checkInterference(std::move(parts).value(), options);
}

Result<InterferenceReport> checkInterference(std::vector<PlacedOccurrence> parts, const InterferenceOptions& options) {
    if (!(options.volumeTolerance >= 0.0) || !(options.contactTolerance >= 0.0))
        return Error{ErrorCode::InvalidInput, "tolerances must be >= 0"};
    InterferenceReport rep;
    rep.parts = std::move(parts);
    const std::size_t n = rep.parts.size();
    auto sameTop = [&](std::size_t i, std::size_t j) {
        return !rep.parts[i].path.empty() && !rep.parts[j].path.empty() &&
               rep.parts[i].path[0] == rep.parts[j].path[0];
    };
    // Каждый этап ниже пишет только в свои ячейки (по детали или по кандидату); итог собирается
    // в порядке кандидатов — отчёт не зависит от числа потоков.
    detail::PairRunner runner(options.parallelPairs);
    try {
        // Габариты, расширенные на допуск касания: касающиеся детали остаются кандидатами.
        std::vector<Bnd_Box> boxes(n);
        runner.forEach(n, [&](int, std::size_t i) {
            BRepBndLib::AddOptimal(rep.parts[i].shape, boxes[i], false, false);
            boxes[i].Enlarge(std::max(options.contactTolerance, 1e-9));
        });
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = i + 1; j < n; ++j)
                if (options.includeSameTopLevel || !sameTop(i, j)) ++rep.totalPairs;

        // Сортировка по xmin и проход: пара — кандидат, если отрезки по X и габариты пересекаются.
        std::vector<std::size_t> order(n);
        std::iota(order.begin(), order.end(), 0);
        std::vector<double> xmin(n), xmax(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (boxes[i].IsVoid()) {
                xmin[i] = 1.0;
                xmax[i] = 0.0;
                continue;
            }
            double y0, z0, x1, y1, z1;
            boxes[i].Get(xmin[i], y0, z0, x1, y1, z1);
            xmax[i] = x1;
        }
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return xmin[a] < xmin[b]; });
        std::vector<std::pair<std::size_t, std::size_t>> candidates;
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t i = order[k];
            if (boxes[i].IsVoid()) continue;
            for (std::size_t m = k + 1; m < n; ++m) {
                const std::size_t j = order[m];
                if (xmin[j] > xmax[i]) break;
                if (boxes[j].IsVoid() || boxes[i].IsOut(boxes[j])) continue;
                if (!options.includeSameTopLevel && sameTop(i, j)) continue;
                candidates.emplace_back(std::min(i, j), std::max(i, j));
            }
        }
        std::sort(candidates.begin(), candidates.end());
        rep.candidatePairs = candidates.size();
        const std::size_t nc = candidates.size();

        // Для каждого кандидата (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 6):
        //  1) отбор по габаритам граней: если ни одна грань одной детали не подходит к габариту
        //     другой ближе допуска, границы далеко — пара либо вложена (точка внутри), либо пары нет;
        //  2) крупная деталь (больше kClipFaceCount граней, не меньше двух пар) один раз
        //     разрезается сеткой плоскостей на куски; для пары берутся куски, чей габарит
        //     пересекает габарит другой детали: A ∩ B лежит в них, а остальные куски дальше допуска;
        //  3) объём — сумма Common по парам кусков с пересекающимися габаритами (куски не
        //     перекрываются), касание — минимум BRepExtrema_DistShapeShape по тем же парам.
        const double faceEnlarge = std::max(options.contactTolerance, 1e-9);
        std::vector<std::size_t> pairsOf(n, 0);
        for (const auto& [i, j] : candidates) { ++pairsOf[i]; ++pairsOf[j]; }
        std::vector<std::size_t> used;  // детали хотя бы одного кандидата
        for (std::size_t p = 0; p < n; ++p)
            if (pairsOf[p] > 0) used.push_back(p);

        // Этап 1: габариты граней (только чтение формы).
        std::vector<PartFaces> faces(n);
        runner.forEach(used.size(), [&](int, std::size_t k) {
            prepareFaces(rep.parts[used[k]].shape, faceEnlarge, faces[used[k]]);
        });

        // Фильтр «крепёж в отверстиях»: цилиндры стержней стандартных изделий и отверстия деталей
        // их пар (только чтение формы).
        std::vector<char> isFastener(n, 0);
        std::vector<std::vector<detail::CylinderGroup>> shafts(n), holes(n);
        if (options.fastenerFilter) {
            for (std::size_t p = 0; p < n; ++p)
                isFastener[p] = rep.parts[p].fastener ||
                                std::find(options.fastenerDefinitions.begin(), options.fastenerDefinitions.end(),
                                          rep.parts[p].definition) != options.fastenerDefinitions.end();
            std::vector<char> withFastener(n, 0);
            for (const auto& [i, j] : candidates)
                if (isFastener[i] || isFastener[j]) withFastener[i] = withFastener[j] = 1;
            std::vector<std::size_t> need;
            for (std::size_t p = 0; p < n; ++p)
                if (withFastener[p]) need.push_back(p);
            runner.forEach(need.size(), [&](int, std::size_t k) {
                const std::size_t p = need[k];
                holes[p] = detail::findCylinderGroups(rep.parts[p].shape, true, kMinHoleCoverage);
                if (isFastener[p]) shafts[p] = detail::findCylinderGroups(rep.parts[p].shape, false, kMinHoleCoverage);
            });
        }

        // Этап 2: отбор по габаритам граней (классификация точки — только чтение).
        std::vector<char> kept(nc, 1);
        runner.forEach(nc, [&](int, std::size_t k) {
            const auto [i, j] = candidates[k];
            if (!faces[i].onlySolids || !faces[j].onlySolids) return;
            // Граница A далеко от B: B целиком внутри A или вне его (и дальше допуска).
            if (!anyFaceTouches(faces[i], boxes[j]) && !pointInside(rep.parts[j].shape, rep.parts[i].shape)) kept[k] = 0;
            else if (!anyFaceTouches(faces[j], boxes[i]) && !pointInside(rep.parts[i].shape, rep.parts[j].shape)) kept[k] = 0;
        });

        // Этап 3: куски крупных деталей, оставшихся хотя бы в одной паре.
        std::vector<std::size_t> gridParts;
        {
            std::vector<char> need(n, 0);
            for (std::size_t k = 0; k < nc; ++k) {
                if (!kept[k]) continue;
                for (const std::size_t p : {candidates[k].first, candidates[k].second})
                    if (faces[p].count > kClipFaceCount && pairsOf[p] > 1) need[p] = 1;
            }
            for (std::size_t p = 0; p < n; ++p)
                if (need[p]) gridParts.push_back(p);
        }
        std::vector<std::vector<Piece>> grids(n);
        std::vector<std::optional<std::string>> gridFailures(gridParts.size());
        runner.forEach(gridParts.size(), [&](int thread, std::size_t k) {
            const std::size_t p = gridParts[k];
            try {
                // Копия детали этого потока: Splitter двух экземпляров одной детали не идёт по
                // общей топологии на двух потоках.
                grids[p] = splitByGrid(runner.privateShape(thread, rep.parts[p].shape), boxes[p], faces[p].count,
                                       faceEnlarge);
            } catch (const Standard_Failure& e) {
                gridFailures[k] = e.what();
            } catch (const std::exception& e) {
                gridFailures[k] = e.what();
            }
        });
        for (const auto& f : gridFailures)
            if (f) return Error{ErrorCode::OperationFailed, "OCCT exception in interference check: " + *f};
        std::vector<Piece> whole(n);
        for (const std::size_t p : used) whole[p] = Piece{rep.parts[p].shape, boxes[p]};

        // Этап 4: объём и расстояние каждой оставшейся пары — на своём потоке, по копиям кусков
        // этого потока.
        struct Outcome {
            std::optional<InterferencePair> pair;
            std::optional<Error> error;
        };
        std::vector<Outcome> outcomes(nc);
        runner.forEach(nc, [&](int thread, std::size_t k) {
            if (!kept[k]) return;
            const auto [i, j] = candidates[k];
            Outcome& out = outcomes[k];
            try {
                std::optional<ThreadRing> ring;
                double outsideRing = 0.0;
                if (options.fastenerFilter && (isFastener[i] || isFastener[j])) {
                    for (const auto& [f, o] : {std::pair{i, j}, std::pair{j, i}}) {
                        if (!isFastener[f]) continue;
                        ring = findThreadRing(shafts[f], holes[o], options);
                        if (ring) break;
                    }
                }
                // Куски обеих деталей рядом с другой деталью (мелкая деталь — один кусок, она сама).
                auto local = [&](std::size_t p, const Bnd_Box& other) {
                    std::vector<const Piece*> pieces;
                    if (grids[p].empty()) {
                        pieces.push_back(&whole[p]);
                        return pieces;
                    }
                    for (const Piece& pc : grids[p])
                        if (!pc.box.IsOut(other)) pieces.push_back(&pc);
                    return pieces;
                };
                const auto pa = local(i, boxes[j]);
                const auto pb = local(j, boxes[i]);
                double volume = 0.0;
                std::vector<std::pair<const Piece*, const Piece*>> near;
                for (const Piece* x : pa)
                    for (const Piece* y : pb) {
                        if (x->box.IsOut(y->box)) continue;  // дальше допуска: ни объёма, ни касания
                        near.emplace_back(x, y);
                        auto common = kernel::booleanOp(kernel::BooleanType::Common, runner.privateShape(thread, x->shape),
                                                        runner.privateShape(thread, y->shape), options.boolean);
                        if (!common) {
                            out.error = Error{common.error().code, "intersection of '" + rep.parts[i].pathName + "' and '" +
                                                                       rep.parts[j].pathName + "': " + common.error().message};
                            return;
                        }
                        volume += common.value().volume;
                        if (ring && common.value().volume > 0.0 && !common.value().shape.IsNull())
                            outsideRing += volumeOutsideRing(common.value().shape, *ring, options.boolean, common.value().volume);
                    }
                if (volume > options.volumeTolerance) {
                    const bool thread = ring && outsideRing <= options.volumeTolerance + 1e-6 * volume;
                    out.pair = InterferencePair{i, j, thread ? ContactKind::FastenerThread : ContactKind::Interference,
                                                volume, 0.0, 0.0};
                    return;
                }
                if (!options.reportTouching || near.empty()) return;
                double distance = std::numeric_limits<double>::infinity();
                for (const auto& [x, y] : near) {
                    BRepExtrema_DistShapeShape dist;
                    dist.SetMultiThread(true);
                    dist.LoadS1(runner.privateShape(thread, x->shape));
                    dist.LoadS2(runner.privateShape(thread, y->shape));
                    dist.Perform();
                    if (!dist.IsDone()) {
                        out.error = Error{ErrorCode::OperationFailed, "distance between '" + rep.parts[i].pathName +
                                                                          "' and '" + rep.parts[j].pathName + "' failed"};
                        return;
                    }
                    distance = std::min(distance, dist.Value());
                }
                if (distance <= options.contactTolerance) {
                    ContactKind kind = ContactKind::Touching;
                    double area = 0.0;
                    if (options.separateCoincidentFaces) {
                        area = coincidentFaceArea(runner.privateShape(thread, rep.parts[i].shape),
                                                  runner.privateShape(thread, rep.parts[j].shape),
                                                  std::max(options.contactTolerance, 1e-7));
                        if (area >= options.coincidentAreaTolerance) kind = ContactKind::CoincidentFaces;
                    }
                    out.pair = InterferencePair{i, j, kind, std::max(volume, 0.0), distance, area};
                }
            } catch (const Standard_Failure& e) {
                out.error = Error{ErrorCode::OperationFailed, std::string("OCCT exception in interference check: ") + e.what()};
            } catch (const std::exception& e) {
                out.error = Error{ErrorCode::OperationFailed, std::string("exception in interference check: ") + e.what()};
            }
        });

        // Отчёт в порядке кандидатов, как у последовательного расчёта; ошибка — первая по этому порядку.
        for (const Outcome& o : outcomes) {
            if (o.error) return *o.error;
            if (!o.pair) continue;
            rep.pairs.push_back(*o.pair);
            if (o.pair->kind == ContactKind::Interference) rep.totalVolume += o.pair->volume;
            if (o.pair->kind == ContactKind::FastenerThread) rep.fastenerVolume += o.pair->volume;
        }
        if (options.sortByVolume) {
            auto rank = [](ContactKind k) {
                switch (k) {
                    case ContactKind::Interference: return 0;
                    case ContactKind::FastenerThread: return 1;
                    case ContactKind::CoincidentFaces: return 2;
                    case ContactKind::Touching: return 3;
                }
                return 4;
            };
            auto key = [](const InterferencePair& p) {
                return p.kind == ContactKind::CoincidentFaces ? p.coincidentArea : p.volume;
            };
            std::stable_sort(rep.pairs.begin(), rep.pairs.end(), [&](const InterferencePair& x, const InterferencePair& y) {
                if (rank(x.kind) != rank(y.kind)) return rank(x.kind) < rank(y.kind);
                return key(x) > key(y);
            });
        }
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception in interference check: ") + e.what()};
    }
    return rep;
}

}  // namespace bendcore::assembly_v2
