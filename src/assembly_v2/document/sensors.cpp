// Sensors and visualization settings of an assembly document (docs/assembly/ANALYSIS.md, sections 9-10).

#include <bendcore/assembly_v2/analysis.hpp>
#include <bendcore/assembly_v2/sensors.hpp>
#include <bendcore/modeling/saved_views.hpp>

#include <algorithm>
#include <cmath>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

namespace {

Status fail(std::string message) { return Status::failure(ErrorCode::InvalidInput, std::move(message)); }

bool hasPrefix(const OccurrencePath& path, const OccurrencePath& prefix) {
    return prefix.size() <= path.size() && std::equal(prefix.begin(), prefix.end(), path.begin());
}

bool partOf(const OccurrencePath& part, const std::vector<OccurrencePath>& group) {
    return std::any_of(group.begin(), group.end(), [&](const OccurrencePath& m) { return hasPrefix(part, m); });
}

}  // namespace

const char* toString(SensorKind kind) noexcept {
    switch (kind) {
        case SensorKind::Mass: return "mass";
        case SensorKind::Clearance: return "clearance";
        case SensorKind::Distance: return "distance";
    }
    return "mass";
}

const char* toString(SensorCondition condition) noexcept {
    switch (condition) {
        case SensorCondition::Less: return "less";
        case SensorCondition::Greater: return "greater";
        case SensorCondition::OutsideRange: return "outside";
    }
    return "less";
}

std::optional<SensorKind> sensorKindFromString(const std::string& text) {
    for (SensorKind k : {SensorKind::Mass, SensorKind::Clearance, SensorKind::Distance})
        if (text == toString(k)) return k;
    return std::nullopt;
}

std::optional<SensorCondition> sensorConditionFromString(const std::string& text) {
    for (SensorCondition c : {SensorCondition::Less, SensorCondition::Greater, SensorCondition::OutsideRange})
        if (text == toString(c)) return c;
    return std::nullopt;
}

const char* toString(VisualizationMode mode) noexcept {
    switch (mode) {
        case VisualizationMode::None: return "none";
        case VisualizationMode::Mass: return "mass";
        case VisualizationMode::Material: return "material";
        case VisualizationMode::Count: return "count";
        case VisualizationMode::Property: return "property";
    }
    return "none";
}

std::optional<VisualizationMode> visualizationModeFromString(const std::string& text) {
    for (VisualizationMode m : {VisualizationMode::None, VisualizationMode::Mass, VisualizationMode::Material,
                                VisualizationMode::Count, VisualizationMode::Property})
        if (text == toString(m)) return m;
    return std::nullopt;
}

const char* toString(SensorStatus status) noexcept {
    switch (status) {
        case SensorStatus::Ok: return "ok";
        case SensorStatus::Alert: return "alert";
        case SensorStatus::Disabled: return "disabled";
        case SensorStatus::Dangling: return "dangling";
        case SensorStatus::Error: return "error";
    }
    return "ok";
}

// ----- document: sensors

namespace {

Status checkSensor(const AssemblyDocument& doc, const AssemblySensor& s) {
    if (!std::isfinite(s.threshold) || !std::isfinite(s.thresholdMax)) return fail("sensor thresholds must be finite");
    if (s.condition == SensorCondition::OutsideRange && s.threshold > s.thresholdMax)
        return fail("sensor range: the lower bound is above the upper bound");
    if (s.kind != SensorKind::Mass && s.condition != SensorCondition::OutsideRange && s.threshold < 0.0)
        return fail("a distance threshold must not be negative");
    if (s.kind == SensorKind::Mass && s.condition != SensorCondition::OutsideRange && s.threshold < 0.0)
        return fail("a mass threshold must not be negative");
    auto checkPaths = [&](const std::vector<OccurrencePath>& paths, const char* what) -> Status {
        for (const OccurrencePath& p : paths) {
            if (p.empty()) return fail(std::string(what) + ": empty occurrence path");
            auto w = doc.worldPlacement(p);
            if (!w) return fail(std::string(what) + ": " + w.error().message);
        }
        return std::monostate{};
    };
    switch (s.kind) {
        case SensorKind::Mass:
            if (!s.b.empty() || !s.measurement.empty()) return fail("a mass sensor takes only the components 'a'");
            return checkPaths(s.a, "components");
        case SensorKind::Clearance: {
            if (s.a.empty() || s.b.empty()) return fail("a clearance sensor needs two non-empty groups of components");
            if (auto st = checkPaths(s.a, "group A"); !st) return st;
            if (auto st = checkPaths(s.b, "group B"); !st) return st;
            auto placed = doc.placedParts();
            if (!placed) return placed.error();
            for (const PlacedOccurrence& p : placed.value())
                if (partOf(p.path, s.a) && partOf(p.path, s.b)) return fail("a part is in both groups of the clearance sensor");
            return std::monostate{};
        }
        case SensorKind::Distance: {
            if (!s.a.empty() || !s.b.empty()) return fail("a distance sensor takes only a measurement");
            for (const AssemblyMeasurementInfo& m : doc.measurements())
                if (m.saved.id == s.measurement) {
                    if (m.saved.type != modeling::MeasurementType::Distance)
                        return fail("measurement '" + s.measurement + "' is not a distance");
                    return std::monostate{};
                }
            return fail("no measurement '" + s.measurement + "'");
        }
    }
    return std::monostate{};
}

}  // namespace

