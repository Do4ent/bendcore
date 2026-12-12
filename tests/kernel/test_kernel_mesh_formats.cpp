// glTF 2.0 and OBJ export (docs/modeling/EXCHANGE_LEVEL2.md).
//
// The files are decoded here by hand, not by an OCCT reader: GLB container, JSON (nlohmann),
// accessors, indices, base64, OBJ text, MTL. The expected values are analytic: volume and area
// of a box, a cylinder and an assembly of the corpus formulas (tests/corpus/generated/manifest.json
// holds the same numbers), and for curved surfaces the sag bound of an inscribed polygon.

#include <bendcore/kernel/mesh_formats.hpp>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Ax2.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace bendcore::kernel;
using nlohmann::json;

constexpr double kPi = std::numbers::pi;

using Vec3 = std::array<double, 3>;
struct Soup {
    std::vector<std::array<Vec3, 3>> triangles;
    std::size_t vertices = 0;  // vertex records (not shared between faces in OCCT output)
    Vec3 min{1e300, 1e300, 1e300}, max{-1e300, -1e300, -1e300};

    double volume() const {  // divergence theorem
        double v = 0.0;
        for (const auto& t : triangles) {
            const Vec3 &a = t[0], &b = t[1], &c = t[2];
            v += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6.0;
        }
        return v;
    }
    double area() const {
        double s = 0.0;
        for (const auto& t : triangles) {
            const Vec3 u{t[1][0] - t[0][0], t[1][1] - t[0][1], t[1][2] - t[0][2]};
            const Vec3 w{t[2][0] - t[0][0], t[2][1] - t[0][1], t[2][2] - t[0][2]};
            const Vec3 n{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
            s += 0.5 * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        }
        return s;
    }
    void include(const Vec3& p) {
        for (int k = 0; k < 3; ++k) {
            min[k] = std::min(min[k], p[k]);
            max[k] = std::max(max[k], p[k]);
        }
    }
};

// ------------------------------------------------------------------ base64 and GLB

std::string unbase64(const std::string& text) {
    std::string out;
    int val = 0, bits = -8;
    for (const unsigned char c : text) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else continue;
        val = (val << 6) + d;
        bits += 6;
        if (bits >= 0) {
            out += static_cast<char>((val >> bits) & 0xFF);
            bits -= 8;
        }
    }
    return out;
}

std::uint32_t u32(const std::string& s, std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, s.data() + at, 4);
    return v;
}

struct Gltf {
    json doc;
    std::string bin;
};

Gltf parseGlb(const std::string& data) {
    Gltf g;
    EXPECT_GE(data.size(), 28u);
    EXPECT_EQ(data.substr(0, 4), "glTF");
    EXPECT_EQ(u32(data, 4), 2u);
    EXPECT_EQ(u32(data, 8), data.size());
    std::size_t at = 12;
    while (at + 8 <= data.size()) {
        const std::uint32_t length = u32(data, at);
        const std::uint32_t type = u32(data, at + 4);
        const std::string chunk = data.substr(at + 8, length);
        if (type == 0x4E4F534A) g.doc = json::parse(chunk);  // "JSON"
        if (type == 0x004E4942) g.bin = chunk;               // "BIN\0"
        at += 8 + length;
    }
    return g;
}

Gltf parseGltfEmbedded(const std::string& text) {
    Gltf g;
    g.doc = json::parse(text);
    const std::string uri = g.doc["buffers"][0]["uri"];
    const std::string prefix = "data:application/octet-stream;base64,";
    EXPECT_EQ(uri.rfind(prefix, 0), 0u);
    g.bin = unbase64(uri.substr(prefix.size()));
    EXPECT_EQ(g.bin.size(), g.doc["buffers"][0]["byteLength"].get<std::size_t>());
    return g;
}

