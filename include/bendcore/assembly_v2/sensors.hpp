#pragma once

// Sensors of an assembly (docs/assembly/ANALYSIS.md, section 9): mass, clearance and distance with a
// threshold. The definitions are stored in the document (AssemblySensor); the values are recomputed on
// every call, so a rebuild of the assembly (a move, a replacement, a changed mate) shows up at once.

#include <bendcore/assembly_v2/assembly_document.hpp>

#include <string>
#include <vector>

namespace bendcore::assembly_v2 {

enum class SensorStatus {
    Ok,        // the value is computed and the condition does not hold
    Alert,     // the condition holds: warning
    Disabled,  // the sensor is switched off
    Dangling,  // a component or a measurement of the sensor no longer exists
    Error      // the value cannot be computed (a part without a mass, a failed distance)
};
const char* toString(SensorStatus status) noexcept;

struct SensorState {
    std::string id;
    std::string name;
    SensorKind kind = SensorKind::Mass;
    SensorCondition condition = SensorCondition::Less;
    SensorStatus status = SensorStatus::Ok;
    double value = 0.0;         // valid for Ok and Alert
    std::string unit;           // kg | mm
    double threshold = 0.0;
    double thresholdMax = 0.0;
    bool newlyAlerted = false;  // Alert now, and the previous evaluation was not an alert
    std::string reason;         // Dangling and Error: the cause
    // Clearance: the closest points of the two groups (world frame).
    Vec3 pointA = Vec3::Zero();
    Vec3 pointB = Vec3::Zero();
};

struct SensorReport {
    std::vector<SensorState> sensors;  // in the order of the document
    std::size_t alerts = 0;            // sensors in the Alert status
    std::size_t newAlerts = 0;         // of them, newly alerted
};

// The condition of a sensor for a value: Less - value < threshold, Greater - value > threshold,
// OutsideRange - value < threshold or value > thresholdMax. Strict inequalities: a value equal to the
// threshold does not alert.
bool sensorAlerts(SensorCondition condition, double value, double threshold, double thresholdMax) noexcept;

// Recomputes all sensors of the document. A failed sensor does not fail the call: its status says why.
// Updates the remembered alert state of the sensors (AssemblyDocument::exchangeSensorAlert), which gives
// newlyAlerted. Errors: only a failed expansion of the document (placedParts).
kernel::Result<SensorReport> evaluateSensors(const AssemblyDocument& document);

}  // namespace bendcore::assembly_v2
