// Мастер отверстий и косметическая резьба в документе детали (docs/modeling/HOLES.md, этап A4):
// HoleWizard (отверстия под крепёж по таблицам стандартов, штифт, коническое, под резьбу любого
// стандарта, свободный ввод), SteppedHole (до 16 ступеней), CosmeticThread (условная резьба на
// цилиндрической или конической грани).

#include "part_features_internal.hpp"

#include "../features/feature_common.hpp"

#include <bendcore/modeling/features.hpp>
#include <bendcore/modeling/hole_standards.hpp>
#include <bendcore/modeling/reference_geometry.hpp>
#include <bendcore/modeling/thread_standards.hpp>

#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bendcore::modeling {

namespace features {

namespace {

using detail::fail;
namespace fc = ::bendcore::modeling::detail;

constexpr double kDeg = M_PI / 180.0;
constexpr int kMaxSteps = 16;

std::string numberText(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

bool isInteger(double v) { return std::isfinite(v) && v == std::floor(v); }

// Метки размеров трубных и дюймовых резьб одним списком (значение параметра size); по умолчанию 1/2.
std::vector<std::string> sizeLabels() {
    std::vector<std::string> out = {"1/2"};
    for (ThreadFamily f : {ThreadFamily::PipeParallel, ThreadFamily::PipeTaper, ThreadFamily::InchTaper}) {
        for (const std::string& s : threadSizeLabels(f))
            if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    }
    return out;
}

Result<std::vector<gp_Pnt>> holeCenters(const FeatureContext& ctx, const gp_Pln& plane) {
    using R = Result<std::vector<gp_Pnt>>;
    std::vector<gp_Pnt> centers;
    if (const LinkedFeature* sk = ctx.link("sketch")) {
        if (!sk->sketch) return R::failure(ErrorCode::InvalidInput, "link 'sketch' must name a sketch");
        for (std::size_t k : sk->sketch->standalonePoints) centers.push_back(sk->sketch->placement.toWorld(sk->sketch->points[k]));
        if (centers.empty())
            return R::failure(ErrorCode::InvalidInput, "sketch '" + sk->id + "' has no standalone points for hole centres");
    } else {
        centers.push_back(pointProjectedOnPlane(gp_Pnt(ctx.parameter("x"), ctx.parameter("y"), ctx.parameter("z")), plane));
    }
    return centers;
}

// Сверление всех центров одной операцией; drill строит отверстие в очередном центре. Роли граней
// инструмента попадают в результат с префиксом H<k>. (центров несколько); attrs - атрибуты
// резьбы стенки (роль Wall).
template <class Drill>
Result<FeatureOutput> drillCenters(const FeatureContext& ctx, const char* what, const std::vector<gp_Pnt>& centers,
                                   TopoDS_Face face, Drill drill) {
    TopoDS_Shape body = ctx.input().shape();
    fc::History history = fc::newHistory();
    std::vector<TopoDS_Shape> tools;
    FeatureOutput out;
    for (std::size_t k = 0; k < centers.size(); ++k) {
        Result<FeatureResult> step = drill(body, face, centers[k]);
        if (!step) {
            const std::string where = centers.size() > 1 ? " #" + std::to_string(k + 1) : "";
            return fail(step.error().code, std::string(what) + where + ": " + step.error().message);
        }
        const std::string prefix = centers.size() > 1 ? "H" + std::to_string(k + 1) + "." : "";
        const FeatureResult& r = step.value();
        for (const auto& [element, role] : r.roles) {
            ElementAttributes attrs;
            if (role == "Wall" && !r.threads.empty()) attrs = threadAttributes(r.threads.front().thread);
            out.roles.push_back({element, prefix + role, std::move(attrs)});
        }
        // The placement face of the next hole: the image of this face in the result.
        const auto& mods = r.history->Modified(face);
        if (!mods.IsEmpty()) {
            if (mods.Extent() != 1) return fail(ErrorCode::OperationFailed, "hole face was split by hole #" + std::to_string(k + 1));
            face = TopoDS::Face(mods.First());
        }
        fc::mergeInto(history, r.history);
        body = r.shape;
        tools.push_back(r.tool);
        out.warnings.insert(out.warnings.end(), r.warnings.begin(), r.warnings.end());
    }
    out.shape = body;
    out.history = history;
    out.tool = makeCompound(tools);
    out.toolMode = FeatureMode::Cut;
    return out;
}

// ---------------------------------------------------------------- hole wizard

class HoleWizardFeature final : public Feature {
public:
    std::string type() const override { return "HoleWizard"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"thread", "6"},        {"pitch", "0"},        {"pinDiameter", "6"},   {"diameter", "6.6"},
                {"depth", "20"},        {"cbDiameter", "11"},  {"cbDepth", "6.8"},     {"csDiameter", "11.3"},
                {"csAngle", "90"},      {"drillAngle", "118"}, {"threadLength", "10"}, {"drillDepth", "0"},
                {"drillDiameter", "0"}, {"taperRatio", "0.02"}, {"taperAngle", "1.1458"}, {"endDiameter", "9.4"},
                {"x", "0"},             {"y", "0"},            {"z", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"kind", {"clearance", "plain", "pin", "tapped", "conical"}},
                {"source", {"table", "free"}},
                {"head", {"none", "counterbore", "countersink"}},
                {"end", {"through", "blind"}},
                {"drillPoint", {"true", "false"}},
                {"clearanceStandard", {"GOST 11284", "ISO 273"}},
                {"clearanceRow", {"1", "2", "3"}},
                {"pinStandard", {"GOST 3128", "ISO 2338"}},
                {"threadStandard", {"metric", "pipeG", "pipeTaper", "inchTaper", "metricTaper"}},
                {"size", sizeLabels()},
                {"hand", {"right", "left"}},
                {"taperBy", {"ratio", "angle", "endDiameter"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, true}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "hole wizard needs an existing body");
        const std::string& kind = ctx.option("kind");
        const bool table = ctx.option("source") == "table";
        const bool through = ctx.option("end") == "through";
        const std::string& head = ctx.option("head");
        const bool drillPoint = ctx.option("drillPoint") == "true";
        const double drillAngle = ctx.parameter("drillAngle") * kDeg;
        if (!(drillAngle > 0.0 && drillAngle < M_PI)) return fail(ErrorCode::InvalidInput, "drill point angle must be in (0, 180) degrees");

        TopoDS_Face face = TopoDS::Face(ctx.references("face").front());
        auto pln = planeOfFace(face);
        if (!pln) return pln.error();
        auto centers = holeCenters(ctx, pln.value());
        if (!centers) return centers.error();

        // Diameters and head dimensions: tables or free input.
        HoleParams hp;
        hp.end = through ? HoleEnd::Through : HoleEnd::Blind;
        hp.depth = ctx.parameter("depth");
        hp.drillPoint = drillPoint;
        hp.drillPointAngle = drillAngle;
        hp.counterboreDiameter = ctx.parameter("cbDiameter");
        hp.counterboreDepth = ctx.parameter("cbDepth");
        hp.countersinkDiameter = ctx.parameter("csDiameter");
        hp.countersinkAngle = ctx.parameter("csAngle") * kDeg;
        hp.type = head == "counterbore" ? HoleType::Counterbore : head == "countersink" ? HoleType::Countersink : HoleType::Simple;
        hp.diameter = ctx.parameter("diameter");

        if (kind == "clearance" || kind == "plain") {
            if (kind == "clearance" && table) {
                const double thread = ctx.parameter("thread");
                const double row = std::atof(ctx.option("clearanceRow").c_str());
                auto d = clearanceDiameter(ctx.option("clearanceStandard"), thread, static_cast<int>(row));
                if (!d) return fail(d.error().code, d.error().message);
                hp.diameter = d.value();
                if (hp.type == HoleType::Counterbore) {
                    auto cb = counterboreSize(thread);
                    if (!cb) return fail(cb.error().code, cb.error().message);
                    hp.counterboreDiameter = cb.value().diameter;
                    hp.counterboreDepth = cb.value().depth;
                } else if (hp.type == HoleType::Countersink) {
                    auto cs = countersinkSize(thread);
                    if (!cs) return fail(cs.error().code, cs.error().message);
                    hp.countersinkDiameter = cs.value().diameter;
                    hp.countersinkAngle = cs.value().angle;
                }
            }
            return drillCenters(ctx, "hole", centers.value(), face, [&](const TopoDS_Shape& body, const TopoDS_Face& f, const gp_Pnt& c) {
                return hole(body, f, c, hp);
            });
        }
        if (kind == "pin") {
            double d = ctx.parameter("diameter");
            if (table) {
                auto pd = pinHoleDiameter(ctx.option("pinStandard"), ctx.parameter("pinDiameter"));
                if (!pd) return fail(pd.error().code, pd.error().message);
                d = pd.value();
            }
            HoleParams pin = hp;
            pin.type = HoleType::Simple;
            pin.diameter = d;
            return drillCenters(ctx, "pin hole", centers.value(), face, [&](const TopoDS_Shape& body, const TopoDS_Face& f, const gp_Pnt& c) {
                return hole(body, f, c, pin);
            });
        }
        if (kind == "conical") {
            ConicalHoleParams cp;
            cp.entryDiameter = ctx.parameter("diameter");
            cp.end = hp.end;
            cp.depth = hp.depth;
            cp.drillPoint = drillPoint;
            cp.drillPointAngle = drillAngle;
            const std::string& by = ctx.option("taperBy");
            if (by == "ratio") {
                cp.taper = ctx.parameter("taperRatio");
            } else if (by == "angle") {
                const double a = ctx.parameter("taperAngle") * kDeg;
                if (!(a > 0.0 && a < M_PI)) return fail(ErrorCode::InvalidInput, "taper angle must be in (0, 180) degrees");
                cp.taper = 2.0 * std::tan(a / 2.0);
            } else {
                if (through) return fail(ErrorCode::InvalidInput, "taper by end diameter needs a blind hole (end diameter lies at the depth)");
                if (!(hp.depth > 0.0)) return fail(ErrorCode::InvalidInput, "hole depth must be > 0");
                cp.taper = (cp.entryDiameter - ctx.parameter("endDiameter")) / hp.depth;
            }
            return drillCenters(ctx, "conical hole", centers.value(), face, [&](const TopoDS_Shape& body, const TopoDS_Face& f, const gp_Pnt& c) {
                return conicalHole(body, f, c, cp);
            });
        }
        // tapped
        auto family = threadFamilyFromString(ctx.option("threadStandard"));
        if (!family) return fail(ErrorCode::InvalidInput, "unknown thread standard '" + ctx.option("threadStandard") + "'");
        const bool numeric = family.value() == ThreadFamily::Metric || family.value() == ThreadFamily::MetricTaper;
        auto size = threadSize(family.value(), numeric ? numberText(ctx.parameter("thread")) : ctx.option("size"),
                               family.value() == ThreadFamily::Metric ? ctx.parameter("pitch") : 0.0);
        if (!size) return fail(size.error().code, size.error().message);
        TappedHoleParams tp;
        tp.size = size.value();
        tp.hand = ctx.option("hand") == "left" ? ThreadHand::Left : ThreadHand::Right;
        tp.end = through ? ThreadEnd::Through : ThreadEnd::Blind;
        tp.threadLength = ctx.parameter("threadLength");
        tp.drillDepth = ctx.parameter("drillDepth");
        if (ctx.parameter("drillDiameter") != 0.0) tp.drillDiameter = ctx.parameter("drillDiameter");
        tp.drillPoint = drillPoint;
        return drillCenters(ctx, "tapped hole", centers.value(), face, [&](const TopoDS_Shape& body, const TopoDS_Face& f, const gp_Pnt& c) {
            return tappedHole(body, f, c, tp);
        });
    }
};

// ---------------------------------------------------------------- stepped hole

class SteppedHoleFeature final : public Feature {
public:
    std::string type() const override { return "SteppedHole"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        std::vector<ParameterSpec> p = {{"stepCount", "3"}, {"drillAngle", "118"}, {"x", "0"}, {"y", "0"}, {"z", "0"}};
        const char* defaultDiameter[3] = {"20", "12", "6"};
        const char* defaultLength[3] = {"10", "15", "8"};
        for (int k = 1; k <= kMaxSteps; ++k) {
            p.push_back({"step" + std::to_string(k) + "Diameter", k <= 3 ? defaultDiameter[k - 1] : "0"});
            p.push_back({"step" + std::to_string(k) + "Length", k <= 3 ? defaultLength[k - 1] : "0"});
        }
        return p;
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"face", ElementKind::Face, false, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"end", {"blind", "through"}}, {"drillPoint", {"false", "true"}}};
    }
    std::vector<LinkSlot> linkSlots() const override { return {{"sketch", {"Sketch"}, true}}; }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "stepped hole needs an existing body");
        const double count = ctx.parameter("stepCount");
        if (!(isInteger(count) && count >= 1 && count <= kMaxSteps))
            return fail(ErrorCode::InvalidInput, "step count must be an integer in [1, " + std::to_string(kMaxSteps) + "]");
        SteppedHoleParams p;
        p.end = ctx.option("end") == "through" ? HoleEnd::Through : HoleEnd::Blind;
        p.drillPoint = ctx.option("drillPoint") == "true";
        p.drillPointAngle = ctx.parameter("drillAngle") * kDeg;
        for (int k = 1; k <= static_cast<int>(count); ++k) {
            const std::string tag = "step" + std::to_string(k);
            p.steps.push_back({ctx.parameter(tag + "Diameter"), ctx.parameter(tag + "Length")});
        }
        TopoDS_Face face = TopoDS::Face(ctx.references("face").front());
        auto pln = planeOfFace(face);
        if (!pln) return pln.error();
        auto centers = holeCenters(ctx, pln.value());
        if (!centers) return centers.error();
        auto out = drillCenters(ctx, "stepped hole", centers.value(), face, [&](const TopoDS_Shape& body, const TopoDS_Face& f, const gp_Pnt& c) {
            return steppedHole(body, f, c, p);
        });
        if (out) {
            for (std::size_t k = 1; k < p.steps.size(); ++k)
                if (p.steps[k].diameter > p.steps[k - 1].diameter)
                    out.value().warnings.push_back("step " + std::to_string(k + 1) + " is wider than step " + std::to_string(k) +
                                                   ": the hole has an undercut and cannot be drilled from one side");
        }
        return out;
    }
};