Result<std::string> AssemblyDocument::addSensor(AssemblySensor sensor) {
    if (auto st = checkSensor(*this, sensor); !st) return st.error();
    std::vector<std::string> taken;
    for (const AssemblySensor& e : sensors_) taken.push_back(e.id);
    if (sensor.id.empty()) sensor.id = modeling::nextSavedId("Sensor", taken);
    else if (std::find(taken.begin(), taken.end(), sensor.id) != taken.end())
        return Error{ErrorCode::InvalidInput, "sensor '" + sensor.id + "' already exists"};
    if (sensor.name.empty()) sensor.name = sensor.id;
    const std::string id = sensor.id;
    sensors_.push_back(std::move(sensor));
    return id;
}

Status AssemblyDocument::editSensor(const std::string& id, AssemblySensor sensor) {
    auto it = std::find_if(sensors_.begin(), sensors_.end(), [&](const AssemblySensor& s) { return s.id == id; });
    if (it == sensors_.end()) return fail("no sensor '" + id + "'");
    if (auto st = checkSensor(*this, sensor); !st) return st;
    sensor.id = id;
    if (sensor.name.empty()) sensor.name = id;
    *it = std::move(sensor);
    sensorAlerts_.erase(id);
    return std::monostate{};
}

Status AssemblyDocument::removeSensor(const std::string& id) {
    auto it = std::find_if(sensors_.begin(), sensors_.end(), [&](const AssemblySensor& s) { return s.id == id; });
    if (it == sensors_.end()) return fail("no sensor '" + id + "'");
    sensors_.erase(it);
    sensorAlerts_.erase(id);
    return std::monostate{};
}

bool AssemblyDocument::exchangeSensorAlert(const std::string& id, bool alerted) const {
    bool& slot = sensorAlerts_[id];
    const bool before = slot;
    slot = alerted;
    return before;
}

Status AssemblyDocument::setVisualization(const VisualizationSettings& settings) {
    if (settings.mode == VisualizationMode::Property && settings.property.empty())
        return fail("the visualization property is not set");
    visualization_ = settings;
    return std::monostate{};
}

const char* toString(CollisionMode mode) noexcept {
    switch (mode) {
        case CollisionMode::Off: return "off";
        case CollisionMode::Highlight: return "highlight";
        case CollisionMode::Stop: return "stop";
    }
    return "off";
}

std::optional<CollisionMode> collisionModeFromString(const std::string& text) {
    for (CollisionMode m : {CollisionMode::Off, CollisionMode::Highlight, CollisionMode::Stop})
        if (text == toString(m)) return m;
    return std::nullopt;
}

Status AssemblyDocument::setCollision(const CollisionSettings& settings) {
    collision_ = settings;
    return std::monostate{};
}

// ----- evaluation

bool sensorAlerts(SensorCondition condition, double value, double threshold, double thresholdMax) noexcept {
    switch (condition) {
        case SensorCondition::Less: return value < threshold;
        case SensorCondition::Greater: return value > threshold;
        case SensorCondition::OutsideRange: return value < threshold || value > thresholdMax;
    }
    return false;
}

