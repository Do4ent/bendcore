// Hole tables (GOST 2.109).

#include "item_kind.hpp"

namespace bendcore::drawing_v2::document::items {
using namespace ser;

namespace {

void toJson(const SheetDef& s, json& js) {
    if (!s.holeTables.empty()) {
        json hs = json::array();
        for (const annotations::HoleTableDef& h : s.holeTables) {
            json jh = {{"id", h.id}, {"view", h.view}, {"marking", enumName(h.marking, kHoleMarkings)},
                       {"threadTolerance", h.threadTolerance}, {"decimals", h.decimals}, {"marks", h.marks}};
            if (h.face) jh["face"] = refJson(*h.face);
            if (h.origin) jh["origin"] = anchorsJson({*h.origin});
            if (h.originShift.x != 0.0 || h.originShift.y != 0.0) jh["originShift"] = pt(h.originShift);
            hs.push_back(std::move(jh));
        }
        js["holeTables"] = std::move(hs);
    }
}

void fromJson(const json& js, SheetDef& s, int version) {
    if (js.contains("holeTables")) {
        for (const json& jh : js.at("holeTables")) {
            annotations::HoleTableDef h;
            h.id = str(jh, "id");
            h.view = str(jh, "view");
            if (jh.contains("marking")) h.marking = enumValue(jh.at("marking"), kHoleMarkings, "hole marking");
            if (jh.contains("face") && !jh.at("face").is_null()) h.face = refFrom(jh.at("face"));
            if (jh.contains("origin") && !jh.at("origin").is_null()) {
                auto as = anchorsFrom(jh.at("origin"), version);
                if (as.size() != 1) fail("hole table origin must be a single anchor");
                h.origin = as.front();
            }
            if (jh.contains("originShift")) h.originShift = ptFrom(jh.at("originShift"));
            if (jh.contains("threadTolerance")) h.threadTolerance = str(jh, "threadTolerance");
            h.decimals = integer(jh, "decimals", 2);
            h.marks = flag(jh, "marks", true);
            s.holeTables.push_back(std::move(h));
        }
    }
}

Status validate(const SheetDef& s, ValidateEnv& env) {
    auto& seen = env.views;
    auto& annIds = env.annotationIds;
    for (const annotations::HoleTableDef& h : s.holeTables) {
        if (h.id.empty() || !annIds.insert(h.id).second) return invalid("drawing: empty or duplicate annotation id '" + h.id + "'");
        auto it = seen.find(h.view);
        if (it == seen.end()) return invalid("drawing: hole table '" + h.id + "' refers to unknown view '" + h.view + "'");
        if (it->second->kind == ViewKind::Axonometric || it->second->kind == ViewKind::Detail || it->second->kind == ViewKind::Section)
            return invalid("drawing: hole table '" + h.id + "': the view '" + h.view + "' must be an orthogonal view or a flat pattern");
        if (h.decimals < 0 || h.decimals > 4) return invalid("drawing: hole table '" + h.id + "': decimals must be 0..4");
        if (!std::isfinite(h.originShift.x) || !std::isfinite(h.originShift.y))
            return invalid("drawing: hole table '" + h.id + "' has a non-finite origin shift");
        if (h.face && h.face->kind != modeling::ElementKind::Face) return invalid("drawing: hole table '" + h.id + "' must reference a face");
        for (char c : h.threadTolerance)
            if (!std::isalnum(static_cast<unsigned char>(c)))
                return invalid("drawing: hole table '" + h.id + "': thread tolerance field must be letters and digits (6H)");
        if (it->second->kind == ViewKind::Flat && (h.face || h.origin))
            return invalid("drawing: hole table '" + h.id + "': a flat pattern view takes neither a face nor an origin point of the model (use originShift)");
    }
    return okStatus();
}

Status resolve(UpdateCtx& u, SheetCtx& c) {
    SheetDef& sd = c.sd;
    ComputedSheet& cs = c.cs;
    auto& frames = c.frames;
    auto& indexOf = c.indexOf;
    auto& projected = c.projected;
    auto& tablesHeight = c.tablesHeight;
    const ModelSnapshot& model = u.model;
    UpdateReport& report = u.report;
    const ModelBinding& binding = u.binding;
    const std::vector<modeling::ThreadInfo>& threadInfos = u.threadInfos;
    for (annotations::HoleTableDef& ht : sd.holeTables) {
        const ViewDef& hv = sd.views[indexOf.at(ht.view)];
        const bool flatView = hv.kind == ViewKind::Flat;
        const std::string tag = sd.id + "/" + ht.id;
        std::optional<kernel::TopologyIndex> flatTopology;
        if (flatView) {
            auto tp = kernel::TopologyIndex::build(kernel::Shape(model.flat->pattern.shape));
            if (!tp) return Error{tp.error().code, "sheet '" + sd.id + "', hole table '" + ht.id + "': " + tp.error().message};
            flatTopology = std::move(tp).value();
        }
        const kernel::TopologyIndex& topo = flatView ? *flatTopology : binding.topology();
        const std::vector<modeling::ThreadInfo> noThreads;
        annotations::HoleRecognitionOptions ro;
        ro.threadTolerance = ht.threadTolerance;
        ro.decimals = ht.decimals;
        if (ht.face) {
            ModelRef ref;
            ref.kind = annotations::RefKind::Face;
            ref.persistent = *ht.face;
            const auto rb = annotations::rebindRef(ref, binding);
            if (!rb.ok) {
                report.dangling.push_back(tag + ": reference is broken: " + rb.detail);
                cs.holeTables.emplace_back(std::nullopt);
                continue;
            }
            ro.face = ref.index;
            ht.face = ref.persistent;
        }
        auto rec = annotations::recognizeHoles(topo, flatView ? noThreads : threadInfos, frames.at(hv.id), ro);
        if (!rec) return Error{rec.error().code, "sheet '" + sd.id + "', hole table '" + ht.id + "': " + rec.error().message};
        if (rec.value().holes.empty()) {
            report.dangling.push_back(tag + ": no round holes on " + (ht.face ? "the face" : "the faces turned to the viewer of view '" + ht.view + "'"));
            cs.holeTables.emplace_back(std::nullopt);
            continue;
        }
        if (rec.value().skipped > 0)
            report.warnings.push_back("sheet '" + sd.id + "', hole table '" + ht.id + "': " + std::to_string(rec.value().skipped) +
                                      " non-round contour(s) are not in the table");
        Point2 origin = annotations::defaultHoleOrigin(rec.value(), topo, frames.at(hv.id));
        if (ht.origin) {
            auto rb = annotations::rebindRef(ht.origin->ref, binding);
            auto pt = rb.ok ? annotations::anchorPoint(*ht.origin, binding, projected.at(hv.id)) : Result<Point2>(Error{ErrorCode::OperationFailed, rb.detail});
            if (!pt) {
                report.dangling.push_back(tag + ": the origin point is lost: " + pt.error().message);
                cs.holeTables.emplace_back(std::nullopt);
                continue;
            }
            origin = pt.value();
        }
        origin = {origin.x + ht.originShift.x, origin.y + ht.originShift.y};
        auto table = annotations::buildHoleTable(rec.value(), ht.marking, origin, ht.decimals);
        if (!table) return Error{table.error().code, "sheet '" + sd.id + "', hole table '" + ht.id + "': " + table.error().message};
        tablesHeight += annotations::tableHeight(table.value().spec) + 3.0;
        cs.holeTables.emplace_back(std::move(table).value());
    }
    return std::monostate{};
}

Status render(RenderEnv& e) {
    Drawing& d = e.d;
    const ComputedSheet& cs = e.cs;
    const SheetDef& sd = e.sd;
    const TextMetrics* metrics = e.metrics;
    const auto& byId = e.byId;
    Rect& cornerFrame = e.cornerFrame;
    double& tableTop = e.tableTop;
    for (std::size_t hi = 0; hi < cs.holeTables.size(); ++hi) {
        if (!cs.holeTables[hi]) continue;
        const annotations::HoleTable& ht = *cs.holeTables[hi];
        const annotations::HoleTableDef& def = sd.holeTables[hi];
        if (def.marks) {
            RenderOptions ro;
            auto marks = annotations::renderHoleMarks(d, byId.at(def.view)->sheetView, ht, ro, metrics);
            if (!marks) return Error{marks.error().code, "sheet '" + cs.id + "', hole table '" + def.id + "': " + marks.error().message};
        }
        auto table = annotations::addTable(d, e.layout.frame, tableTop, ht.spec, metrics);
        if (!table) return Error{table.error().code, "sheet '" + cs.id + "', hole table '" + def.id + "': " + table.error().message};
        cornerFrame.x1 = std::min(cornerFrame.x1, table.value().box.x0);
        tableTop = table.value().box.y0 - 3.0;
    }
    return std::monostate{};
}

void collectIds(const SheetDef& s, std::vector<std::string>& ids) {
    for (const auto& item : s.holeTables) ids.push_back(item.id);
}

std::size_t eraseByView(SheetDef& s, const std::set<std::string>& views) {
    return std::erase_if(s.holeTables, [&](const auto& item) { return views.count(item.view) > 0; });
}

std::size_t eraseById(SheetDef& s, const std::string& id) {
    return std::erase_if(s.holeTables, [&](const auto& item) { return item.id == id; });
}

}  // namespace

extern const SheetItemKind holeTablesKind;
const SheetItemKind holeTablesKind = {
    "holeTables", toJson, fromJson, validate,
    ResolveStage::Tables, 1, resolve,
    RenderSlot::Tables, 2, render,
    collectIds,
    eraseByView,
    eraseById};

}  // namespace bendcore::drawing_v2::document::items
