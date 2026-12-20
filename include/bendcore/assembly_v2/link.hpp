#pragma once

// Explicit link of a dependent component (a pattern instance) to its seed and reference
// component: the instance pose is a function of the seed and reference poses, so the instance
// enters the solver as a dependent variable and the link is a hard constraint with an analytic
// Jacobian (docs/assembly/SOLVER.md, section 2.10).

#include <bendcore/assembly_v2/geometry.hpp>
#include <bendcore/kernel/result.hpp>

#include <Eigen/Core>

#include <optional>

namespace bendcore::assembly_v2 {

using LinkId = std::uint32_t;

// Pose of the dependent component d:
//   P_d = P_r · L · P_r⁻¹ · P_s      (reference r present; L is given in the reference frame)
//   P_d = L · P_s                    (no reference; L is given in the world frame)
struct Link {
    LinkId id = 0;
    ComponentId dependent = 0;
    ComponentId seed = 0;
    std::optional<ComponentId> reference;
    Transform relative;  // L
};

constexpr int kLinkEquations = 9;

// Residual and Jacobian blocks by the variables (dt, ω) of the dependent, seed and reference
// components (the reference block is zero without a reference).
struct LinkEvaluation {
    Eigen::Matrix<double, kLinkEquations, 1> residual;
    Eigen::Matrix<double, kLinkEquations, 6> jacobianDependent;
    Eigen::Matrix<double, kLinkEquations, 6> jacobianSeed;
    Eigen::Matrix<double, kLinkEquations, 6> jacobianReference;
};

// Pose the link prescribes for the dependent component from the seed and reference poses.
Transform linkTarget(const Link& link, const Transform& seed, const Transform& reference);

// poseReference is ignored (identity) when the link has no reference.
LinkEvaluation evaluateLink(const Link& link, const Transform& poseDependent, const Transform& poseSeed,
                            const Transform& poseReference);

}  // namespace bendcore::assembly_v2
