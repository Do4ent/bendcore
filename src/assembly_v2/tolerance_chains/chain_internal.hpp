#pragma once

// Helpers shared by the evaluation of linear, planar and angular chains (not a public header).

#include <bendcore/assembly_v2/tolerance_chains.hpp>

namespace bendcore::assembly_v2::detail {

// Limit deviations of a link tolerance for a measured nominal (mm or degrees for Limits and Contact; a class is an
// ISO 286 length class); returns the tolerance upper - lower. Errors: an unknown class.
kernel::Result<double> toleranceDeviations(const ChainTolerance& t, double nominal, double& upper, double& lower);

// Evaluation of the manual-link chains of stage F10 (planar.cpp).
ChainEvaluation evaluatePlanarChain(const AssemblyDocument& doc, const ToleranceChain& chain);
ChainEvaluation evaluateAngularChain(const AssemblyDocument& doc, const ToleranceChain& chain);

}  // namespace bendcore::assembly_v2::detail
