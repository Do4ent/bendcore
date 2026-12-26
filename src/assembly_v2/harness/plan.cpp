// Parameters of a harness and its pure geometry: tree of branches, wire paths, lengths, bundle diameters,
// bend radius control and the connection table (docs/assembly/HARNESS.md).

#include <bendcore/assembly_v2/harness.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <set>

namespace bendcore::assembly_v2::harness {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;
using nlohmann::json;

namespace {

Error bad(const std::string& message) { return Error{ErrorCode::InvalidInput, message}; }

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

double number(const json& j, const char* what) {
    if (!j.is_number() || !std::isfinite(j.get<double>())) throw bad("harness: " + std::string(what) + " must be a number");
    return j.get<double>();
}
std::string str(const json& j, const char* what) {
    if (!j.is_string() || j.get<std::string>().empty()) throw bad("harness: " + std::string(what) + " must be a non-empty string");
    return j.get<std::string>();
}
const json& list(const json& j, const char* what) {
    if (!j.is_array()) throw bad("harness: " + std::string(what) + " must be an array");
    return j;
}
void onlyKeys(const json& j, const char* what, std::initializer_list<const char*> keys) {
    if (!j.is_object()) throw bad("harness: " + std::string(what) + " must be an object");
    for (const auto& [key, value] : j.items())
        if (std::none_of(keys.begin(), keys.end(), [&](const char* k) { return key == k; }))
            throw bad("harness: " + std::string(what) + " has the unknown key '" + key + "'");
}
const json& member(const json& j, const char* key, const char* what) {
    if (!j.contains(key)) throw bad("harness: " + std::string(what) + " needs the key '" + key + "'");
    return j.at(key);
}

PointSpec pointFrom(const json& j, const char* what) {
    PointSpec p;
    if (j.is_array()) {
        if (j.size() != 3) throw bad("harness: " + std::string(what) + " must be [x, y, z]");
        p.point = Vec3(number(j[0], what), number(j[1], what), number(j[2], what));
        return p;
    }
    onlyKeys(j, what, {"component", "face", "offset", "name"});
    for (const json& id : list(member(j, "component", what), what)) {
        if (!id.is_number_unsigned()) throw bad("harness: " + std::string(what) + " takes positive component ids");
        p.component.push_back(id.get<OccurrenceId>());
    }
    const json& face = member(j, "face", what);
    if (!face.is_number_unsigned() || p.component.empty()) throw bad("harness: " + std::string(what) + " needs a component and a face");
    p.face = face.get<std::uint32_t>();
    if (j.contains("offset")) p.offset = number(j.at("offset"), what);
    return p;
}

json pointJson(const PointSpec& p) {
    if (p.point) return json::array({p.point->x(), p.point->y(), p.point->z()});
    return {{"component", p.component}, {"face", *p.face}, {"offset", p.offset}};
}

End endFrom(const json& j, const char* what) {
    const std::string text = str(j, what);
    const std::size_t colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == text.size())
        throw bad("harness: " + std::string(what) + " must be 'connector:contact'");
    return {text.substr(0, colon), text.substr(colon + 1)};
}

HarnessSpec parse(const json& j) {
    onlyKeys(j, "harness", {"wires", "cables", "nodes", "branches", "lead", "bendRadius", "minBendFactor", "packing", "slackPercent", "slackPerEnd"});
    HarnessSpec s;
    std::set<std::string> cableNames, wireNames, nodeNames;
    if (j.contains("cables"))
        for (const json& c : list(j.at("cables"), "cables")) {
            onlyKeys(c, "cable", {"name", "jacket"});
            CableSpec cable{str(member(c, "name", "cable"), "cable name")};
            if (c.contains("jacket")) cable.jacket = number(c.at("jacket"), "jacket");
            if (cable.jacket < 0 || !cableNames.insert(cable.name).second) throw bad("cable '" + cable.name + "' is wrong or repeated");
            s.cables.push_back(cable);
        }
    for (const json& w : list(member(j, "wires", "harness"), "wires")) {
        onlyKeys(w, "wire", {"name", "section", "color", "cable", "from", "to"});
        WireSpec wire;
        wire.name = str(member(w, "name", "wire"), "wire name");
        wire.section = number(member(w, "section", "wire"), "section");
        if (!wireSize(wire.section)) throw bad("wire '" + wire.name + "': no section " + num(wire.section) + " in the wire table");
        if (w.contains("color")) wire.color = str(w.at("color"), "color");
        const auto colors = wireColors();
        if (std::find(colors.begin(), colors.end(), wire.color) == colors.end()) throw bad("wire '" + wire.name + "': unknown colour " + wire.color);
        if (w.contains("cable")) wire.cable = str(w.at("cable"), "cable");
        if (!wire.cable.empty() && !cableNames.count(wire.cable)) s.cables.push_back({wire.cable}), cableNames.insert(wire.cable);
        wire.from = endFrom(member(w, "from", "wire"), "from");
        wire.to = endFrom(member(w, "to", "wire"), "to");
        if (!wireNames.insert(wire.name).second) throw bad("repeated wire name '" + wire.name + "'");
        s.wires.push_back(wire);
    }
    if (s.wires.empty()) throw bad("a harness needs at least one wire");
    if (j.contains("nodes"))
        for (const json& n : list(j.at("nodes"), "nodes")) {
            if (!n.is_object()) throw bad("node must be an object");
            NodeSpec node;
            node.name = str(member(n, "name", "node"), "node name");
            if (n.contains("point")) {
                onlyKeys(n, "node", {"name", "point"});
                node.at = pointFrom(n.at("point"), "node point");
            } else {
                node.at = pointFrom(n, "node");
            }
            if (!nodeNames.insert(node.name).second) throw bad("repeated node '" + node.name + "'");
            s.nodes.push_back(node);
        }
    for (const json& b : list(member(j, "branches", "harness"), "branches")) {
        onlyKeys(b, "branch", {"from", "to", "via"});
        BranchSpec branch{str(member(b, "from", "branch"), "from"), str(member(b, "to", "branch"), "to"), {}};
        if (b.contains("via"))
            for (const json& v : list(b.at("via"), "via")) branch.via.push_back(pointFrom(v, "via"));
        s.branches.push_back(branch);
    }
    auto option = [&](const char* key, double& value, double min) {
        if (!j.contains(key)) return;
        value = number(j.at(key), key);
        if (value < min) throw bad("harness: " + std::string(key) + " must be at least " + num(min));
    };
    option("lead", s.lead, 0.0);
    option("bendRadius", s.bendRadius, 0.0);
    option("minBendFactor", s.minBendFactor, 0.0);
    option("packing", s.packing, 1.0);
    option("slackPercent", s.slackPercent, 0.0);
    option("slackPerEnd", s.slackPerEnd, 0.0);
    return s;
}

}  // namespace

