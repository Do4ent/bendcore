// Stored tolerance chains and part dimension tolerances (stage E3; docs/assembly/TOLERANCE_CHAINS.md).

#include <bendcore/assembly_v2/assembly_document.hpp>
#include <bendcore/modeling/saved_views.hpp>

#include <algorithm>
#include <cmath>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;

namespace {

Status fail(std::string message) { return Status::failure(ErrorCode::InvalidInput, std::move(message)); }

Status checkTolerance(const ChainTolerance& t) {
    if (!std::isfinite(t.upper) || !std::isfinite(t.lower)) return fail("tolerance chain: limit deviations must be finite");
    if (t.kind == ChainToleranceKind::Limits && t.upper < t.lower)
        return fail("tolerance chain: the upper deviation is less than the lower deviation");
    if (t.kind == ChainToleranceKind::Class && t.cls.empty()) return fail("tolerance chain: the tolerance class is empty");
    return std::monostate{};
}

}  // namespace

const char* toString(ChainType type) noexcept {
    switch (type) {
        case ChainType::Linear: return "linear";
        case ChainType::Planar: return "planar";
        case ChainType::Angular: return "angular";
    }
    return "linear";
}

Status AssemblyDocument::checkToleranceChain(ToleranceChain& chain) const {
    if (!std::isfinite(chain.risk) || chain.risk <= 0.0) return fail("tolerance chain: the risk coefficient t must be positive");
    if (chain.required) {
        const ChainRequirement& r = *chain.required;
        if (!std::isfinite(r.upper) || !std::isfinite(r.lower) || r.upper < r.lower)
            return fail("tolerance chain: invalid required limit deviations of the closing link");
    }
    auto bind = [&](GeometryRef& ref) -> Status {
        ref.instance.reset();
        auto index = resolveIndex(ref);
        if (!index) return Status::failure(index.error().code, index.error().message);
        storeByName(ref);
        return std::monostate{};
    };
    if (auto st = bind(chain.a); !st) return st;
    if (auto st = bind(chain.b); !st) return st;
    for (ChainLink& link : chain.links) {
        if (auto st = bind(link.from); !st) return st;
        if (auto st = bind(link.to); !st) return st;
        if (auto st = checkTolerance(link.tolerance); !st) return st;
        if (link.angle) {
            if (chain.type != ChainType::Planar) return fail("tolerance chain: an angular tolerance of a link belongs to a planar chain");
            if (link.angle->kind == ChainToleranceKind::Class)
                return fail("tolerance chain: an ISO 286 class is defined for lengths, the angular tolerance takes limit deviations");
            if (auto st = checkTolerance(*link.angle); !st) return st;
        }
        if (!std::isfinite(link.law.lambda) || link.law.lambda <= 0.0 || !std::isfinite(link.law.alpha) ||
            std::abs(link.law.alpha) > 1.0)
            return fail("tolerance chain: lambda must be positive and alpha within [-1, 1]");
    }
    return std::monostate{};
}

kernel::Result<std::string> AssemblyDocument::addToleranceChain(ToleranceChain chain) {
    if (auto st = checkToleranceChain(chain); !st) return st.error();
    std::vector<std::string> taken;
    for (const ToleranceChain& c : toleranceChains_) taken.push_back(c.id);
    if (chain.id.empty()) chain.id = modeling::nextSavedId("Chain", taken);
    else if (std::find(taken.begin(), taken.end(), chain.id) != taken.end())
        return Error{ErrorCode::InvalidInput, "tolerance chain '" + chain.id + "' already exists"};
    if (chain.name.empty()) chain.name = chain.id;
    const std::string id = chain.id;
    toleranceChains_.push_back(std::move(chain));
    return id;
}

Status AssemblyDocument::editToleranceChain(const std::string& id, ToleranceChain chain) {
    auto it = std::find_if(toleranceChains_.begin(), toleranceChains_.end(), [&](const ToleranceChain& c) { return c.id == id; });
    if (it == toleranceChains_.end()) return fail("no tolerance chain '" + id + "'");
    if (auto st = checkToleranceChain(chain); !st) return st;
    chain.id = id;
    if (chain.name.empty()) chain.name = id;
    *it = std::move(chain);
    return std::monostate{};
}

Status AssemblyDocument::removeToleranceChain(const std::string& id) {
    auto it = std::find_if(toleranceChains_.begin(), toleranceChains_.end(), [&](const ToleranceChain& c) { return c.id == id; });
    if (it == toleranceChains_.end()) return fail("no tolerance chain '" + id + "'");
    toleranceChains_.erase(it);
    return std::monostate{};
}

Status AssemblyDocument::setDimensionTolerance(DefinitionId definition, const std::string& dimension, ChainTolerance tolerance) {
    if (dimension.empty()) return fail("tolerance chain: the part dimension is not named");
    if (auto st = checkTolerance(tolerance); !st) return st;
    auto it = std::find_if(dimensionTolerances_.begin(), dimensionTolerances_.end(), [&](const DimensionTolerance& d) {
        return d.definition == definition && d.dimension == dimension;
    });
    if (tolerance.kind == ChainToleranceKind::None) {
        if (it != dimensionTolerances_.end()) dimensionTolerances_.erase(it);
    } else if (it != dimensionTolerances_.end()) {
        it->tolerance = std::move(tolerance);
    } else {
        dimensionTolerances_.push_back({definition, dimension, std::move(tolerance)});
    }
    return std::monostate{};
}

}  // namespace bendcore::assembly_v2