std::vector<double> readAccessor(const Gltf& g, int accessorIndex, int components) {
    const json& acc = g.doc["accessors"][accessorIndex];
    const json& view = g.doc["bufferViews"][acc["bufferView"].get<int>()];
    const std::size_t count = acc["count"];
    const std::size_t base = view.value("byteOffset", 0) + acc.value("byteOffset", 0);
    const int type = acc["componentType"];
    const std::size_t size = type == 5126 ? 4 : type == 5125 ? 4 : type == 5123 ? 2 : 1;
    const std::size_t stride = view.value("byteStride", components * size);
    std::vector<double> out;
    for (std::size_t i = 0; i < count; ++i) {
        for (int c = 0; c < components; ++c) {
            const std::size_t at = base + i * stride + c * size;
            if (type == 5126) {
                float f;
                std::memcpy(&f, g.bin.data() + at, 4);
                out.push_back(f);
            } else if (type == 5125) {
                out.push_back(u32(g.bin, at));
            } else {
                std::uint16_t v;
                std::memcpy(&v, g.bin.data() + at, 2);
                out.push_back(v);
            }
        }
    }
    return out;
}

struct GltfModel {
    Soup soup;                       // metres, Y-up
    std::set<std::string> colours;   // "r,g,b" of the base colour factors used by primitives
    std::size_t primitives = 0;
    std::set<std::string> nodeNames;
};

std::string colourKey(const json& factor) {
    std::ostringstream os;
    os.precision(4);
    os << std::fixed << factor[0].get<double>() << "," << factor[1].get<double>() << "," << factor[2].get<double>();
    return os.str();
}

using Mat4 = std::array<double, 16>;  // column-major, as in glTF

Mat4 identity() { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }

Mat4 multiply(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row)
            for (int k = 0; k < 4; ++k) r[c * 4 + row] += a[k * 4 + row] * b[c * 4 + k];
    return r;
}

Mat4 nodeMatrix(const json& node) {
    if (node.contains("matrix")) {
        Mat4 m;
        for (int i = 0; i < 16; ++i) m[i] = node["matrix"][i];
        return m;
    }
    Mat4 t = identity();
    if (node.contains("translation")) {
        for (int k = 0; k < 3; ++k) t[12 + k] = node["translation"][k];
    }
    Mat4 r = identity();
    if (node.contains("rotation")) {
        const double x = node["rotation"][0], y = node["rotation"][1], z = node["rotation"][2], w = node["rotation"][3];
        r = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
             2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
             2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
             0, 0, 0, 1};
    }
    Mat4 s = identity();
    if (node.contains("scale")) {
        for (int k = 0; k < 3; ++k) s[k * 5] = node["scale"][k];
    }
    return multiply(t, multiply(r, s));
}

Vec3 apply(const Mat4& m, const Vec3& p) {
    return {m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12], m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
            m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]};
}

void visitNode(const Gltf& g, int index, const Mat4& parent, GltfModel& m) {
    const json& node = g.doc["nodes"][index];
    const Mat4 world = multiply(parent, nodeMatrix(node));
    if (node.contains("name")) m.nodeNames.insert(node["name"]);
    if (node.contains("mesh")) {
        for (const json& prim : g.doc["meshes"][node["mesh"].get<int>()]["primitives"]) {
            ++m.primitives;
            EXPECT_EQ(prim.value("mode", 4), 4);  // triangles
            const std::vector<double> pos = readAccessor(g, prim["attributes"]["POSITION"], 3);
            const std::vector<double> idx = readAccessor(g, prim["indices"], 1);
            m.soup.vertices += pos.size() / 3;
            for (std::size_t t = 0; t + 2 < idx.size(); t += 3) {
                std::array<Vec3, 3> tri;
                for (int k = 0; k < 3; ++k) {
                    const std::size_t v = static_cast<std::size_t>(idx[t + k]);
                    tri[k] = apply(world, {pos[3 * v], pos[3 * v + 1], pos[3 * v + 2]});
                    m.soup.include(tri[k]);
                }
                m.soup.triangles.push_back(tri);
            }
            if (prim.contains("material")) {
                const json& mat = g.doc["materials"][prim["material"].get<int>()];
                m.colours.insert(colourKey(mat["pbrMetallicRoughness"]["baseColorFactor"]));
            }
        }
    }
    if (node.contains("children")) {
        for (const json& child : node["children"]) visitNode(g, child.get<int>(), world, m);
    }
}