Result<HarnessSpec> parseHarness(const std::string& text) {
    const json j = json::parse(text, nullptr, false);
    if (j.is_discarded()) return bad("harness parameters are not JSON");
    try {
        return parse(j);
    } catch (const Error& e) {
        return e;
    } catch (const json::exception& e) {
        return bad(std::string("harness parameters: ") + e.what());
    }
}

std::string harnessToJson(const HarnessSpec& s) {
    json j = {{"wires", json::array()}, {"branches", json::array()}, {"lead", s.lead}, {"bendRadius", s.bendRadius},
              {"minBendFactor", s.minBendFactor}, {"packing", s.packing}, {"slackPercent", s.slackPercent}, {"slackPerEnd", s.slackPerEnd}};
    for (const WireSpec& w : s.wires) {
        json x = {{"name", w.name}, {"section", w.section}, {"color", w.color},
                  {"from", w.from.connector + ":" + w.from.contact}, {"to", w.to.connector + ":" + w.to.contact}};
        if (!w.cable.empty()) x["cable"] = w.cable;
        j["wires"].push_back(x);
    }
    for (const CableSpec& c : s.cables) j["cables"].push_back({{"name", c.name}, {"jacket", c.jacket}});
    for (const NodeSpec& n : s.nodes) {
        json x = n.at.point ? json{{"point", pointJson(n.at)}} : pointJson(n.at);
        x["name"] = n.name;
        j["nodes"].push_back(x);
    }
    for (const BranchSpec& b : s.branches) {
        json via = json::array();
        for (const PointSpec& v : b.via) via.push_back(pointJson(v));
        j["branches"].push_back({{"from", b.from}, {"to", b.to}, {"via", via}});
    }
    return j.dump();
}

