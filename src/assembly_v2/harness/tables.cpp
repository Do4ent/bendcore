// Connector library (generic), wire table and bundle diameter (docs/assembly/HARNESS.md). The wire table
// is written from memory: verified == false.

#include <bendcore/assembly_v2/harness.hpp>

#include <cmath>
#include <numbers>

namespace bendcore::assembly_v2::harness {

namespace {

// Rows x columns of contacts with a pitch; the numbering runs along the rows.
ConnectorType rectangular(int rows, int columns) {
    constexpr double pitch = 5.0;
    ConnectorType t;
    t.key = "rect-" + std::to_string(rows) + "x" + std::to_string(columns);
    const std::string n = std::to_string(rows * columns);
    t.nameRu = "прямоугольный, " + n + " конт. (" + std::to_string(rows) + "×" + std::to_string(columns) + ")";
    t.nameEn = "rectangular, " + n + " contacts (" + std::to_string(rows) + "x" + std::to_string(columns) + ")";
    t.width = columns * pitch + 4.0;
    t.height = rows * pitch + 4.0;
    t.depth = 20.0;
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < columns; ++c)
            t.contacts.push_back({std::to_string(r * columns + c + 1),
                                  {(c - (columns - 1) / 2.0) * pitch, ((rows - 1) / 2.0 - r) * pitch, -t.depth}});
    return t;
}

// One central contact and a ring (or two) around it.
ConnectorType circular(int count, double diameter) {
    ConnectorType t;
    t.key = "round-" + std::to_string(count);
    t.nameRu = "круглый, " + std::to_string(count) + " конт.";
    t.nameEn = "circular, " + std::to_string(count) + " contacts";
    t.round = true;
    t.width = t.height = diameter;
    t.depth = 30.0;
    const std::vector<int> rings = count <= 4 ? std::vector<int>{count} : count <= 7 ? std::vector<int>{1, 6} : std::vector<int>{1, 6, 12};
    int number = 1;
    for (std::size_t ring = 0; ring < rings.size(); ++ring) {
        const double radius = rings.size() == 1 ? diameter * 0.2 : ring * diameter * 0.4 / (rings.size() - 1);
        for (int i = 0; i < rings[ring]; ++i) {
            const double a = std::numbers::pi / 2 - 2 * std::numbers::pi * i / rings[ring];
            t.contacts.push_back({std::to_string(number++), {radius * std::cos(a), radius * std::sin(a), -t.depth}});
        }
    }
    return t;
}

}  // namespace

std::vector<ConnectorType> connectorTypes() {
    return {rectangular(1, 2), rectangular(1, 4), rectangular(2, 3), rectangular(2, 5), rectangular(2, 8),
            circular(4, 20.0), circular(7, 24.0), circular(19, 36.0)};
}

std::optional<ConnectorType> findConnectorType(std::string_view key) {
    for (ConnectorType& t : connectorTypes())
        if (t.key == key) return std::move(t);
    return std::nullopt;
}

std::vector<WireSize> wireTable() {
    return {{0.35, 1.8}, {0.5, 2.1}, {0.75, 2.4}, {1.0, 2.7}, {1.5, 3.1}, {2.5, 3.7}, {4.0, 4.4}, {6.0, 5.0}, {10.0, 6.7}};
}

std::optional<WireSize> wireSize(double section) {
    for (const WireSize& w : wireTable())
        if (std::abs(w.section - section) < 1e-9) return w;
    return std::nullopt;
}

std::vector<std::string> wireColors() {
    return {"black", "red", "blue", "brown", "yellow-green", "white", "yellow", "green", "grey", "orange", "violet"};
}

double bundleDiameter(const std::vector<double>& diameters, double packing) {
    if (diameters.size() < 2) return diameters.empty() ? 0.0 : diameters.front();
    double sum = 0.0;
    for (const double d : diameters) sum += d * d;
    return packing * std::sqrt(sum);
}

}  // namespace bendcore::assembly_v2::harness
