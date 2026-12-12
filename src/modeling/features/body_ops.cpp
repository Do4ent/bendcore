// Тела детали, этап A6: разделение (BRepAlgoAPI_Splitter), перемещение и сопряжение, масштаб
// (BRepBuilderAPI_Transform / BRepBuilderAPI_GTransform) и зеркальная деталь
// (docs/modeling/BODIES_LEVEL2.md).

#include "feature_common.hpp"

#include <BRepAdaptor_Surface.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_Result.hxx>
#include <BRepTools.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_GTrsf.hxx>
#include <gp_Mat.hxx>
#include <gp_Quaternion.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

bool geometricLess(const gp_Pnt& a, double sa, const gp_Pnt& b, double sb) {
    for (int i = 1; i <= 3; ++i) {
        const double d = a.Coord(i) - b.Coord(i);
        if (std::abs(d) > 1e-7) return d < 0;
    }
    return sa < sb;
}

// Тела (solid), которые содержит форма, без повторов.
std::vector<TopoDS_Shape> uniqueSolids(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> out;
    for (const TopoDS_Shape& x : solidsOf(s))
        if (!indexIn(out, x)) out.push_back(x);
    return out;
}

// Знаковое расстояние самой удалённой от грани-инструмента вершины части (по нормали грани в
// ближайшей точке); 0 — часть лежит на инструменте.
double sideDistance(const TopoDS_Shape& piece, const TopoDS_Face& tool) {
    double best = 0.0;
    ShapeMap vertices;
    TopExp::MapShapes(piece, TopAbs_VERTEX, vertices);
    for (int i = 1; i <= vertices.Extent(); ++i) {
        BRepExtrema_DistShapeShape dist(vertices(i), tool);
        if (!dist.IsDone() || dist.NbSolution() < 1) continue;
        const double d = dist.Value();
        if (d <= std::abs(best)) continue;
        const gp_Pnt onTool = dist.PointOnShape2(1);
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(vertices(i)));
        auto n = outwardNormal(tool, onTool);
        if (!n) continue;
        best = gp_Vec(onTool, p).Dot(gp_Vec(*n)) >= 0.0 ? d : -d;
    }
    return best;
}

struct Piece {
    TopoDS_Shape solid;
    gp_Pnt centre;
    double volume = 0.0;
};

}  // namespace

gp_Pnt volumeCentre(const TopoDS_Shape& body) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(body, props);
    return props.CentreOfMass();
}

const char* toString(MateType type) noexcept {
    switch (type) {
        case MateType::Coincident: return "coincident";
        case MateType::Aligned: return "aligned";
        case MateType::Concentric: return "concentric";
    }
    return "unknown";
}

// ---------------------------------------------------------------- разделение