Result<HarnessPlan> planHarness(const HarnessSpec& spec, const Geometry& g) {
    try {
        std::map<std::string, const Geometry::Connector*> connectors;
        std::map<std::string, Vec3> nodes;
        for (const auto& [name, c] : g.connectors) connectors[name] = &c;
        for (const auto& [name, p] : g.nodes) {
            if (connectors.count(name)) throw bad("the node '" + name + "' has the name of a connector");
            nodes[name] = p;
        }
        if (spec.branches.empty()) throw bad("a harness needs at least one branch");

        // Tree of the branches.
        std::map<std::string, std::vector<int>> at;
        std::map<std::string, std::string> parent;
        auto root = [&](std::string n) {
            while (parent.count(n) && parent[n] != n) n = parent[n];
            return n;
        };
        for (std::size_t i = 0; i < spec.branches.size(); ++i) {
            const BranchSpec& b = spec.branches[i];
            for (const std::string* name : {&b.from, &b.to}) {
                if (!connectors.count(*name) && !nodes.count(*name)) throw bad("unknown connector or node '" + *name + "'");
                parent.try_emplace(*name, *name);
                at[*name].push_back(static_cast<int>(i));
            }
            const std::string a = root(b.from), c = root(b.to);
            if (a == c) throw bad("the branches form a loop at '" + b.to + "'");
            parent[a] = c;
        }
        std::set<std::string> components;
        for (const auto& [name, branches] : at) {
            components.insert(root(name));
            if (connectors.count(name) && branches.size() > 1) throw bad("connector '" + name + "' ends more than one branch");
            if (nodes.count(name) && branches.size() < 3)
                throw bad("junction '" + name + "' needs three branches: write a support as a point of a branch");
        }
        if (components.size() > 1) throw bad("the branches are not connected");

        HarnessPlan plan;
        // Paths of the wires.
        std::set<std::pair<std::string, std::string>> used;
        for (const WireSpec& w : spec.wires) {
            for (const End* end : {&w.from, &w.to}) {
                const auto c = connectors.find(end->connector);
                if (c == connectors.end() || !at.count(end->connector))
                    throw bad("wire '" + w.name + "': connector '" + end->connector + "' is not in the harness");
                const auto& names = c->second->contacts;
                if (std::find(names.begin(), names.end(), end->contact) == names.end())
                    throw bad("wire '" + w.name + "': connector '" + end->connector + "' has no contact " + end->contact);
                if (!used.insert({end->connector, end->contact}).second)
                    throw bad("contact " + end->connector + ":" + end->contact + " is used twice");
            }
            if (w.from.connector == w.to.connector) throw bad("wire '" + w.name + "' starts and ends at one connector");
            std::map<std::string, int> via{{w.from.connector, -1}};
            std::vector<std::string> queue{w.from.connector};
            for (std::size_t head = 0; head < queue.size(); ++head) {
                const std::string here = queue[head];
                for (const int i : at[here]) {
                    const std::string& other = spec.branches[i].from == here ? spec.branches[i].to : spec.branches[i].from;
                    if (via.emplace(other, i).second) queue.push_back(other);
                }
            }
            WirePlan wire{w, wireSize(w.section)->diameter};
            for (std::string n = w.to.connector; n != w.from.connector;) {
                const int i = via.at(n);
                wire.path.push_back(i);
                n = spec.branches[i].from == n ? spec.branches[i].to : spec.branches[i].from;
            }
            std::reverse(wire.path.begin(), wire.path.end());
            plan.wires.push_back(wire);
        }

        for (std::size_t i = 0; i < spec.branches.size(); ++i) {
            const BranchSpec& b = spec.branches[i];
            BranchPlan out;
            out.from = b.from;
            out.to = b.to;
            std::vector<double> diameters;
            std::map<std::string, std::vector<double>> cables;
            for (const WirePlan& w : plan.wires) {
                if (std::find(w.path.begin(), w.path.end(), static_cast<int>(i)) == w.path.end()) continue;
                out.wires.push_back(w.wire.name);
                if (w.wire.cable.empty()) diameters.push_back(w.outer);
                else cables[w.wire.cable].push_back(w.outer);
            }
            for (const auto& [name, cores] : cables) {
                double jacket = kDefaultJacket;
                for (const CableSpec& c : spec.cables)
                    if (c.name == name) jacket = c.jacket;
                diameters.push_back(bundleDiameter(cores, spec.packing) + 2 * jacket);
            }
            out.diameter = bundleDiameter(diameters, spec.packing);
            const std::string label = b.from + "–" + b.to;
            if (out.wires.empty())
                plan.notes.push_back({"Ветвь " + label + ": нет проводов", "Branch " + label + ": no wires"});
            out.minRadius = spec.minBendFactor * out.diameter;
            out.radius = spec.bendRadius > 0 ? spec.bendRadius : out.minRadius;
            std::vector<Vec3> points;
            auto terminal = [&](const std::string& name, bool start) {
                std::vector<Vec3> t;
                if (const auto c = connectors.find(name); c != connectors.end()) {
                    t = {c->second->entry, c->second->entry + c->second->exit.normalized() * spec.lead};
                    if (!start) std::reverse(t.begin(), t.end());
                } else {
                    t = {nodes.at(name)};
                }
                points.insert(points.end(), t.begin(), t.end());
            };
            terminal(b.from, true);
            points.insert(points.end(), g.via.at(i).begin(), g.via.at(i).end());
            terminal(b.to, false);
            auto rounded = trace::roundTrace(points, out.radius);
            if (!rounded) throw bad("harness branch " + label + ": " + rounded.error().message);
            out.trace = std::move(rounded).value();
            double smallest = out.radius;
            for (std::size_t k = 1; k + 1 < out.trace.points.size(); ++k) smallest = std::min(smallest, out.trace.corners[k].radius);
            if (!out.wires.empty() && smallest < out.minRadius - 1e-9)
                plan.notes.push_back({"Ветвь " + label + ": радиус изгиба " + num(smallest) + " мм меньше минимального " + num(out.minRadius) + " мм",
                                      "Branch " + label + ": bend radius " + num(smallest) + " mm is below the minimum " + num(out.minRadius) + " mm"});
            plan.branches.push_back(std::move(out));
        }
        for (WirePlan& w : plan.wires) {
            for (const int i : w.path) w.length += plan.branches[i].trace.length;
            w.cut = w.length * (1 + spec.slackPercent / 100) + 2 * spec.slackPerEnd;
        }
        return plan;
    } catch (const Error& e) {
        return e;
    }
}

