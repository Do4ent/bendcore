// Geometry caches, lazy B-rep and simplified representations of an assembly document
// (docs/assembly/LARGE_ASSEMBLIES.md).
#include <bendcore/assembly_v2/assembly_document.hpp>

#include <bendcore/kernel/shape.hpp>

#include <Standard_Failure.hxx>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

const std::vector<LodSetting>& defaultLodSettings() {
    static const std::vector<LodSetting> s{{0.002, 0.25}, {0.01, 0.5}, {0.05, 1.0}};
    return s;
}

double CachedProperties::diagonal() const noexcept {
    return std::hypot(max[0] - min[0], max[1] - min[1], max[2] - min[2]);
}

Result<std::shared_ptr<const GeometryCache>> buildGeometryCache(const TopoDS_Shape& shape,
                                                                const modeling::NamedShape* elementMap,
                                                                const std::vector<LodSetting>& settings, bool parallel) {
    if (shape.IsNull()) return Error{ErrorCode::InvalidInput, "no shape to cache"};
    if (settings.empty()) return Error{ErrorCode::InvalidInput, "no levels of detail"};
    for (const LodSetting& l : settings)
        if (!(l.relativeDeflection > 0.0) || !(l.angularDeflection > 0.0))
            return Error{ErrorCode::InvalidInput, "a level of detail needs positive deflections"};
    try {
        auto cache = std::make_shared<GeometryCache>();
        const kernel::Shape s(shape);
        CachedProperties& p = cache->properties;
        auto box = s.boundingBox();
        if (!box) return box.error();
        for (int i = 0; i < 3; ++i) {
            p.min[i] = box.value().min[i];
            p.max[i] = box.value().max[i];
        }
        if (auto v = s.volumeProperties()) {
            p.volume = std::abs(v.value().volume);
            for (int i = 0; i < 3; ++i) p.centroid[i] = v.value().centerOfMass[i];
        }
        if (auto a = s.surfaceProperties()) p.area = a.value().area;
        auto topo = kernel::TopologyIndex::build(s);
        if (!topo) return topo.error();
        p.faces = static_cast<std::uint32_t>(topo.value().faces().size());
        p.edges = static_cast<std::uint32_t>(topo.value().edges().size());
        p.vertices = static_cast<std::uint32_t>(topo.value().vertices().size());
        for (const kernel::FaceInfo& f : topo.value().faces()) cache->faceTypes.emplace_back(kernel::toString(f.surface));
        for (const kernel::EdgeInfo& e : topo.value().edges()) cache->edgeTypes.emplace_back(kernel::toString(e.curve));
        if (elementMap)
            for (const modeling::ElementRecord& r : elementMap->records(modeling::ElementKind::Face))
                if (r.name.rfind("Fastener:", 0) == 0) {
                    p.fastener = true;
                    break;
                }
        const double diagonal = std::max(p.diagonal(), 1e-3);
        for (const LodSetting& l : settings) {
            kernel::TessellationParams params;
            params.linearDeflection = l.relativeDeflection * diagonal;
            params.angularDeflection = l.angularDeflection;
            params.requireAllFaces = false;
            params.inParallel = parallel;
            auto mesh = kernel::tessellate(s, params);
            if (!mesh) return mesh.error();
            cache->lods.push_back(std::move(mesh).value());
        }
        return std::shared_ptr<const GeometryCache>(std::move(cache));
    } catch (const Standard_Failure& e) {
        return Error{ErrorCode::OperationFailed, std::string("OCCT exception while tessellating: ") + e.what()};
    }
}

// ---- binary form of a mesh: little-endian counts and arrays, then base64

namespace {

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

template <typename T>
void put(std::string& out, const std::vector<T>& v) {
    const std::uint32_t n = static_cast<std::uint32_t>(v.size());
    out.append(reinterpret_cast<const char*>(&n), 4);
    out.append(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(T));
}

template <typename T>
bool get(const std::string& in, std::size_t& at, std::vector<T>& v) {
    std::uint32_t n = 0;
    if (in.size() - at < 4) return false;
    std::memcpy(&n, in.data() + at, 4);
    at += 4;
    if ((in.size() - at) / sizeof(T) < n) return false;
    v.resize(n);
    if (n) std::memcpy(v.data(), in.data() + at, n * sizeof(T));
    at += n * sizeof(T);
    return true;
}

}  // namespace