Result<FeatureResult> splitBodies(const TopoDS_Shape& bodiesShape, const SplitParams& params) {
    if (std::string e = checkSolidInput(bodiesShape, "part"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (params.targets.empty()) return Error{ErrorCode::InvalidInput, "split needs at least one body to split"};
    if (params.tools.empty()) return Error{ErrorCode::InvalidInput, "split needs a tool: a plane, a face or a surface"};
    if (params.keep != SplitKeep::All && params.tools.size() != 1)
        return Error{ErrorCode::InvalidInput,
                     "keeping the parts of one side needs exactly one tool face; choose the parts to keep by their elements"};
    if (params.keep != SplitKeep::All && !params.keepElements.empty())
        return Error{ErrorCode::InvalidInput, "choose the kept parts either by side or by elements, not both"};
    try {
        const std::vector<TopoDS_Shape> bodies = solidsOf(bodiesShape);
        std::vector<TopoDS_Shape> targets;
        for (std::size_t i = 0; i < params.targets.size(); ++i) {
            auto b = bodyOf(bodies, params.targets[i], "split body");
            if (!b) return Error{ErrorCode::InvalidInput, "body #" + std::to_string(i) + ": " + b.error().message};
            if (!indexIn(targets, b.value())) targets.push_back(b.value());
        }
        // Грани инструмента, которых нет в детали, — самостоятельные формы: их образы в результате
        // получают роли и входят в историю; грань тела детали остаётся элементом входа.
        std::vector<TopoDS_Face> tools;
        std::vector<bool> standalone;
        for (const TopoDS_Face& f : params.tools) {
            if (f.IsNull()) return Error{ErrorCode::InvalidInput, "split tool face is null"};
            if (!isValidShape(f)) return Error{ErrorCode::InvalidInput, "split tool face is invalid (BRepCheck_Analyzer)"};
            tools.push_back(f);
            standalone.push_back(!containsSubShape(bodiesShape, f));
        }
        for (const auto& t : targets)
            for (const TopoDS_Face& f : tools)
                if (containsSubShape(t, f))
                    return Error{ErrorCode::InvalidInput, "a face of a split body cannot be its own tool"};

        BRepAlgoAPI_Splitter splitter;
        ShapeList args, toolList;
        for (const auto& t : targets) args.Append(t);
        for (const auto& f : tools) toolList.Append(f);
        splitter.SetArguments(args);
        splitter.SetTools(toolList);
        splitter.SetToFillHistory(true);
        splitter.Build();
        if (!splitter.IsDone() || splitter.HasErrors())
            return Error{ErrorCode::OperationFailed, "BRepAlgoAPI_Splitter failed: the tool does not split the body"};
        const History raw = splitter.History();
        if (raw.IsNull()) return Error{ErrorCode::OperationFailed, "BRepAlgoAPI_Splitter returned no history"};
        ShapeMap resMap;
        TopExp::MapShapes(splitter.Shape(), resMap);

        // Части каждого разделяемого тела.
        std::vector<std::vector<Piece>> pieces(targets.size());
        bool split = false;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            std::vector<TopoDS_Shape> solids;
            for (const TopoDS_Shape& img : raw->Modified(targets[i]))
                for (const TopoDS_Shape& s : uniqueSolids(img))
                    if (resMap.Contains(s) && !indexIn(solids, s)) solids.push_back(s);
            if (solids.empty() && resMap.Contains(targets[i])) solids.push_back(targets[i]);
            if (solids.empty())
                return Error{ErrorCode::OperationFailed, "the split removes body #" + std::to_string(i)};
            double sum = 0.0;
            for (const auto& s : solids) {
                Piece p{s, volumeCentre(s), volumeOf(s)};
                sum += p.volume;
                pieces[i].push_back(p);
            }
            const double whole = volumeOf(targets[i]);
            if (std::abs(sum - whole) > 1e-6 * std::max(1.0, whole))
                return Error{ErrorCode::OperationFailed, "the parts of body #" + std::to_string(i) +
                                                              " do not add up to its volume (" + std::to_string(sum) +
                                                              " against " + std::to_string(whole) + ")"};
            std::sort(pieces[i].begin(), pieces[i].end(), [](const Piece& a, const Piece& b) {
                return geometricLess(a.centre, a.volume, b.centre, b.volume);
            });
            split = split || pieces[i].size() > 1;
        }
        if (!split)
            return Error{ErrorCode::OperationFailed,
                         "the tool does not divide any body: it misses the bodies or does not cut them through"};

        // Образы элементов сохранения среди частей.
        std::vector<ShapeList> keepImages;
        for (std::size_t k = 0; k < params.keepElements.size(); ++k) {
            const TopoDS_Shape& e = params.keepElements[k];
            if (e.IsNull() || !BRepTools_History::IsSupportedType(e))
                return Error{ErrorCode::InvalidInput, "keep element #" + std::to_string(k) + " is not a face, edge or vertex"};
            bool onTarget = false;
            for (const auto& t : targets) onTarget = onTarget || containsSubShape(t, e);
            if (!onTarget)
                return Error{ErrorCode::InvalidInput, "keep element #" + std::to_string(k) + " is not on a split body"};
            ShapeList imgs;
            if (resMap.Contains(e)) imgs.Append(e);
            for (const TopoDS_Shape& m : raw->Modified(e)) imgs.Append(m);
            for (const TopoDS_Shape& g : raw->Generated(e)) imgs.Append(g);
            keepImages.push_back(std::move(imgs));
        }

        std::vector<TopoDS_Shape> parts;
        std::vector<TopoDS_Shape> kept;
        for (const auto& b : bodies) {
            auto it = std::find_if(targets.begin(), targets.end(), [&](const TopoDS_Shape& t) { return sameAs(t, b); });
            if (it == targets.end()) {
                parts.push_back(b);
                continue;
            }
            const std::size_t ti = static_cast<std::size_t>(it - targets.begin());
            // Элементы сохранения этого тела.
            std::vector<std::size_t> own;
            for (std::size_t k = 0; k < params.keepElements.size(); ++k)
                if (containsSubShape(b, params.keepElements[k])) own.push_back(k);
            std::size_t before = parts.size();
            for (const Piece& p : pieces[ti]) {
                bool keep = true;
                if (params.keep != SplitKeep::All) {
                    const double side = sideDistance(p.solid, tools.front());
                    if (side == 0.0)
                        return Error{ErrorCode::OperationFailed, "a part of the body lies on the tool: its side is undefined"};
                    keep = (side > 0.0) == (params.keep == SplitKeep::Positive);
                } else if (!own.empty()) {
                    keep = false;
                    for (std::size_t k : own)
                        for (const TopoDS_Shape& img : keepImages[k])
                            if (containsSubShape(p.solid, img)) keep = true;
                }
                if (keep) {
                    parts.push_back(p.solid);
                    kept.push_back(p.solid);
                }
            }
            if (parts.size() == before && pieces[ti].size() > 1 && params.keep == SplitKeep::All && !own.empty())
                return Error{ErrorCode::InvalidInput, "the kept elements designate no part of body #" + std::to_string(ti)};
        }
        if (parts.empty()) return Error{ErrorCode::InvalidInput, "cannot remove every body of the part"};

        FeatureResult out;
        // Результат: составное тел; история от разделяемых тел и самостоятельных граней инструмента.
        TopoDS_Compound inputs;
        BRep_Builder bb;
        bb.MakeCompound(inputs);
        for (const auto& t : targets) bb.Add(inputs, t);
        for (std::size_t i = 0; i < tools.size(); ++i)
            if (standalone[i]) bb.Add(inputs, tools[i]);
        const TopoDS_Shape finalShape = compoundOf(parts);
        out.history = normalizeHistory(inputs, finalShape, raw);
        auto fin = finishBodies(std::move(out), parts);
        if (!fin) return fin.error();
        out = std::move(fin).value();
        // Грань разреза: образы самостоятельных граней инструмента получают роли.
        ShapeMap finalMap;
        TopExp::MapShapes(out.shape, TopAbs_FACE, finalMap);
        for (std::size_t i = 0; i < tools.size(); ++i) {
            if (!standalone[i]) continue;
            std::vector<TopoDS_Shape> images;
            for (const ShapeList* list : {&out.history->Modified(tools[i]), &out.history->Generated(tools[i])})
                for (const TopoDS_Shape& f : *list)
                    if (f.ShapeType() == TopAbs_FACE && finalMap.Contains(f) && !indexIn(images, f)) images.push_back(f);
            std::sort(images.begin(), images.end(), [](const TopoDS_Shape& a, const TopoDS_Shape& b) {
                GProp_GProps ga, gb;
                BRepGProp::SurfaceProperties(a, ga);
                BRepGProp::SurfaceProperties(b, gb);
                return geometricLess(ga.CentreOfMass(), ga.Mass(), gb.CentreOfMass(), gb.Mass());
            });
            for (std::size_t k = 0; k < images.size(); ++k)
                out.roles.emplace_back(images[k], "Cut" + std::to_string(i + 1) + "." + std::to_string(k + 1));
        }
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("splitBodies", e.what())};
    }
}