Result<SensorReport> evaluateSensors(const AssemblyDocument& document) {
    SensorReport report;
    if (document.sensors().empty()) return report;
    auto placed = document.placedParts();
    if (!placed) return placed.error();

    // The mass report is computed once, and only when a mass sensor needs it.
    std::optional<Result<AssemblyMassReport>> mass;
    auto massReport = [&]() -> const Result<AssemblyMassReport>& {
        if (!mass) mass = computeAssemblyMass(document);
        return *mass;
    };
    std::vector<AssemblyMeasurementInfo> measurements;
    bool measured = false;

    for (const AssemblySensor& s : document.sensors()) {
        SensorState st;
        st.id = s.id;
        st.name = s.name.empty() ? s.id : s.name;
        st.kind = s.kind;
        st.condition = s.condition;
        st.threshold = s.threshold;
        st.thresholdMax = s.thresholdMax;
        st.unit = s.kind == SensorKind::Mass ? "kg" : "mm";
        auto finish = [&](SensorStatus status, std::string reason = {}) {
            st.status = status;
            st.reason = std::move(reason);
        };
        // A component of the sensor that is gone (or suppressed) makes the sensor dangling.
        auto missingPath = [&](const std::vector<OccurrencePath>& group) -> std::string {
            for (const OccurrencePath& p : group) {
                auto w = document.worldPlacement(p);
                if (!w) return w.error().message;
                const Occurrence* o = document.findOccurrence(p.back());
                if (o && o->suppressed) return "component '" + o->name + "' is suppressed";
            }
            return {};
        };
        if (!s.enabled) {
            finish(SensorStatus::Disabled);
            document.exchangeSensorAlert(s.id, false);
            report.sensors.push_back(std::move(st));
            continue;
        }
        if (s.kind == SensorKind::Mass) {
            std::string gone = missingPath(s.a);
            if (!gone.empty()) {
                finish(SensorStatus::Dangling, gone);
            } else {
                const Result<AssemblyMassReport>& r = massReport();
                if (!r) {
                    finish(SensorStatus::Error, r.error().message);
                } else {
                    double total = 0.0;
                    std::string missing;
                    for (const MassNode& n : r.value().nodes) {
                        if (n.kind != DefinitionKind::Part) continue;
                        if (!s.a.empty() && !partOf(n.path, s.a)) continue;
                        if (!n.mass) missing += (missing.empty() ? "" : ", ") + n.pathName;
                        else total += n.mass->mass;
                    }
                    if (!missing.empty()) finish(SensorStatus::Error, "no mass for: " + missing);
                    else st.value = total;
                }
            }
        } else if (s.kind == SensorKind::Clearance) {
            std::string gone = missingPath(s.a);
            if (gone.empty()) gone = missingPath(s.b);
            if (!gone.empty()) {
                finish(SensorStatus::Dangling, gone);
            } else {
                ClearanceGroup ga{"A", s.a};
                ClearanceGroup gb{"B", s.b};
                auto d = minimumDistance(document, ga, gb);
                if (!d) {
                    finish(SensorStatus::Error, d.error().message);
                } else {
                    st.value = d.value().distance;
                    st.pointA = d.value().pointA;
                    st.pointB = d.value().pointB;
                }
            }
        } else {
            if (!measured) {
                measurements = document.measurements();
                measured = true;
            }
            auto it = std::find_if(measurements.begin(), measurements.end(),
                                   [&](const AssemblyMeasurementInfo& m) { return m.saved.id == s.measurement; });
            if (it == measurements.end()) finish(SensorStatus::Dangling, "no measurement '" + s.measurement + "'");
            else if (it->dangling) finish(SensorStatus::Dangling, it->reason);
            else st.value = it->value;
        }
        if (st.status == SensorStatus::Ok) {
            const bool alert = sensorAlerts(s.condition, st.value, s.threshold, s.thresholdMax);
            const bool before = document.exchangeSensorAlert(s.id, alert);
            if (alert) {
                st.status = SensorStatus::Alert;
                st.newlyAlerted = !before;
                ++report.alerts;
                if (st.newlyAlerted) ++report.newAlerts;
            }
        } else {
            document.exchangeSensorAlert(s.id, false);
        }
        report.sensors.push_back(std::move(st));
    }
    return report;
}

}  // namespace bendcore::assembly_v2