std::string encodeMesh(const kernel::Mesh& mesh) {
    std::string bytes;
    put(bytes, mesh.positions);
    put(bytes, mesh.normals);
    put(bytes, mesh.indices);
    std::vector<std::uint32_t> spans;
    for (const kernel::FaceSpan& s : mesh.faceSpans) spans.insert(spans.end(), {s.faceIndex, s.firstIndex, s.indexCount});
    put(bytes, spans);
    std::vector<std::uint32_t> edges;
    std::vector<float> points;
    for (const kernel::EdgePolyline& e : mesh.edgePolylines) {
        edges.insert(edges.end(), {e.edgeIndex, static_cast<std::uint32_t>(e.points.size())});
        points.insert(points.end(), e.points.begin(), e.points.end());
    }
    put(bytes, edges);
    put(bytes, points);
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t rest = std::min<std::size_t>(3, bytes.size() - i);
        std::uint32_t w = 0;
        for (std::size_t k = 0; k < 3; ++k)
            w = (w << 8) | (k < rest ? static_cast<unsigned char>(bytes[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k) out.push_back(k <= rest ? kAlphabet[(w >> (18 - 6 * k)) & 63] : '=');
    }
    return out;
}

Result<kernel::Mesh> decodeMesh(const std::string& text) {
    const Error bad{ErrorCode::ParseError, "invalid cached mesh"};
    if (text.size() % 4 != 0) return bad;
    static const auto table = [] {
        std::array<int, 256> t{};
        t.fill(-1);
        for (int i = 0; i < 64; ++i) t[static_cast<unsigned char>(kAlphabet[i])] = i;
        return t;
    }();
    std::string bytes;
    bytes.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        std::uint32_t w = 0;
        std::size_t pad = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const char c = text[i + k];
            int v = 0;
            if (c == '=' && i + 4 == text.size() && k >= 2) ++pad;
            else if (pad || (v = table[static_cast<unsigned char>(c)]) < 0) return bad;
            w = (w << 6) | static_cast<std::uint32_t>(v);
        }
        for (std::size_t k = 0; k < 3 - pad; ++k) bytes.push_back(static_cast<char>((w >> (16 - 8 * k)) & 255));
    }
    kernel::Mesh m;
    std::size_t at = 0;
    std::vector<std::uint32_t> spans, edges;
    std::vector<float> points;
    if (!get(bytes, at, m.positions) || !get(bytes, at, m.normals) || !get(bytes, at, m.indices) || !get(bytes, at, spans) ||
        !get(bytes, at, edges) || !get(bytes, at, points) || at != bytes.size())
        return bad;
    const std::size_t vertices = m.positions.size() / 3;
    if (m.positions.size() % 3 || m.normals.size() != m.positions.size() || m.indices.size() % 3 || spans.size() % 3 ||
        edges.size() % 2)
        return bad;
    for (std::uint32_t i : m.indices)
        if (i >= vertices) return bad;
    for (std::size_t i = 0; i < spans.size(); i += 3) {
        if (spans[i + 1] > m.indices.size() || spans[i + 2] > m.indices.size() - spans[i + 1]) return bad;
        m.faceSpans.push_back({spans[i], spans[i + 1], spans[i + 2]});
    }
    std::size_t first = 0;
    for (std::size_t i = 0; i < edges.size(); i += 2) {
        if (edges[i + 1] > points.size() - first) return bad;
        kernel::EdgePolyline e;
        e.edgeIndex = edges[i];
        e.points.assign(points.begin() + static_cast<std::ptrdiff_t>(first),
                        points.begin() + static_cast<std::ptrdiff_t>(first + edges[i + 1]));
        first += edges[i + 1];
        m.edgePolylines.push_back(std::move(e));
    }
    return m;
}

// ---- document

