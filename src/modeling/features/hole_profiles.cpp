// Конические и ступенчатые отверстия (docs/modeling/HOLES.md): профили вращения для profiledHole.

#include "feature_common.hpp"

#include <cmath>
#include <string>

namespace bendcore::modeling {

namespace {

bool pos(double v) { return std::isfinite(v) && v > 0.0; }

Error invalid(std::string m) { return Error{ErrorCode::InvalidInput, std::move(m)}; }

bool validTip(double angle) { return std::isfinite(angle) && angle > 0.0 && angle < M_PI; }

}  // namespace

Result<FeatureResult> conicalHole(const TopoDS_Shape& target, const TopoDS_Face& face, const gp_Pnt& point,
                                  const ConicalHoleParams& p, const std::optional<gp_Dir>& direction) {
    if (!pos(p.entryDiameter)) return invalid("conical hole entry diameter must be > 0");
    if (!pos(p.taper)) return invalid("conical hole taper must be > 0");
    if (p.end == HoleEnd::Blind && !pos(p.depth)) return invalid("hole depth must be > 0");
    const bool tip = p.end == HoleEnd::Blind && p.drillPoint;
    if (tip && !validTip(p.drillPointAngle)) return invalid("drill point angle must be in (0, pi)");
    auto builder = [&](double throughDepth) -> Result<std::vector<HoleProfilePoint>> {
        const double depth = p.end == HoleEnd::Through ? throughDepth : p.depth;
        const double r0 = p.entryDiameter / 2;
        const double r1 = r0 - p.taper / 2 * depth;
        if (!(r1 > 1e-6))
            return invalid("conical hole closes at depth " + std::to_string(depth) +
                           " mm: increase the entry diameter or reduce the taper or the depth");
        std::vector<HoleProfilePoint> rz = {{0.0, 0.0, ""}, {r0, 0.0, "Top"}, {r1, depth, "Wall"}};
        if (tip) rz.push_back({0.0, depth + r1 / std::tan(p.drillPointAngle / 2), "Tip"});
        else rz.push_back({0.0, depth, "Bottom"});
        return rz;
    };
    return profiledHole(target, face, point, builder, direction);
}

Result<FeatureResult> steppedHole(const TopoDS_Shape& target, const TopoDS_Face& face, const gp_Pnt& point,
                                  const SteppedHoleParams& p, const std::optional<gp_Dir>& direction) {
    if (p.steps.empty()) return invalid("stepped hole needs at least one step");
    const std::size_t n = p.steps.size();
    for (std::size_t k = 0; k < n; ++k) {
        const HoleStep& s = p.steps[k];
        if (!pos(s.diameter)) return invalid("diameter of step " + std::to_string(k + 1) + " must be > 0");
        const bool lengthUnused = p.end == HoleEnd::Through && k + 1 == n;
        if (!lengthUnused && !pos(s.length)) return invalid("length of step " + std::to_string(k + 1) + " must be > 0");
        if (k > 0 && std::abs(s.diameter - p.steps[k - 1].diameter) < 1e-9)
            return invalid("steps " + std::to_string(k) + " and " + std::to_string(k + 1) + " have the same diameter");
    }
    const bool tip = p.end == HoleEnd::Blind && p.drillPoint;
    if (tip && !validTip(p.drillPointAngle)) return invalid("drill point angle must be in (0, pi)");
    auto builder = [&](double throughDepth) -> Result<std::vector<HoleProfilePoint>> {
        std::vector<HoleProfilePoint> rz = {{0.0, 0.0, ""}};
        double z = 0.0;
        for (std::size_t k = 0; k < n; ++k) {
            const std::string tag = "Step" + std::to_string(k + 1);
            const double r = p.steps[k].diameter / 2;
            rz.push_back({r, z, k == 0 ? "Top" : tag + "Floor"});
            z = p.end == HoleEnd::Through && k + 1 == n ? throughDepth : z + p.steps[k].length;
            rz.push_back({r, z, tag + "Wall"});
        }
        const double rLast = p.steps[n - 1].diameter / 2;
        if (tip) rz.push_back({0.0, z + rLast / std::tan(p.drillPointAngle / 2), "Tip"});
        else rz.push_back({0.0, z, "Bottom"});
        return rz;
    };
    return profiledHole(target, face, point, builder, direction);
}

}  // namespace bendcore::modeling