// Walks the default scene from its root nodes, applying the node transforms.
GltfModel decode(const Gltf& g) {
    GltfModel m;
    EXPECT_EQ(g.doc["asset"]["version"], "2.0");
    const json& scene = g.doc["scenes"][g.doc.value("scene", 0)];
    for (const json& root : scene["nodes"]) visitNode(g, root.get<int>(), identity(), m);
    return m;
}

// Node transforms are the identity here (OCCT writes world coordinates for free shapes); check
// it so that the soup above is really in world space.
void expectIdentityNodes(const Gltf& g) {
    for (const json& node : g.doc["nodes"]) {
        EXPECT_FALSE(node.contains("matrix") && node["matrix"] != json::array({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}))
            << node.dump();
        EXPECT_FALSE(node.contains("translation") && node["translation"] != json::array({0, 0, 0})) << node.dump();
    }
}

// sRGB -> linear, the glTF base colour space (IEC 61966-2-1).
double toLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

std::string linearKey(double r, double g, double b) {
    std::ostringstream os;
    os.precision(4);
    os << std::fixed << toLinear(r) << "," << toLinear(g) << "," << toLinear(b);
    return os.str();
}

// --------------------------------------------------------------------- documents

AssemblyDocument box(double a, double b, double c, std::optional<AssemblyColor> color = std::nullopt) {
    AssemblyDocument doc;
    AssemblyDefinition def;
    def.kind = DefinitionKind::Part;
    def.name = "Box";
    def.shape = Shape(BRepPrimAPI_MakeBox(a, b, c).Shape());
    def.color = color;
    doc.definitions.push_back(std::move(def));
    doc.roots = {0};
    return doc;
}

AssemblyDocument cylinder(double r, double h) {
    AssemblyDocument doc;
    AssemblyDefinition def;
    def.kind = DefinitionKind::Part;
    def.name = "Cylinder";
    def.shape = Shape(BRepPrimAPI_MakeCylinder(r, h).Shape());
    doc.definitions.push_back(std::move(def));
    doc.roots = {0};
    return doc;
}

// ------------------------------------------------------------------------ glTF

TEST(KernelGltf, BoxIsExactInMetresAndYUp) {
    const AssemblyDocument doc = box(100.0, 60.0, 20.0);
    for (const bool binary : {true, false}) {
        SCOPED_TRACE(binary ? "glb" : "gltf");
        GltfExportOptions o;
        o.binary = binary;
        o.name = "plate";
        auto out = exportGltf(doc, o);
        ASSERT_TRUE(out.ok()) << out.error().message;
        const Gltf g = binary ? parseGlb(out.value()) : parseGltfEmbedded(out.value());
        expectIdentityNodes(g);
        const GltfModel m = decode(g);
        // 6 faces x 2 triangles, 4 vertices per face (OCCT writes faces separately).
        EXPECT_EQ(m.soup.triangles.size(), 12u);
        EXPECT_EQ(m.soup.vertices, 24u);
        EXPECT_EQ(m.primitives, 6u);
        // Metres, Y-up: x = x, y = z, z = -y of the model in millimetres.
        EXPECT_NEAR(m.soup.min[0], 0.0, 1e-9);
        EXPECT_NEAR(m.soup.max[0], 0.100, 1e-8);
        EXPECT_NEAR(m.soup.min[1], 0.0, 1e-9);
        EXPECT_NEAR(m.soup.max[1], 0.020, 1e-8);
        EXPECT_NEAR(m.soup.min[2], -0.060, 1e-8);
        EXPECT_NEAR(m.soup.max[2], 0.0, 1e-9);
        // Volume 100*60*20 mm^3 = 1.2e-4 m^3; float32 coordinates: 1e-6 relative.
        EXPECT_NEAR(m.soup.volume(), 100.0 * 60.0 * 20.0 * 1e-9, 1e-6 * 100.0 * 60.0 * 20.0 * 1e-9);
        EXPECT_NEAR(m.soup.area(), 2.0 * (100 * 60 + 60 * 20 + 20 * 100) * 1e-6, 1e-6 * 2.0 * 9200 * 1e-6);
    }
}