// ---------------------------------------------------------------- cosmetic thread

class CosmeticThreadFeature final : public Feature {
public:
    std::string type() const override { return "CosmeticThread"; }
    std::vector<ParameterSpec> parameterSpecs() const override {
        return {{"thread", "10"}, {"pitch", "0"}, {"length", "0"}};
    }
    std::vector<ReferenceSlot> referenceSlots() const override { return {{"faces", ElementKind::Face, true, false}}; }
    std::vector<OptionSpec> optionSpecs() const override {
        return {{"threadStandard", {"metric", "pipeG", "pipeTaper", "inchTaper", "metricTaper"}},
                {"size", sizeLabels()},
                {"hand", {"right", "left"}},
                {"reversed", {"false", "true"}}};
    }

    Result<FeatureOutput> execute(const FeatureContext& ctx) const override {
        if (ctx.input().isNull()) return fail(ErrorCode::InvalidInput, "cosmetic thread needs an existing body");
        auto family = threadFamilyFromString(ctx.option("threadStandard"));
        if (!family) return fail(ErrorCode::InvalidInput, "unknown thread standard '" + ctx.option("threadStandard") + "'");
        const bool numeric = family.value() == ThreadFamily::Metric || family.value() == ThreadFamily::MetricTaper;
        auto size = threadSize(family.value(), numeric ? numberText(ctx.parameter("thread")) : ctx.option("size"),
                               family.value() == ThreadFamily::Metric ? ctx.parameter("pitch") : 0.0);
        if (!size) return fail(size.error().code, size.error().message);
        CosmeticThreadParams p;
        p.size = size.value();
        p.hand = ctx.option("hand") == "left" ? ThreadHand::Left : ThreadHand::Right;
        p.length = ctx.parameter("length");
        p.reversed = ctx.option("reversed") == "true";
        std::vector<TopoDS_Face> faces;
        for (const TopoDS_Shape& s : ctx.references("faces")) faces.push_back(TopoDS::Face(s));
        auto threads = cosmeticThreads(ctx.input().shape(), faces, p);
        if (!threads) return fail(threads.error().code, "cosmetic thread: " + threads.error().message);
        // The body does not change: the faces keep their names and receive the thread attributes.
        FeatureOutput out;
        out.shape = ctx.input().shape();
        for (const ThreadedFace& t : threads.value()) out.attributes.emplace_back(t.face, threadAttributes(t.thread));
        return out;
    }
};

}  // namespace

void addHoleFeatures(std::vector<std::pair<std::string, FeatureRegistry::Factory>>& all) {
    all.emplace_back("HoleWizard", [] { return std::make_unique<HoleWizardFeature>(); });
    all.emplace_back("SteppedHole", [] { return std::make_unique<SteppedHoleFeature>(); });
    all.emplace_back("CosmeticThread", [] { return std::make_unique<CosmeticThreadFeature>(); });
}

}  // namespace features

}  // namespace bendcore::modeling