void AssemblyDocument::hydrate(DefinitionId id) const {
    if (id >= definitions_.size() || !definitions_[id].deferred) return;
    Definition& d = definitions_[id];
    auto parsed = d.deferred->parse();
    if (!parsed) {
        d.loadError = parsed.error().message;
        return;  // stays deferred: the file text is kept for saving
    }
    auto topology = kernel::TopologyIndex::build(kernel::Shape(parsed.value()->shape));
    if (!topology) {
        d.loadError = topology.error().message;
        return;
    }
    d.shape = parsed.value()->shape;
    d.elementMap = parsed.value()->elementMap;
    d.topology = std::make_shared<const kernel::TopologyIndex>(std::move(topology).value());
    d.loadError.clear();
    d.deferred.reset();
}

std::size_t AssemblyDocument::pendingGeometry() const {
    return static_cast<std::size_t>(
        std::count_if(definitions_.begin(), definitions_.end(), [](const Definition& d) { return d.deferred != nullptr; }));
}

Status AssemblyDocument::loadGeometry(DefinitionId id) const {
    if (!hasDefinition(id)) return Status::failure(ErrorCode::InvalidInput, "unknown definition " + std::to_string(id));
    hydrate(id);
    if (definitions_[id].deferred)
        return Status::failure(ErrorCode::OperationFailed,
                               "part '" + definitions_[id].name + "': " + definitions_[id].loadError);
    return std::monostate{};
}

Status AssemblyDocument::loadGeometry() const {
    for (const Definition& d : definitions_)
        if (d.deferred)
            if (auto s = loadGeometry(d.id); !s) return s;
    return std::monostate{};
}

std::shared_ptr<const GeometryCache> AssemblyDocument::geometryCache(DefinitionId id) const {
    if (!hasDefinition(id) || definitions_[id].kind != DefinitionKind::Part) return nullptr;
    Definition& d = definitions_[id];
    if (d.cache && d.cache->revision == d.revision) return d.cache;
    hydrate(id);
    if (d.shape.IsNull()) return nullptr;
    auto built = buildGeometryCache(d.shape, d.elementMap.get());
    if (!built) return nullptr;
    auto cache = std::make_shared<GeometryCache>(*built.value());
    cache->revision = d.revision;
    d.cache = std::move(cache);
    return d.cache;
}

Status AssemblyDocument::buildCaches(const std::vector<LodSetting>& settings, bool parallel) const {
    for (Definition& d : definitions_) {
        if (d.kind != DefinitionKind::Part || (d.cache && d.cache->revision == d.revision)) continue;
        hydrate(d.id);
        if (d.shape.IsNull()) continue;
        auto built = buildGeometryCache(d.shape, d.elementMap.get(), settings, parallel);
        if (!built) return Status::failure(built.error().code, "part '" + d.name + "': " + built.error().message);
        auto cache = std::make_shared<GeometryCache>(*built.value());
        cache->revision = d.revision;
        d.cache = std::move(cache);
    }
    return std::monostate{};
}

// ---- simplified representations

namespace {

Status checkRules(const SimplifyRules& r) {
    if (!std::isfinite(r.minSize) || r.minSize < 0.0)
        return Status::failure(ErrorCode::InvalidInput, "the smallest size of a representation must be >= 0");
    return std::monostate{};
}

}  // namespace

Result<std::uint32_t> AssemblyDocument::addRepresentation(SimplifiedRepresentation representation) {
    if (auto s = checkRules(representation.rules); !s) return s.error();
    representation.id = nextRepresentation_++;
    if (representation.name.empty()) representation.name = "Representation" + std::to_string(representation.id);
    representations_.push_back(std::move(representation));
    return representations_.back().id;
}

Status AssemblyDocument::updateRepresentation(const SimplifiedRepresentation& representation) {
    if (auto s = checkRules(representation.rules); !s) return s;
    for (SimplifiedRepresentation& r : representations_)
        if (r.id == representation.id) {
            r = representation;
            if (r.name.empty()) r.name = "Representation" + std::to_string(r.id);
            return std::monostate{};
        }
    return Status::failure(ErrorCode::InvalidInput, "unknown representation " + std::to_string(representation.id));
}

Status AssemblyDocument::removeRepresentation(std::uint32_t id) {
    const auto it = std::find_if(representations_.begin(), representations_.end(),
                                 [id](const SimplifiedRepresentation& r) { return r.id == id; });
    if (it == representations_.end())
        return Status::failure(ErrorCode::InvalidInput, "unknown representation " + std::to_string(id));
    representations_.erase(it);
    return std::monostate{};
}

}  // namespace bendcore::assembly_v2