// ---------------------------------------------------------------- перемещение

Result<FeatureResult> moveBodies(const TopoDS_Shape& bodiesShape, const std::vector<TopoDS_Shape>& selected,
                                 const gp_Trsf& trsf, bool copy) {
    if (std::string e = checkSolidInput(bodiesShape, "part"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (selected.empty()) return Error{ErrorCode::InvalidInput, "no body to move"};
    if (trsf.IsNegative() || std::abs(trsf.ScaleFactor() - 1.0) > 1e-9)
        return Error{ErrorCode::InvalidInput, "a body is moved by a rotation and a translation only"};
    try {
        const std::vector<TopoDS_Shape> bodies = solidsOf(bodiesShape);
        std::vector<TopoDS_Shape> sources;
        for (std::size_t i = 0; i < selected.size(); ++i) {
            auto b = bodyOf(bodies, selected[i], "moved body");
            if (!b) return Error{ErrorCode::InvalidInput, "body #" + std::to_string(i) + ": " + b.error().message};
            if (!indexIn(sources, b.value())) sources.push_back(b.value());
        }
        const double diag = std::max(1.0, boundingDiagonal(sources));
        // Тождественное преобразование: поворот на нулевой угол и нулевой перенос.
        if (trsf.Form() == gp_Identity || (trsf.TranslationPart().Modulus() < 1e-9 * diag &&
                                           std::abs(trsf.VectorialPart().Value(1, 1) + trsf.VectorialPart().Value(2, 2) +
                                                    trsf.VectorialPart().Value(3, 3) - 3.0) < 1e-12))
            return Error{ErrorCode::InvalidInput, "the move is zero: the bodies stay where they are"};
        FeatureResult out;
        out.history = newHistory();
        std::vector<TopoDS_Shape> parts;
        std::vector<TopoDS_Shape> tools;
        for (const auto& b : bodies) {
            if (!indexIn(sources, b)) {
                parts.push_back(b);
                continue;
            }
            auto c = transformCopy(b, trsf);
            if (!c) return c.error();
            for (const auto& [orig, img] : c.value().pairs) {
                if (copy) out.history->AddGenerated(orig, img);
                else out.history->AddModified(orig, img);
                out.images.emplace_back(orig, img);
            }
            if (copy) parts.push_back(b);
            parts.push_back(c.value().shape);
            tools.push_back(c.value().shape);
        }
        out.tool = compoundOf(tools);
        return finishBodies(std::move(out), parts);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("moveBodies", e.what())};
    }
}

Result<gp_Trsf> mateTransform(const TopoDS_Face& moving, const TopoDS_Face& fixed, MateType type, double distance) {
    if (moving.IsNull() || fixed.IsNull()) return Error{ErrorCode::InvalidInput, "mate faces must not be null"};
    if (!std::isfinite(distance)) return Error{ErrorCode::InvalidInput, "mate distance is not finite"};
    try {
        BRepAdaptor_Surface sm(moving, false), sf(fixed, false);
        gp_Trsf rotation;
        gp_Vec shift;
        if (type == MateType::Concentric) {
            auto axisOf = [](const BRepAdaptor_Surface& s) -> std::optional<gp_Ax1> {
                if (s.GetType() == GeomAbs_Cylinder) return s.Cylinder().Axis();
                if (s.GetType() == GeomAbs_Cone) return s.Cone().Axis();
                return std::nullopt;
            };
            auto a1 = axisOf(sm), a2 = axisOf(sf);
            if (!a1 || !a2)
                return Error{ErrorCode::Unsupported, "a concentric mate needs two cylindrical or conical faces"};
            const gp_Dir d1 = a1->Direction();
            const gp_Dir d2 = d1.Dot(a2->Direction()) >= 0.0 ? a2->Direction() : a2->Direction().Reversed();
            gp_Quaternion q;
            q.SetRotation(gp_Vec(d1), gp_Vec(d2));
            rotation.SetRotation(q);
            const gp_Pnt p1 = a1->Location().Transformed(rotation);
            const gp_Vec toAxis(a2->Location(), p1);
            const gp_Pnt onAxis = a2->Location().Translated(gp_Vec(d2) * toAxis.Dot(gp_Vec(d2)));
            shift = gp_Vec(p1, onAxis) + gp_Vec(d2) * distance;
        } else {
            if (sm.GetType() != GeomAbs_Plane || sf.GetType() != GeomAbs_Plane)
                return Error{ErrorCode::Unsupported, std::string("a ") + toString(type) + " mate needs two planar faces"};
            auto p1 = pointInsideFace(moving), p2 = pointInsideFace(fixed);
            if (!p1 || !p2) return Error{ErrorCode::InvalidInput, "a mate face has no interior point"};
            auto n1 = outwardNormal(moving, *p1), n2 = outwardNormal(fixed, *p2);
            if (!n1 || !n2) return Error{ErrorCode::InvalidInput, "a mate face has no defined normal"};
            const gp_Dir want = type == MateType::Coincident ? n2->Reversed() : *n2;
            gp_Quaternion q;
            q.SetRotation(gp_Vec(*n1), gp_Vec(want));
            // Вращение вокруг внутренней точки подвижной грани: положение грани в её плоскости сохраняется,
            // сопряжение двигает тело только вдоль нормали неподвижной грани.
            gp_Trsf toOrigin, back, spin;
            toOrigin.SetTranslation(gp_Vec(*p1, gp_Pnt(0, 0, 0)));
            back.SetTranslation(gp_Vec(gp_Pnt(0, 0, 0), *p1));
            spin.SetRotation(q);
            rotation = back;
            rotation.Multiply(spin);
            rotation.Multiply(toOrigin);
            const double current = gp_Vec(*p2, *p1).Dot(gp_Vec(*n2));
            shift = gp_Vec(*n2) * (distance - current);
        }
        gp_Trsf t;
        t.SetTranslation(shift);
        t.Multiply(rotation);
        return t;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("mateTransform", e.what())};
    }
}

