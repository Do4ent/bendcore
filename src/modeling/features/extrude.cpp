// Выдавливание и вырез выдавливанием (docs/modeling/FEATURES.md, раздел 2).

#include "feature_common.hpp"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <BRepOffsetAPI_DraftAngle.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <GeomLib_IsPlanarSurface.hxx>
#include <Geom_Surface.hxx>
#include <BRepTools.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <cmath>
#include <variant>

namespace bendcore::modeling {

namespace {

using namespace detail;

bool finitePositive(double v) { return std::isfinite(v) && v > 0.0; }

// Половина выдавливания: призма от lo до hi вдоль dir с уклоном вокруг нейтральной плоскости.
struct Half {
    TopoDS_Shape shape;
    History history;
    TopoDS_Shape first, last;  // торцы призмы (до уклона)
};

}  // namespace

Result<FeatureResult> extrude(const Profile& profile, const TopoDS_Shape& target, const ExtrudeParams& p) {
    auto pln = validateProfile(profile);
    if (!pln) return pln.error();

    const bool limitFaceExtent = p.extent == ExtentType::UpToFace || p.extent == ExtentType::UpToSurface ||
                                 p.extent == ExtentType::OffsetFromFace;
    const bool upToBody = p.extent == ExtentType::UpToBody;
    const bool through = p.extent == ExtentType::ThroughAll || p.extent == ExtentType::ThroughAllBoth;
    switch (p.extent) {
        case ExtentType::Blind:
        case ExtentType::Symmetric:
            if (!finitePositive(p.distance)) return Error{ErrorCode::InvalidInput, "extrude distance must be > 0"};
            break;
        case ExtentType::TwoSided:
            if (!(std::isfinite(p.distance) && std::isfinite(p.distance2) && p.distance >= 0.0 && p.distance2 >= 0.0))
                return Error{ErrorCode::InvalidInput, "two-sided distances must be >= 0"};
            if (!(p.distance + p.distance2 > 0.0))
                return Error{ErrorCode::InvalidInput, "two-sided extrude has zero total length"};
            break;
        default: break;
    }
    for (double a : {p.draftAngle, p.draftAngle2})
        if (!(std::isfinite(a) && a >= 0.0 && a < M_PI / 2))
            return Error{ErrorCode::InvalidInput, "draft angle must be in [0, pi/2)"};
    const bool twoDirections = p.extent == ExtentType::Symmetric || p.extent == ExtentType::TwoSided ||
                               p.extent == ExtentType::ThroughAllBoth;
    if (p.draftAngle2 > 0.0 && !twoDirections)
        return Error{ErrorCode::Unsupported, "the draft of the second direction needs a two-sided extent"};
    const bool draft = p.draftAngle > 0.0 || p.draftAngle2 > 0.0;
    if (p.thin) {
        if (!finitePositive(p.thin->thickness)) return Error{ErrorCode::InvalidInput, "thin wall thickness must be > 0"};
        if (draft) return Error{ErrorCode::Unsupported, "thin wall together with draft is not supported"};
    }
    if (!target.IsNull()) {
        if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    } else if (p.mode == FeatureMode::Cut) {
        return Error{ErrorCode::InvalidInput, "cut requires a target body"};
    }
    if (through && target.IsNull()) return Error{ErrorCode::InvalidInput, "through-all extent requires a target body"};
    if (limitFaceExtent && p.limit.IsNull()) return Error{ErrorCode::InvalidInput, "up-to extent requires a limit face"};
    if (upToBody) {
        if (p.limitBody.IsNull()) return Error{ErrorCode::InvalidInput, "up-to-body extent requires a limit body"};
        if (std::string e = checkSolidInput(p.limitBody, "limit body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    }
    if (p.extent == ExtentType::UpToVertex && !p.endVertex)
        return Error{ErrorCode::InvalidInput, "up-to-vertex extent requires a vertex"};
    if (p.extent == ExtentType::OffsetFromFace && !std::isfinite(p.endOffset))
        return Error{ErrorCode::InvalidInput, "offset from the limit face must be finite"};
    if (p.start == StartType::Offset && !std::isfinite(p.startOffset))
        return Error{ErrorCode::InvalidInput, "start offset must be finite"};
    if (p.start == StartType::Vertex && !p.startVertex)
        return Error{ErrorCode::InvalidInput, "start from a vertex requires a vertex"};
    if (p.start == StartType::Surface && p.startFace.IsNull())
        return Error{ErrorCode::InvalidInput, "start from a surface requires a face"};

    try {
        const gp_Dir dir = p.reversed ? profile.placement.Direction().Reversed() : profile.placement.Direction();
        const gp_Pnt origin = profile.placement.Location();
        const double diag = boundingDiagonal({profile.face, target, p.limit, p.limitBody, p.startFace});
        const double margin = 1.0 + 0.01 * diag;
        auto along = [&](const gp_Pnt& q) { return gp_Vec(origin, q).Dot(gp_Vec(dir)); };

        // ---- начало: плоскость s0 вдоль направления, либо поверхность (обрезка призмы)
        double s0 = 0.0;
        TopoDS_Face startSurface;  // продолженная поверхность начала (не плоскость, параллельная эскизу)
        // Опорная точка профиля — центр масс (для луча к поверхности начала и продолжения граней).
        const gp_Pnt inside = [&] {
            GProp_GProps g;
            BRepGProp::SurfaceProperties(profile.face, g);
            return g.CentreOfMass();
        }();
        switch (p.start) {
            case StartType::SketchPlane: break;
            case StartType::Offset: s0 = p.startOffset; break;
            case StartType::Vertex: s0 = along(*p.startVertex); break;
            case StartType::Surface: {
                opencascade::handle<Geom_Surface> surf = BRep_Tool::Surface(p.startFace);
                GeomLib_IsPlanarSurface planar(surf, 1e-7);
                if (planar.IsPlanar() && planar.Plan().Axis().Direction().IsParallel(dir, 1e-9)) {
                    s0 = along(planar.Plan().Location());
                    break;
                }
                const auto hit = lineSurfaceHit(p.startFace, inside, dir);
                if (!hit) return Error{ErrorCode::InvalidInput, "the start surface is not crossed by the line through the profile"};
                s0 = along(inside) + *hit;
                auto ext = extendFace(p.startFace, 3.0 * diag + std::abs(s0) + margin, inside);
                if (!ext) return ext.error();
                startSurface = ext.value();
                break;
            }
        }
        if (!startSurface.IsNull() && (p.extent == ExtentType::Symmetric || p.extent == ExtentType::ThroughAllBoth ||
                                       (p.extent == ExtentType::TwoSided && p.distance2 > 0.0)))
            return Error{ErrorCode::Unsupported,
                         "a start surface that is not a plane parallel to the sketch supports only one-directional extents"};

        // ---- окончание
        TopoDS_Face endFace;  // грань-ограничитель (с продолжением / смещением)
        double fLo = s0, fHi = s0, bLo = s0;
        bool hasForward = true, hasBackward = false;
        switch (p.extent) {
            case ExtentType::Blind: fHi = s0 + p.distance; break;
            case ExtentType::Symmetric:
                fHi = s0 + p.distance / 2;
                bLo = s0 - p.distance / 2;
                hasBackward = true;
                break;
            case ExtentType::TwoSided:
                hasForward = p.distance > 0.0;
                hasBackward = p.distance2 > 0.0;
                fHi = s0 + p.distance;
                bLo = s0 - p.distance2;
                break;
            case ExtentType::ThroughAll:
            case ExtentType::ThroughAllBoth: {
                double lo, hi;
                projectionRange(target, origin, dir, lo, hi);
                if (hi <= s0 + 1e-7) return Error{ErrorCode::InvalidInput, "target body lies behind the start plane"};
                fHi = hi + margin;
                if (p.extent == ExtentType::ThroughAllBoth) {
                    bLo = std::min(lo, s0) - margin;
                    hasBackward = true;
                }
                break;
            }
            case ExtentType::UpToFace:
            case ExtentType::UpToSurface:
            case ExtentType::OffsetFromFace:
            case ExtentType::UpToBody: {
                double lo, hi;
                if (upToBody) {
                    projectionRange(p.limitBody, origin, dir, lo, hi);
                } else if (p.extent == ExtentType::UpToFace) {
                    endFace = p.limit;
                    projectionRange(p.limit, origin, dir, lo, hi);
                } else {
                    projectionRange(p.limit, origin, dir, lo, hi);
                    auto ext = extendFace(p.limit, 2.0 * diag + std::abs(hi) + std::abs(p.endOffset) + margin, inside);
                    if (!ext) return ext.error();
                    endFace = ext.value();
                    if (p.extent == ExtentType::OffsetFromFace) {
                        auto off = offsetFace(p.limit, endFace, p.endOffset);
                        if (!off) return off.error();
                        endFace = off.value();
                        projectionRange(endFace, origin, dir, lo, hi);
                    }
                }
                if (hi <= s0 + 1e-7) return Error{ErrorCode::InvalidInput, "limit lies behind the start plane"};
                fHi = hi + diag + margin;
                break;
            }
            case ExtentType::UpToVertex: {
                const double tv = along(*p.endVertex);
                if (tv <= s0 + 1e-7) return Error{ErrorCode::InvalidInput, "the end vertex lies behind the start plane"};
                fHi = tv;
                break;
            }
        }
        if (!startSurface.IsNull()) fLo = s0 - 2.0 * diag - 2.0 * margin;  // призма заходит за поверхность

        // ---- построение
        auto makeHalf = [&](double lo, double hi, double angle, DraftDirection dd, bool backward) -> Result<Half> {
            gp_Trsf shift;
            shift.SetTranslation(gp_Vec(dir) * lo);
            auto base = transformCopy(profile.face, shift);
            if (!base) return base.error();
            BRepPrimAPI_MakePrism prism(base.value().shape, gp_Vec(dir) * (hi - lo), false, true);
            if (!prism.IsDone()) return Error{ErrorCode::OperationFailed, "BRepPrimAPI_MakePrism failed"};
            Half h;
            h.shape = prism.Shape();
            h.history = sweepHistory(prism, h.shape, base.value());
            h.first = prism.FirstShape();
            h.last = prism.LastShape();
            if (angle > 0.0) {
                const gp_Dir pull = backward ? dir.Reversed() : dir;
                const gp_Pln neutral(gp_Pnt(origin.XYZ() + dir.XYZ() * s0), dir);
                // DraftAngle: положительный угол наклоняет грань внутрь тела по ходу pull
                // (проверено тестом объёма усечённой пирамиды); Outward — отрицательный угол.
                const double signedAngle = dd == DraftDirection::Inward ? angle : -angle;
                BRepOffsetAPI_DraftAngle da(h.shape);
                for (TopExp_Explorer ex(h.shape, TopAbs_FACE); ex.More(); ex.Next()) {
                    if (ex.Current().IsSame(h.first) || ex.Current().IsSame(h.last)) continue;
                    da.Add(TopoDS::Face(ex.Current()), pull, signedAngle, neutral);
                    if (!da.AddDone())
                        return Error{ErrorCode::OperationFailed, "draft cannot be applied to a side face of the extrusion"};
                }
                da.Build();
                if (!da.IsDone()) return Error{ErrorCode::OperationFailed, "BRepOffsetAPI_DraftAngle failed"};
                History dh = algoHistory(h.shape, da);
                h.shape = da.Shape();
                mergeInto(h.history, dh);
            }
            return h;
        };

        TopoDS_Shape tool;
        History history;
        std::vector<std::string> warnings;
        TopoDS_Shape firstCap, lastCap;  // торцы единой призмы (для тонкостенного)
        const double fStart = startSurface.IsNull() ? s0 : fLo;
        if (draft && hasForward && hasBackward) {
            auto a = makeHalf(fStart, fHi, p.draftAngle, p.draftDirection, false);
            if (!a) return a.error();
            auto b = makeHalf(bLo, s0, p.draftAngle2, p.draftDirection2, true);
            if (!b) return b.error();
            TopoDS_Compound both;
            BRep_Builder bb;
            bb.MakeCompound(both);
            bb.Add(both, a.value().shape);
            bb.Add(both, b.value().shape);
            auto fused = booleanWithHistory(kernel::BooleanType::Fuse, {a.value().shape}, {b.value().shape}, true, true);
            if (!fused) return Error{fused.error().code, "two-sided draft: " + fused.error().message};
            if (countSolids(fused.value().shape) != 1)
                return Error{ErrorCode::OperationFailed, "the two drafted halves do not form one solid"};
            history = combineHistories({profile.face}, {a.value().history, b.value().history}, both);
            mergeInto(history, fused.value().history);
            tool = fused.value().shape;
            warnings = fused.value().warnings;
        } else if (draft) {
            // Одна сторона: вперёд или назад.
            const bool backward = !hasForward;
            auto h = backward ? makeHalf(bLo, s0, p.draftAngle2, p.draftDirection2, true)
                              : makeHalf(fStart, hasBackward ? s0 : fHi, p.draftAngle, p.draftDirection, false);
            if (!h) return h.error();
            tool = h.value().shape;
            history = h.value().history;
            firstCap = h.value().first;
            lastCap = h.value().last;
        } else {
            const double lo = hasBackward ? bLo : fStart;
            const double hi = hasForward ? fHi : s0;
            gp_Trsf shift;
            shift.SetTranslation(gp_Vec(dir) * lo);
            auto base = transformCopy(profile.face, shift);
            if (!base) return base.error();
            BRepPrimAPI_MakePrism prism(base.value().shape, gp_Vec(dir) * (hi - lo), false, true);
            if (!prism.IsDone()) return Error{ErrorCode::OperationFailed, "BRepPrimAPI_MakePrism failed"};
            tool = prism.Shape();
            history = sweepHistory(prism, tool, base.value());
            firstCap = prism.FirstShape();
            lastCap = prism.LastShape();
        }

        if (p.thin) {
            ShapeList caps;
            caps.Append(firstCap);
            caps.Append(lastCap);
            const double offset = p.thin->side == ThinSide::Inside ? -p.thin->thickness : p.thin->thickness;
            BRepOffsetAPI_MakeThickSolid thick;
            thick.MakeThickSolidByJoin(tool, caps, offset, 1e-6, BRepOffset_Skin, false, false, GeomAbs_Intersection);
            if (!thick.IsDone()) return Error{ErrorCode::OperationFailed, "thin wall: BRepOffsetAPI_MakeThickSolid failed"};
            History th = algoHistory(tool, thick);
            tool = thick.Shape();
            mergeInto(history, th);
        }

        // ---- обрезка: поверхность начала, грань / тело / смещённая поверхность окончания
        auto trimWith = [&](const TopoDS_Shape& cutter, const char* what, bool startSide, double expectedBound) -> Result<std::monostate> {
            auto trim = booleanWithHistory(kernel::BooleanType::Cut, {tool}, {cutter}, true, false);
            if (!trim) return Error{trim.error().code, std::string(what) + ": " + trim.error().message};
            TopoDS_Shape result = trim.value().shape;
            if (countSolids(result) != 1) {
                // Тело-ограничитель мог разрезать призму: остаются части, примыкающие к началу.
                std::vector<TopoDS_Shape> keep;
                for (TopExp_Explorer ex(result, TopAbs_SOLID); ex.More(); ex.Next()) {
                    double lo, hi;
                    projectionRange(ex.Current(), origin, dir, lo, hi);
                    if (std::abs(lo - fStart) < 0.5 * margin) keep.push_back(ex.Current());
                }
                if (keep.size() != 1)
                    return Error{ErrorCode::OperationFailed, std::string(what) + " produced " +
                                                                 std::to_string(countSolids(result)) + " solids"};
                result = keep.front();
            }
            double lo, hi;
            projectionRange(result, origin, dir, lo, hi);
            if (startSide ? lo <= expectedBound + 0.5 * margin : hi >= expectedBound - 0.5 * margin)
                return Error{ErrorCode::InvalidInput, "profile is not fully bounded by the limit"};
            mergeInto(history, trim.value().history);
            for (const auto& cap : trim.value().untrackedImages) history->AddGenerated(profile.face, cap);
            warnings.insert(warnings.end(), trim.value().warnings.begin(), trim.value().warnings.end());
            tool = result;
            return std::monostate{};
        };

        if (!startSurface.IsNull()) {
            BRepPrimAPI_MakePrism behind(startSurface, gp_Vec(dir.Reversed()) * (fHi - fLo + 2.0 * diag + 2.0 * margin), false, true);
            if (!behind.IsDone()) return Error{ErrorCode::OperationFailed, "cannot sweep the start surface"};
            auto st = trimWith(behind.Shape(), "start trim", true, fLo);
            if (!st) return st.error();
        }
        if (limitFaceExtent) {
            BRepPrimAPI_MakePrism beyond(endFace, gp_Vec(dir) * (fHi - fStart + diag + margin), false, true);
            if (!beyond.IsDone()) return Error{ErrorCode::OperationFailed, "cannot sweep the limit face"};
            auto st = trimWith(beyond.Shape(), "up-to trim", false, fHi);
            if (!st) return st.error();
        } else if (upToBody) {
            auto st = trimWith(p.limitBody, "up-to-body trim", false, fHi);
            if (!st) return st.error();
        }

        return detail::applyTool(p.mode, target, tool, history, std::move(warnings));
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("extrude", e.what())};
    }
}

}  // namespace bendcore::modeling