TEST(KernelGltf, CylinderVolumeAndAreaFollowTheSagBound) {
    const double r = 20.0, h = 50.0;
    const AssemblyDocument doc = cylinder(r, h);
    const double v = kPi * r * r * h * 1e-9;
    const double s = (2.0 * kPi * r * h + 2.0 * kPi * r * r) * 1e-6;
    std::size_t previousTriangles = 0;
    double previousDeficit = 1.0;
    for (const double deflection : {1.0, 0.1, 0.01}) {
        SCOPED_TRACE(deflection);
        GltfExportOptions o;
        o.mesh.linearDeflection = deflection;
        o.mesh.angularDeflection = 0.5;
        auto out = exportGltf(doc, o);
        ASSERT_TRUE(out.ok()) << out.error().message;
        const GltfModel m = decode(parseGlb(out.value()));
        // The mesh is inscribed: smaller than the cylinder, by at most the polygon step
        // theta = min(angular deflection, 2 acos(1 - d/r)): V and S lose (1 - sin(t/2)/(t/2)) < t^2/24 * 4 on the lateral part.
        const double theta = std::min(0.5, 2.0 * std::acos(1.0 - deflection / r));
        const double lossBound = theta * theta / 24.0 * 4.0 + 2e-6;  // generous on the 1/24 coefficient
        EXPECT_LE(m.soup.volume(), v * (1.0 + 1e-6));
        EXPECT_GE(m.soup.volume(), v * (1.0 - lossBound));
        EXPECT_LE(m.soup.area(), s * (1.0 + 1e-6));
        EXPECT_GE(m.soup.area(), s * (1.0 - lossBound));
        // Finer deflection: more triangles, a smaller deficit.
        EXPECT_GT(m.soup.triangles.size(), previousTriangles);
        const double deficit = 1.0 - m.soup.volume() / v;
        EXPECT_LT(deficit, previousDeficit);
        previousTriangles = m.soup.triangles.size();
        previousDeficit = deficit;
        // Bounds: radius 20 mm about the Z axis -> Y-up: x,z in [-0.02, 0.02], y in [0, 0.05].
        EXPECT_NEAR(m.soup.max[1], 0.050, 1e-7);
        EXPECT_NEAR(m.soup.min[1], 0.0, 1e-9);
        EXPECT_NEAR(m.soup.max[0], 0.020, 1e-6);
    }
}

TEST(KernelGltf, ColoursBecomeMaterialsInLinearSpace) {
    // Part colour (0.2, 0.4, 0.6): one material, every primitive uses it.
    const AssemblyDocument doc = box(10.0, 10.0, 10.0, AssemblyColor{0.2, 0.4, 0.6, 1.0});
    auto out = exportGltf(doc);
    ASSERT_TRUE(out.ok()) << out.error().message;
    const GltfModel m = decode(parseGlb(out.value()));
    EXPECT_EQ(m.colours, (std::set<std::string>{linearKey(0.2, 0.4, 0.6)}));

    // Face colours: three faces of a part red, green, blue, the rest the part colour.
    AssemblyDocument faces = box(10.0, 10.0, 10.0, AssemblyColor{0.5, 0.5, 0.5, 1.0});
    faces.definitions[0].faceColors = {{0, {1, 0, 0, 1}}, {1, {0, 1, 0, 1}}, {2, {0, 0, 1, 1}}};
    auto out2 = exportGltf(faces);
    ASSERT_TRUE(out2.ok()) << out2.error().message;
    const GltfModel m2 = decode(parseGlb(out2.value()));
    EXPECT_EQ(m2.colours, (std::set<std::string>{linearKey(1, 0, 0), linearKey(0, 1, 0), linearKey(0, 0, 1), linearKey(0.5, 0.5, 0.5)}));
    EXPECT_EQ(m2.primitives, 6u);
}

