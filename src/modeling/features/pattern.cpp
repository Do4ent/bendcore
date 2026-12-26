// Линейный и круговой массивы, зеркало операции и тела (docs/modeling/FEATURES.md, раздел 6).

#include "feature_common.hpp"

#include <bendcore/modeling/pattern_level2.hpp>

#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cmath>

namespace bendcore::modeling {

using namespace detail;

namespace {

// Экземпляр: инструмент и преобразование (у обычных массивов инструмент один на все копии).
struct CopyItem {
    TopoDS_Shape tool;
    gp_Trsf transform;
};

// Копии инструмента по преобразованиям и одна булева операция mode с target.
Result<FeatureResult> applyItems(const TopoDS_Shape& target, const TopoDS_Shape& seedTool, FeatureMode mode,
                                 const std::vector<CopyItem>& items) {
    if (std::string e = checkSolidInput(target, "target body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (std::string e = checkSolidInput(seedTool, "tool body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    if (items.empty()) return Error{ErrorCode::InvalidInput, "pattern has no instances besides the seed"};
    if (items.size() > kMaxPatternInstances)
        return Error{ErrorCode::InvalidInput, "pattern has " + std::to_string(items.size()) + " instances, the limit is " +
                                                  std::to_string(kMaxPatternInstances)};
    try {
        std::vector<TopoDS_Shape> copies;
        std::vector<std::pair<TopoDS_Shape, TopoDS_Shape>> pairs;
        std::vector<gp_Trsf> transforms;
        BRep_Builder bb;
        TopoDS_Compound compound;
        bb.MakeCompound(compound);
        for (const auto& item : items) {
            if (!item.tool.IsEqual(seedTool)) {
                if (std::string e = checkSolidInput(item.tool, "tool body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
            }
            auto c = transformCopy(item.tool, item.transform);
            if (!c) return c.error();
            copies.push_back(c.value().shape);
            transforms.push_back(item.transform);
            bb.Add(compound, c.value().shape);
            pairs.insert(pairs.end(), c.value().pairs.begin(), c.value().pairs.end());
        }
        if (mode == FeatureMode::NewBody || countSolids(target) > 1) {
            // Копии — новые тела или многотельная цель: applyTool (тела не сливаются между собой).
            auto applied = applyTool(mode, target, compound, History(), {});
            if (!applied) {
                if (mode == FeatureMode::Cut && applied.error().message.find("does not intersect") != std::string::npos)
                    return Error{ErrorCode::OperationFailed, "pattern instances do not intersect the target body"};
                return applied.error();
            }
            FeatureResult out = std::move(applied).value();
            addCopyGenerations(out.history, pairs, out.shape, out.history);
            out.copies = transforms;
            return out;
        }
        const kernel::BooleanType type = mode == FeatureMode::Boss ? kernel::BooleanType::Fuse : kernel::BooleanType::Cut;
        auto step = booleanWithHistory(type, {target}, copies, true, true);
        if (!step) return step.error();
        BooleanStep& st = step.value();
        if (std::string pr = checkSolidResult(st.shape); !pr.empty()) return Error{ErrorCode::OperationFailed, pr};
        if (mode == FeatureMode::Cut) {
            const double vt = volumeOf(target), vr = volumeOf(st.shape);
            if (std::abs(vt - vr) <= 1e-9 * std::max(1.0, vt))
                return Error{ErrorCode::OperationFailed, "pattern instances do not intersect the target body"};
        }
        FeatureResult out;
        out.shape = st.shape;
        out.tool = compound;
        out.history = st.history;
        out.warnings = st.warnings;
        addCopyGenerations(out.history, pairs, out.shape, st.history);
        out.copies = transforms;
        const int solids = countSolids(out.shape);
        if (solids > 1) out.warnings.push_back("result has " + std::to_string(solids) + " solids");
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("pattern", e.what())};
    }
}

Result<FeatureResult> applyCopies(const TopoDS_Shape& target, const TopoDS_Shape& tool, FeatureMode mode,
                                  const std::vector<gp_Trsf>& transforms) {
    std::vector<CopyItem> items;
    items.reserve(transforms.size());
    for (const auto& t : transforms) items.push_back({tool, t});
    return applyItems(target, tool, mode, items);
}

// Копии инструмента с выбором экземпляров: all[k] — преобразование экземпляра k.
Result<FeatureResult> applySelected(const TopoDS_Shape& target, const TopoDS_Shape& tool, FeatureMode mode,
                                    const std::vector<gp_Trsf>& all, const InstanceSelection& selection) {
    if (selection.empty()) {
        std::vector<gp_Trsf> copies;
        for (const gp_Trsf& t : all)
            if (!isIdentityTrsf(t)) copies.push_back(t);
        return applyCopies(target, tool, mode, copies);
    }
    if (std::string e = checkSolidInput(tool, "tool body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    const gp_Pnt anchor = selection.anchor ? *selection.anchor : centerOfMass(tool);
    auto chosen = selectInstances(all, selection, anchor);
    if (!chosen) return chosen.error();
    return applyCopies(target, tool, mode, chosen.value());
}

bool finiteNonZero(double v) { return std::isfinite(v) && v != 0.0; }

}  // namespace

Result<FeatureResult> linearPattern(const TopoDS_Shape& target, const TopoDS_Shape& tool, FeatureMode mode,
                                    const LinearPatternParams& p) {
    if (p.count1 < 1 || p.count2 < 1) return Error{ErrorCode::InvalidInput, "pattern counts must be >= 1"};
    if (p.count1 > 1 && !finiteNonZero(p.spacing1)) return Error{ErrorCode::InvalidInput, "spacing1 must be non-zero"};
    const int n2 = p.direction2 ? p.count2 : 1;
    if (n2 > 1 && !finiteNonZero(p.spacing2)) return Error{ErrorCode::InvalidInput, "spacing2 must be non-zero"};
    if (p.direction2 && p.direction1.IsParallel(*p.direction2, 1e-9))
        return Error{ErrorCode::InvalidInput, "pattern directions must not be parallel"};
    std::vector<gp_Trsf> transforms;
    for (int j = 0; j < n2; ++j)
        for (int i = 0; i < p.count1; ++i) {
            gp_Trsf t;
            if (i != 0 || j != 0) {
                gp_Vec v = gp_Vec(p.direction1) * (p.spacing1 * i);
                if (p.direction2) v += gp_Vec(*p.direction2) * (p.spacing2 * j);
                t.SetTranslation(v);
            }
            transforms.push_back(t);
        }
    return applySelected(target, tool, mode, transforms, p.instances);
}

Result<FeatureResult> circularPattern(const TopoDS_Shape& target, const TopoDS_Shape& tool, FeatureMode mode,
                                      const CircularPatternParams& p) {
    if (p.count < 2) return Error{ErrorCode::InvalidInput, "circular pattern count must be >= 2"};
    if (!finiteNonZero(p.angle)) return Error{ErrorCode::InvalidInput, "circular pattern angle must be non-zero"};
    double step = p.angle;
    if (p.equalSpacing) {
        if (std::abs(p.angle) > 2.0 * M_PI + 1e-12)
            return Error{ErrorCode::InvalidInput, "total pattern angle must not exceed 2*pi"};
        step = std::abs(std::abs(p.angle) - 2.0 * M_PI) < 1e-12 ? p.angle / p.count : p.angle / (p.count - 1);
    } else if (std::abs(step) * (p.count - 1) >= 2.0 * M_PI - 1e-12) {
        return Error{ErrorCode::InvalidInput, "circular pattern instances overlap after a full turn"};
    }
    std::vector<gp_Trsf> transforms;
    for (int i = 0; i < p.count; ++i) {
        gp_Trsf t;
        if (i != 0) t.SetRotation(p.axis, step * i);
        transforms.push_back(t);
    }
    return applySelected(target, tool, mode, transforms, p.instances);
}

Result<FeatureResult> mirrorFeature(const TopoDS_Shape& target, const TopoDS_Shape& tool, FeatureMode mode,
                                    const gp_Ax2& plane) {
    gp_Trsf t;
    t.SetMirror(plane);
    return applyCopies(target, tool, mode, {t});
}

Result<FeatureResult> mirrorBody(const TopoDS_Shape& body, const gp_Ax2& plane, bool merge) {
    if (std::string e = checkSolidInput(body, "body"); !e.empty()) return Error{ErrorCode::InvalidInput, e};
    try {
        gp_Trsf t;
        t.SetMirror(plane);
        auto copy = transformCopy(body, t);
        if (!copy) return copy.error();
        FeatureResult out;
        out.copies = {t};
        if (!merge) {
            BRep_Builder bb;
            TopoDS_Compound compound;
            bb.MakeCompound(compound);
            bb.Add(compound, body);
            bb.Add(compound, copy.value().shape);
            if (std::string pr = checkSolidResult(compound); !pr.empty()) return Error{ErrorCode::OperationFailed, pr};
            out.shape = compound;
            out.history = newHistory();
            for (const auto& [orig, cp] : copy.value().pairs) out.history->AddGenerated(orig, cp);
            return out;
        }
        auto step = booleanWithHistory(kernel::BooleanType::Fuse, {body}, {copy.value().shape}, true, true);
        if (!step) return step.error();
        if (std::string pr = checkSolidResult(step.value().shape); !pr.empty())
            return Error{ErrorCode::OperationFailed, pr};
        out.shape = step.value().shape;
        out.history = step.value().history;
        out.warnings = step.value().warnings;
        addCopyGenerations(out.history, copy.value().pairs, out.shape, step.value().history);
        const int solids = countSolids(out.shape);
        if (solids > 1) out.warnings.push_back("mirrored body does not touch the original: " + std::to_string(solids) +
                                               " solids");
        return out;
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, occtMessage("mirrorBody", e.what())};
    }
}


gp_Pnt centerOfMass(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.CentreOfMass();
}

bool isIdentityTrsf(const gp_Trsf& t) {
    const gp_Pnt probes[4] = {gp_Pnt(0, 0, 0), gp_Pnt(1, 0, 0), gp_Pnt(0, 1, 0), gp_Pnt(0, 0, 1)};
    for (const gp_Pnt& p : probes)
        if (p.Distance(p.Transformed(t)) > 1e-9) return false;
    return true;
}

std::vector<gp_Trsf> placementsAt(const std::vector<PointPlacement>& points, const gp_Pnt& anchor) {
    std::vector<gp_Trsf> out;
    out.reserve(points.size());
    for (const PointPlacement& pp : points) {
        gp_Trsf toOrigin, rotate, toPoint;
        toOrigin.SetTranslation(gp_Vec(anchor, gp_Pnt(0, 0, 0)));
        rotate.SetRotation(pp.rotation);
        toPoint.SetTranslation(gp_Vec(gp_Pnt(0, 0, 0), pp.point));
        out.push_back(toPoint * rotate * toOrigin);
    }
    return out;
}

Result<std::vector<gp_Trsf>> selectInstances(const std::vector<gp_Trsf>& all, const InstanceSelection& selection,
                                             const gp_Pnt& anchor, bool seedIsIdentity) {
    using R = Result<std::vector<gp_Trsf>>;
    const int n = static_cast<int>(all.size());
    std::vector<char> seed(all.size(), 0), skipped(all.size(), 0), mirrored(all.size(), 0);
    if (seedIsIdentity)
        for (int k = 0; k < n; ++k) seed[k] = isIdentityTrsf(all[k]) ? 1 : 0;
    auto mark = [&](const std::vector<int>& list, std::vector<char>& flags, const char* what) -> std::string {
        for (int k : list) {
            if (k < 0 || k >= n)
                return std::string(what) + " index " + std::to_string(k) + " is outside 0.." + std::to_string(n - 1);
            if (seed[k])
                return std::string("instance ") + std::to_string(k) + " is the seed: it cannot be skipped or mirrored";
            flags[k] = 1;
        }
        return {};
    };
    if (std::string e = mark(selection.skip, skipped, "skipped instance"); !e.empty()) return R::failure(ErrorCode::InvalidInput, e);
    if (std::string e = mark(selection.mirror, mirrored, "mirrored instance"); !e.empty()) return R::failure(ErrorCode::InvalidInput, e);
    gp_Trsf mirror;
    mirror.SetMirror(gp_Ax2(anchor, selection.mirrorNormal));
    std::vector<gp_Trsf> out;
    for (int k = 0; k < n; ++k) {
        if (skipped[k] || seed[k]) continue;
        out.push_back(selection.mirrorAll || mirrored[k] ? all[k] * mirror : all[k]);
    }
    return out;
}

Result<FeatureResult> placeInstances(const TopoDS_Shape& target, const TopoDS_Shape& tool, FeatureMode mode,
                                     const std::vector<gp_Trsf>& all, const InstanceSelection& selection) {
    if (all.size() > kMaxPatternInstances)
        return Error{ErrorCode::InvalidInput, "pattern has " + std::to_string(all.size()) + " instances, the limit is " +
                                                  std::to_string(kMaxPatternInstances)};
    return applySelected(target, tool, mode, all, selection);
}

Result<FeatureResult> placeVariedInstances(const TopoDS_Shape& target, FeatureMode mode,
                                           const std::vector<VariedInstance>& instances,
                                           const InstanceSelection& selection, const gp_Pnt& anchor) {
    const int n = static_cast<int>(instances.size());
    for (int k : selection.skip)
        if (k < 0 || k >= n) return Error{ErrorCode::InvalidInput, "skipped instance index " + std::to_string(k) + " is outside 0.." + std::to_string(n - 1)};
    for (int k : selection.mirror)
        if (k < 0 || k >= n) return Error{ErrorCode::InvalidInput, "mirrored instance index " + std::to_string(k) + " is outside 0.." + std::to_string(n - 1)};
    gp_Trsf mirror;
    mirror.SetMirror(gp_Ax2(anchor, selection.mirrorNormal));
    std::vector<CopyItem> items;
    for (int k = 0; k < n; ++k) {
        if (std::find(selection.skip.begin(), selection.skip.end(), k) != selection.skip.end()) continue;
        const bool mirrored = selection.mirrorAll ||
                              std::find(selection.mirror.begin(), selection.mirror.end(), k) != selection.mirror.end();
        items.push_back({instances[static_cast<std::size_t>(k)].tool,
                         mirrored ? instances[static_cast<std::size_t>(k)].placement * mirror
                                  : instances[static_cast<std::size_t>(k)].placement});
    }
    if (items.empty()) return Error{ErrorCode::InvalidInput, "pattern has no instances besides the seed"};
    return applyItems(target, instances.front().tool, mode, items);
}

}  // namespace bendcore::modeling
