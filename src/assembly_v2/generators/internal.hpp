#pragma once

// Internals of the engineering generators: parameter access, report builder and calculation results.

#include <bendcore/assembly_v2/generators.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace bendcore::assembly_v2::generators::detail {

inline constexpr double kPi = 3.14159265358979323846;

// Thrown by parameter reading and the calculations; caught at the public boundary.
// The name is the one of the bindings: the kernel message coverage test reads every
// "throw InputError(...)" as an InvalidInput message that needs a localized template.
struct InputError {
    explicit InputError(std::string text) : message(std::move(text)) {}
    std::string message;
};

class Params {
public:
    Params(GeneratorKind kind, const std::string& text);
    double num(const std::string& key) const;
    double positive(const std::string& key) const;
    double nonNegative(const std::string& key) const;
    int integer(const std::string& key, int min, int max) const;
    std::string str(const std::string& key) const;
    std::string canonical() const { return values_.dump(); }

private:
    nlohmann::json values_;
};

// Rows of numbers "a, b, c; d, e, f" ('x' or '×' also separate numbers). Empty text: no rows.
std::vector<std::vector<double>> parseRows(const std::string& text, const std::string& what, std::size_t min,
                                           std::size_t max);

std::string formatNumber(double value);

struct Builder {
    Report report;
    void section(std::string key, std::string ru, std::string en) {
        report.sections.push_back({std::move(key), std::move(ru), std::move(en), {}});
    }
    void row(std::string key, std::string ru, std::string en, double value, std::string unit = {}) {
        report.sections.back().rows.push_back({std::move(key), std::move(ru), std::move(en), std::move(unit), value, {}});
    }
    void text(std::string key, std::string ru, std::string en, std::string value) {
        report.sections.back().rows.push_back({std::move(key), std::move(ru), std::move(en), {}, std::nullopt, std::move(value)});
    }
    void warn(std::string ru, std::string en) { report.notes.push_back({"warning", std::move(ru), std::move(en)}); }
    void review(std::string ru, std::string en) { report.notes.push_back({"review", std::move(ru), std::move(en)}); }
};

// ---------------------------------------------------------------- shaft

struct ShaftStep { double d = 0, length = 0; };
struct ShaftForce { double x = 0, fy = 0, fz = 0; };
struct ShaftGroove { double x = 0, width = 0, depth = 0; };
struct ShaftKeyway { double x = 0, length = 0, b = 0, h = 0, t1 = 0; };
struct Shaft {
    std::vector<ShaftStep> steps;
    std::vector<ShaftGroove> grooves;
    std::vector<ShaftKeyway> keyways;
    double chamfer = 0, length = 0;
    double supportA = 0, supportB = 0;
    double diameterAt(double x) const;  // step diameter (grooves not included)
};
struct ShaftResult {
    Shaft shaft;
    Report report;
};
ShaftResult calculateShaft(const Params& p);

// ---------------------------------------------------------------- V-belt

struct BeltSection {
    const char* name;
    double bp, width, height, pitchToTop, grooveB, grooveH, e, f, minD, minL, maxL, p0Force, p0Bend, massPerMetre;
};
struct VBelt {
    const BeltSection* section = nullptr;
    double d1 = 0, d2 = 0, length = 0, a = 0, angle1 = 0, angle2 = 0, bore1 = 0, bore2 = 0;
    int belts = 0;
    double width() const { return (belts - 1) * section->e + 2 * section->f; }
};
struct VBeltResult {
    VBelt drive;
    Report report;
};
const std::vector<double>& beltLengthRow();
VBeltResult calculateVBelt(const Params& p);

// ---------------------------------------------------------------- chain

struct ChainSize {
    const char* designation;
    double pitch, roller, innerWidth, pin, plateHeight, plate, breaking /*kN*/, mass /*kg/m*/;
};
struct Chain {
    const ChainSize* size = nullptr;
    int z1 = 0, z2 = 0, links = 0;
    double a = 0;  // center distance of the model
    double bore1 = 0, bore2 = 0;
};
struct ChainResult {
    Chain drive;
    Report report;
};
const std::vector<ChainSize>& chainSizes();
ChainResult calculateChain(const Params& p);

// ---------------------------------------------------------------- spring

struct Spring {
    double wire = 0, mean = 0, coils = 0, support = 0, modelLength = 0;
};
struct SpringResult {
    Spring spring;
    Report report;
};
SpringResult calculateSpring(const Params& p);

// ---------------------------------------------------------------- bolted joint

struct BoltJoint {
    int d = 0;
    bool gost = false;
    double t1 = 0, t2 = 0, plateSize = 0, hole = 0, length = 0, washer = 0, nut = 0;
    std::string strengthClass;
};
struct BoltResult {
    BoltJoint joint;
    Report report;
};
BoltResult calculateBolt(const Params& p);

// ---------------------------------------------------------------- toothed gears (gears.cpp)

struct SpurPair {
    double module = 0, width = 0, helix = 0;  // helix in radians
    bool rightHand = true;                    // hand of the pinion; the wheel has the opposite one
    int z1 = 0, z2 = 0;
    double x1 = 0, x2 = 0, aw = 0, da1 = 0, da2 = 0, df1 = 0, df2 = 0, bore1 = 0, bore2 = 0;
};
struct SpurResult {
    SpurPair pair;
    Report report;
};
SpurResult calculateSpur(const Params& p);

// Orthogonal straight bevel pair (shaft angle 90 degrees).
struct BevelWheel {
    int z = 0;
    double x = 0, delta = 0, ha = 0, hf = 0, thetaA = 0, deltaA = 0, deltaF = 0, dae = 0, bore = 0;
};
struct BevelPair {
    double module = 0, width = 0, re = 0;
    BevelWheel w1, w2;
};
struct BevelResult {
    BevelPair pair;
    Report report;
};
BevelResult calculateBevel(const Params& p);

struct WormPair {
    double module = 0, q = 0, x = 0, gamma = 0, aw = 0, width = 0, length = 0;
    int z1 = 0, z2 = 0;
    bool rightHand = true;
    double d1 = 0, da1 = 0, df1 = 0, d2 = 0, da2 = 0, df2 = 0, daM2 = 0, bore1 = 0, bore2 = 0;
};
struct WormResult {
    WormPair pair;
    Report report;
};
WormResult calculateWorm(const Params& p);

}  // namespace bendcore::assembly_v2::generators::detail