TEST(KernelGltf, AssemblyPlacesPartsInWorldSpaceWithTheirColours) {
    // Two 10 mm cubes, red at the origin and blue moved by (30, 0, 0): total volume 2000 mm^3,
    // bounding box x in [0, 40] mm, and one node name per placed part.
    AssemblyDocument doc;
    AssemblyDefinition cube;
    cube.kind = DefinitionKind::Part;
    cube.name = "Cube";
    cube.shape = Shape(BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape());
    doc.definitions.push_back(cube);
    AssemblyDefinition top;
    top.kind = DefinitionKind::Assembly;
    top.name = "Pair";
    AssemblyComponent a;
    a.name = "Left";
    a.definition = 0;
    a.color = AssemblyColor{1, 0, 0, 1};
    AssemblyComponent b;
    b.name = "Right";
    b.definition = 0;
    gp_Trsf t;
    t.SetTranslation(gp_Vec(30, 0, 0));
    b.location = TopLoc_Location(t);
    b.color = AssemblyColor{0, 0, 1, 1};
    top.components = {a, b};
    doc.definitions.push_back(top);
    doc.roots = {1};
    auto out = exportGltf(doc);
    ASSERT_TRUE(out.ok()) << out.error().message;
    const Gltf g = parseGlb(out.value());
    const GltfModel m = decode(g);
    EXPECT_NEAR(m.soup.volume(), 2000.0 * 1e-9, 1e-6 * 2000.0 * 1e-9);
    EXPECT_NEAR(m.soup.min[0], 0.0, 1e-9);
    EXPECT_NEAR(m.soup.max[0], 0.040, 1e-8);
    EXPECT_EQ(m.colours, (std::set<std::string>{linearKey(1, 0, 0), linearKey(0, 0, 1)}));
    EXPECT_EQ(m.nodeNames.count("Pair/Left"), 1u) << g.doc["nodes"].dump();
    EXPECT_EQ(m.nodeNames.count("Pair/Right"), 1u) << g.doc["nodes"].dump();
}

TEST(KernelGltf, Errors) {
    GltfExportOptions bad;
    bad.mesh.linearDeflection = 0.0;
    EXPECT_EQ(exportGltf(box(1, 1, 1), bad).error().code, ErrorCode::InvalidInput);
    bad.mesh.linearDeflection = std::nan("");
    EXPECT_EQ(exportGltf(box(1, 1, 1), bad).error().code, ErrorCode::InvalidInput);
    AssemblyDocument empty;
    EXPECT_EQ(exportGltf(empty).error().code, ErrorCode::InvalidInput);
}

// ------------------------------------------------------------------------- OBJ

struct ObjModel {
    Soup soup;
    std::size_t vertexRecords = 0, faceRecords = 0, normals = 0;
    std::string mtllib;
    std::map<std::string, std::vector<double>> materials;  // name -> Kd
    std::set<std::string> used;                            // usemtl names
};

ObjModel decodeObj(const ObjExport& e) {
    ObjModel m;
    std::vector<Vec3> v;
    std::istringstream in(e.obj);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "v") {
            Vec3 p;
            ls >> p[0] >> p[1] >> p[2];
            v.push_back(p);
            ++m.vertexRecords;
        } else if (tag == "vn") {
            ++m.normals;
        } else if (tag == "mtllib") {
            ls >> m.mtllib;
        } else if (tag == "usemtl") {
            std::string name;
            ls >> name;
            m.used.insert(name);
        } else if (tag == "f") {
            ++m.faceRecords;
            std::vector<std::size_t> idx;
            std::string item;
            while (ls >> item) idx.push_back(static_cast<std::size_t>(std::stoul(item.substr(0, item.find('/')))) - 1);
            for (std::size_t k = 1; k + 1 < idx.size(); ++k) {
                std::array<Vec3, 3> tri{v.at(idx[0]), v.at(idx[k]), v.at(idx[k + 1])};
                for (const Vec3& p : tri) m.soup.include(p);
                m.soup.triangles.push_back(tri);
            }
        }
    }
    m.soup.vertices = m.vertexRecords;
    std::istringstream mtl(e.mtl);
    std::string current;
    while (std::getline(mtl, line)) {
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "newmtl") ls >> current;
        if (tag == "Kd") {
            std::vector<double> kd(3);
            ls >> kd[0] >> kd[1] >> kd[2];
            m.materials[current] = kd;
        }
    }
    return m;
}