// ---------------------------------------------------------------- масштаб

Result<FeatureResult> scaleBodies(const TopoDS_Shape& bodiesShape, const std::vector<TopoDS_Shape>& selected, double kx,
                                  double ky, double kz, const gp_Pnt& center, bool copy) {
    if (std::string e = checkSolidInput(bodiesShape, "part"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (selected.empty()) return Error{ErrorCode::InvalidInput, "no body to scale"};
    for (double k : {kx, ky, kz})
        if (!std::isfinite(k) || k < 1e-6 || k > 1e6)
            return Error{ErrorCode::InvalidInput, "scale factors must be in [1e-6, 1e6]; a mirror image is made by the mirror"};
    const bool uniform = std::abs(kx - ky) <= 1e-12 * kx && std::abs(kx - kz) <= 1e-12 * kx;
    if (uniform && std::abs(kx - 1.0) < 1e-12) return Error{ErrorCode::InvalidInput, "the scale factor is 1: nothing changes"};
    try {
        const std::vector<TopoDS_Shape> bodies = solidsOf(bodiesShape);
        std::vector<TopoDS_Shape> sources;
        for (std::size_t i = 0; i < selected.size(); ++i) {
            auto b = bodyOf(bodies, selected[i], "scaled body");
            if (!b) return Error{ErrorCode::InvalidInput, "body #" + std::to_string(i) + ": " + b.error().message};
            if (!indexIn(sources, b.value())) sources.push_back(b.value());
        }
        FeatureResult out;
        out.history = newHistory();
        std::vector<TopoDS_Shape> parts, tools;
        for (const auto& b : bodies) {
            if (!indexIn(sources, b)) {
                parts.push_back(b);
                continue;
            }
            TopoDS_Shape scaled;
            std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>> pairs;
            if (uniform) {
                gp_Trsf t;
                t.SetScale(center, kx);
                auto c = transformCopy(b, t);
                if (!c) return c.error();
                scaled = c.value().shape;
                pairs = std::move(c.value().pairs);
            } else {
                gp_GTrsf g;
                g.SetVectorialPart(gp_Mat(kx, 0, 0, 0, ky, 0, 0, 0, kz));
                g.SetTranslationPart(gp_XYZ(center.X() * (1.0 - kx), center.Y() * (1.0 - ky), center.Z() * (1.0 - kz)));
                BRepBuilderAPI_GTransform tr(b, g, true);
                if (!tr.IsDone()) return Error{ErrorCode::OperationFailed, "BRepBuilderAPI_GTransform failed"};
                scaled = tr.Shape();
                // The meshes of the source (viewport, export) stay on the edges as polygons on a triangulation
                // that no longer fits the stretched surfaces: the check refuses them. The result is meshed again when needed.
                BRepTools::Clean(scaled);
                for (TopAbs_ShapeEnum type : {TopAbs_SOLID, TopAbs_FACE, TopAbs_EDGE, TopAbs_VERTEX}) {
                    ShapeMap m;
                    TopExp::MapShapes(b, type, m);
                    for (int i = 1; i <= m.Extent(); ++i) {
                        TopoDS_Shape img = tr.ModifiedShape(m(i));
                        if (!img.IsNull()) pairs.emplace_back(m(i), img);
                    }
                }
                if (!isValidShape(scaled)) {
                    BRepCheck_Analyzer analyzer(scaled, true, true);
                    int badFaces = 0, badEdges = 0;
                    for (TopExp_Explorer ex(scaled, TopAbs_FACE); ex.More(); ex.Next())
                        if (!analyzer.IsValid(ex.Current())) ++badFaces;
                    for (TopExp_Explorer ex(scaled, TopAbs_EDGE); ex.More(); ex.Next())
                        if (!analyzer.IsValid(ex.Current())) ++badEdges;
                    return Error{ErrorCode::OperationFailed, "the affine scaling produced an invalid body: " +
                                                                 std::to_string(badFaces) + " faces and " + std::to_string(badEdges) +
                                                                 " edges fail the check"};
                }
            }
            for (const auto& [orig, img] : pairs) {
                if (copy) out.history->AddGenerated(orig, img);
                else out.history->AddModified(orig, img);
                out.images.emplace_back(orig, img);
            }
            if (copy) parts.push_back(b);
            parts.push_back(scaled);
            tools.push_back(scaled);
        }
        out.tool = compoundOf(tools);
        return finishBodies(std::move(out), parts);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("scaleBodies", e.what())};
    }
}

// ---------------------------------------------------------------- зеркальная деталь

Result<FeatureResult> mirrorPart(const TopoDS_Shape& bodiesShape, const gp_Ax2& plane) {
    if (std::string e = checkSolidInput(bodiesShape, "part"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    try {
        gp_Trsf t;
        t.SetMirror(plane);
        const std::vector<TopoDS_Shape> bodies = solidsOf(bodiesShape);
        FeatureResult out;
        out.history = newHistory();
        std::vector<TopoDS_Shape> parts;
        for (const auto& b : bodies) {
            auto c = transformCopy(b, t);
            if (!c) return c.error();
            for (const auto& [orig, img] : c.value().pairs) {
                out.history->AddModified(orig, img);
                out.images.emplace_back(orig, img);
            }
            parts.push_back(c.value().shape);
        }
        return finishBodies(std::move(out), parts);
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("mirrorPart", e.what())};
    }
}

}  // namespace bendcore::modeling