std::string connectionCsv(const HarnessPlan& plan, bool russian) {
    static const std::map<std::string, std::string> colorsRu = {
        {"black", "чёрный"}, {"red", "красный"}, {"blue", "синий"}, {"brown", "коричневый"}, {"yellow-green", "жёлто-зелёный"},
        {"white", "белый"}, {"yellow", "жёлтый"}, {"green", "зелёный"}, {"grey", "серый"}, {"orange", "оранжевый"}, {"violet", "фиолетовый"}};
    std::string out = russian ? "Провод;Кабель;Сечение, мм²;Цвет;Откуда;Куда;Длина по трассе, мм;Длина с запасом, мм\n"
                              : "Wire;Cable;Section, mm2;Colour;From;To;Route length, mm;Cut length, mm\n";
    auto field = [](const std::string& s) {
        if (s.find_first_of(";\"\n") == std::string::npos) return s;
        std::string q = "\"";
        for (const char c : s) q += c == '"' ? std::string("\"\"") : std::string(1, c);
        return q + "\"";
    };
    for (const WirePlan& w : plan.wires) {
        char lengths[64];
        std::snprintf(lengths, sizeof lengths, "%.1f;%.1f", w.length, w.cut);
        out += field(w.wire.name) + ";" + field(w.wire.cable) + ";" + num(w.wire.section) + ";" +
               (russian ? colorsRu.at(w.wire.color) : w.wire.color) + ";" + field(w.wire.from.connector + ":" + w.wire.from.contact) + ";" +
               field(w.wire.to.connector + ":" + w.wire.to.contact) + ";" + lengths + "\n";
    }
    return out;
}

}  // namespace bendcore::assembly_v2::harness