TEST(KernelObj, BoxInMillimetresZUp) {
    auto out = exportObj(box(100.0, 60.0, 20.0));
    ASSERT_TRUE(out.ok()) << out.error().message;
    const ObjModel m = decodeObj(out.value());
    EXPECT_EQ(m.faceRecords, 12u);
    EXPECT_EQ(m.vertexRecords, 24u);
    EXPECT_EQ(m.normals, 24u);
    EXPECT_NEAR(m.soup.volume(), 120000.0, 1e-6 * 120000.0);
    EXPECT_NEAR(m.soup.area(), 2.0 * (100 * 60 + 60 * 20 + 20 * 100), 1e-6 * 18400.0);
    for (int k = 0; k < 3; ++k) EXPECT_NEAR(m.soup.min[k], 0.0, 1e-5);
    EXPECT_NEAR(m.soup.max[0], 100.0, 1e-5);
    EXPECT_NEAR(m.soup.max[1], 60.0, 1e-5);
    EXPECT_NEAR(m.soup.max[2], 20.0, 1e-5);
    // No colour in the document: no material library and no material references.
    EXPECT_TRUE(out.value().mtl.empty());
    EXPECT_TRUE(m.mtllib.empty());
    EXPECT_TRUE(m.used.empty());
}

TEST(KernelObj, YUpRotatesTheModel) {
    ObjExportOptions o;
    o.yUp = true;
    auto out = exportObj(box(100.0, 60.0, 20.0), o);
    ASSERT_TRUE(out.ok()) << out.error().message;
    const ObjModel m = decodeObj(out.value());
    // x = x, y = z, z = -y.
    EXPECT_NEAR(m.soup.max[0], 100.0, 1e-5);
    EXPECT_NEAR(m.soup.max[1], 20.0, 1e-5);
    EXPECT_NEAR(m.soup.min[2], -60.0, 1e-5);
    EXPECT_NEAR(m.soup.volume(), 120000.0, 1e-6 * 120000.0);  // a rotation keeps the orientation
}

TEST(KernelObj, ColoursGoToTheMaterialLibrary) {
    AssemblyDocument doc = box(10.0, 10.0, 10.0, AssemblyColor{0.5, 0.5, 0.5, 1.0});
    doc.definitions[0].faceColors = {{0, {1, 0, 0, 1}}, {1, {0, 1, 0, 1}}};
    ObjExportOptions o;
    o.name = "cube";
    auto out = exportObj(doc, o);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value().mtlFileName, "cube.mtl");
    const ObjModel m = decodeObj(out.value());
    EXPECT_EQ(m.mtllib, "cube.mtl");
    EXPECT_EQ(m.materials.size(), 3u);
    EXPECT_EQ(m.used.size(), 3u);
    std::set<std::string> kd;
    for (const auto& [name, v] : m.materials) {
        EXPECT_EQ(m.used.count(name), 1u) << name;
        std::ostringstream os;
        os.precision(3);
        os << std::fixed << v[0] << "," << v[1] << "," << v[2];
        kd.insert(os.str());
    }
    // Kd of the MTL is the sRGB colour as given.
    EXPECT_EQ(kd, (std::set<std::string>{"1.000,0.000,0.000", "0.000,1.000,0.000", "0.500,0.500,0.500"}));
    EXPECT_NEAR(m.soup.volume(), 1000.0, 1e-3);
}

TEST(KernelObj, CylinderBound) {
    const double r = 20.0, h = 50.0;
    ObjExportOptions o;
    o.mesh.linearDeflection = 0.05;
    o.mesh.angularDeflection = 0.3;
    auto out = exportObj(cylinder(r, h), o);
    ASSERT_TRUE(out.ok()) << out.error().message;
    const ObjModel m = decodeObj(out.value());
    const double v = kPi * r * r * h;
    const double theta = std::min(0.3, 2.0 * std::acos(1.0 - 0.05 / r));
    const double lossBound = theta * theta / 24.0 * 4.0 + 2e-6;
    EXPECT_LE(m.soup.volume(), v * (1.0 + 1e-6));
    EXPECT_GE(m.soup.volume(), v * (1.0 - lossBound));
}

}  // namespace
