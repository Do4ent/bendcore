// Layers with visibility/print/line weight and blocks with inserts (docs/drawing/EXPORT.md, "Слои и
// блоки"): model validation, DXF structure (BLOCK_RECORD, BLOCKS, INSERT, ATTRIB, layer flags),
// expansion of inserts in PDF and SVG against closed-form coordinates and against ezdxf
// (INSERT.virtual_entities(), BENDCORE_PYTHON_EZDXF = a python with ezdxf, MIT).

#include "test_support.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <numbers>
#include <regex>
#include <set>
#include <sstream>

using namespace dv2test;

namespace {

constexpr double kPt = 72.0 / 25.4;

Drawing a4() { return Drawing::create(gostSheet(GostFormat::A4).value()).value(); }

// Arrow: three segments (shaft and two barbs) on layer "0".
BlockDef arrowBlock(const std::string& name = "ARROW") {
    BlockDef b;
    b.name = name;
    const std::vector<std::pair<Point2, Point2>> segs = {{{0, 0}, {10, 0}}, {{10, 0}, {7, 2}}, {{10, 0}, {7, -2}}};
    for (const auto& s : segs) b.entities.push_back({LineSeg{s.first, s.second}, "0", LineType::SolidThick});
    return b;
}

// p' = t + R(deg) * diag(sx, sy) * p, written out component by component.
Point2 placed(Point2 p, Point2 t, double deg, double sx, double sy) {
    const double r = deg * std::numbers::pi / 180.0;
    return {t.x + std::cos(r) * sx * p.x - std::sin(r) * sy * p.y, t.y + std::sin(r) * sx * p.x + std::cos(r) * sy * p.y};
}

const char* ezdxfPython() {
    const char* py = std::getenv("BENDCORE_PYTHON_EZDXF");
    return py && *py ? py : nullptr;
}

std::vector<double> numbersIn(const std::string& s) {
    std::vector<double> out;
    const std::regex num(R"re(-?[0-9]+(?:\.[0-9]+)?(?:e-?[0-9]+)?)re");
    for (auto it = std::sregex_iterator(s.begin(), s.end(), num); it != std::sregex_iterator(); ++it) out.push_back(std::stod(it->str()));
    return out;
}

// Content stream of the first page of a PDF.
std::string pdfContent(const std::string& bytes) {
    const PdfFile f = parsePdf(bytes);
    for (const auto& o : f.objects) {
        if (o.stream.find(" m ") != std::string::npos || o.stream.find("0 G 0 g") != std::string::npos) return o.stream;
    }
    return {};
}

// A drawing with an arrow block inserted with rotation 30 degrees and scale 2 at (50, 40).
Drawing arrowDrawing() {
    auto d = a4();
    d.addBlock(arrowBlock()).value();
    d.addInsert(Insert{"ARROW", {50, 40}, 30, 2, 2}).value();
    return d;
}

const DxfObject* findObject(const std::vector<DxfObject>& list, const std::string& type, int code, const std::string& value) {
    for (const auto& o : list) {
        if (o.type == type && o.first(code) && *o.first(code) == value) return &o;
    }
    return nullptr;
}

}  // namespace

// ---- model ----

TEST(DrawingV2Layers, DefaultsReproduceThePreviousLayer) {
    const Layer l{"AXES", 4};
    EXPECT_TRUE(l.visible);
    EXPECT_TRUE(l.printable);
    EXPECT_FALSE(l.lineWeight.has_value());
    EXPECT_TRUE(l.title.empty());
    auto d = a4();
    ASSERT_TRUE(d.addLayer(l));
    EXPECT_TRUE(d.findLayer("0")->visible);
}

TEST(DrawingV2Layers, PropertyValidationAndSetLayer) {
    auto d = a4();
    Layer l{"AXES", 4};
    l.lineWeight = -0.1;
    EXPECT_FALSE(d.addLayer(l));
    l.lineWeight = 2.5;
    EXPECT_FALSE(d.addLayer(l));
    l.lineWeight = 0.35;
    l.title = "Оси\nсимметрии";
    EXPECT_FALSE(d.addLayer(l));
    l.title = "Оси симметрии";
    ASSERT_TRUE(d.addLayer(l));
    Layer m = *d.findLayer("AXES");
    m.visible = false;
    m.printable = false;
    ASSERT_TRUE(d.setLayer(m));
    EXPECT_FALSE(d.findLayer("AXES")->visible);
    EXPECT_FALSE(d.findLayer("AXES")->printable);
    EXPECT_EQ(d.findLayer("AXES")->title, "Оси симметрии");
    m.name = "NOPE";
    EXPECT_FALSE(d.setLayer(m));
}

TEST(DrawingV2Blocks, BlockValidation) {
    auto d = a4();
    ASSERT_TRUE(d.addLayer({"AUX", 3}));
    EXPECT_TRUE(d.addBlock(arrowBlock("ARROW")));
    EXPECT_FALSE(d.addBlock(arrowBlock("arrow"))) << "block names are unique without case";
    EXPECT_FALSE(d.addBlock(arrowBlock("A B"))) << "space in the name";
    EXPECT_FALSE(d.addBlock(arrowBlock("*Model_Space")));
    EXPECT_FALSE(d.addBlock(arrowBlock("СТРЕЛКА"))) << "names are ASCII";
    EXPECT_FALSE(d.addBlock(BlockDef{"EMPTY", {}, {}}));
    BlockDef badLayer = arrowBlock("BADLAYER");
    badLayer.entities[0].layer = "NOPE";
    EXPECT_FALSE(d.addBlock(badLayer));
    BlockDef badGeometry = arrowBlock("BADGEOM");
    badGeometry.entities.push_back({Circle{{0, 0}, 0}, "0", LineType::SolidThick});
    EXPECT_FALSE(d.addBlock(badGeometry));
    EXPECT_EQ(d.blocks().size(), 1u);
    EXPECT_NE(d.findBlock("ARROW"), nullptr);
    EXPECT_EQ(d.findBlock("arrow"), nullptr);
}

TEST(DrawingV2Blocks, RecursiveAndForwardInsertsAreRejected) {
    auto d = a4();
    // A block inserting itself: it is not known yet while it is being added.
    BlockDef self = arrowBlock("SELF");
    self.inserts.push_back(Insert{"SELF", {1, 1}});
    EXPECT_FALSE(d.addBlock(self));
    // Forward reference.
    BlockDef outer = arrowBlock("OUTER");
    outer.inserts.push_back(Insert{"INNER", {1, 1}});
    EXPECT_FALSE(d.addBlock(outer));
    ASSERT_TRUE(d.addBlock(arrowBlock("INNER")));
    EXPECT_TRUE(d.addBlock(outer)) << "a block of an earlier block";
    // A nested insert has no attributes.
    BlockDef withAttr = arrowBlock("WITHATTR");
    Insert in{"INNER", {0, 0}};
    in.attributes.push_back({"T", "x", {0, 0}, 3.5, 0});
    withAttr.inserts.push_back(in);
    EXPECT_FALSE(d.addBlock(withAttr));
}

TEST(DrawingV2Blocks, InsertValidation) {
    auto d = a4();
    ASSERT_TRUE(d.addBlock(arrowBlock("ARROW")));
    BlockDef curved;
    curved.name = "CURVED";
    curved.entities.push_back({Arc{{0, 0}, 5, 0, 90}, "0", LineType::SolidThick});
    ASSERT_TRUE(d.addBlock(curved));
    BlockDef texty;
    texty.name = "TEXTY";
    texty.entities.push_back({Text{{0, 0}, "A", 3.5}, "0", LineType::SolidThin});
    ASSERT_TRUE(d.addBlock(texty));

    EXPECT_TRUE(d.addInsert(Insert{"ARROW", {10, 10}, 30, 2, 2}));
    EXPECT_FALSE(d.addInsert(Insert{"NOPE", {10, 10}}));
    EXPECT_FALSE(d.addInsert(Insert{"ARROW", {10, 10}, 0, 0, 1})) << "zero scale";
    EXPECT_FALSE(d.addInsert(Insert{"ARROW", {10, 10}, 0, 1, 0}));
    EXPECT_FALSE(d.addInsert(Insert{"ARROW", {NAN, 10}}));
    EXPECT_FALSE(d.addInsert(Insert{"ARROW", {10, 10}, 0, INFINITY, 1}));
    Insert badLayer{"ARROW", {10, 10}};
    badLayer.layer = "NOPE";
    EXPECT_FALSE(d.addInsert(badLayer));
    // Lines survive any scale and mirror; arcs and text only a uniform scale, text no mirror.
    EXPECT_TRUE(d.addInsert(Insert{"ARROW", {10, 10}, 0, 3, -1}));
    EXPECT_FALSE(d.addInsert(Insert{"CURVED", {10, 10}, 0, 3, 1}));
    EXPECT_TRUE(d.addInsert(Insert{"CURVED", {10, 10}, 0, -2, 2})) << "uniform mirror of an arc";
    EXPECT_TRUE(d.addInsert(Insert{"TEXTY", {10, 10}, 0, 2, 2}));
    EXPECT_FALSE(d.addInsert(Insert{"TEXTY", {10, 10}, 0, -2, 2})) << "mirrored text";
    EXPECT_TRUE(d.addInsert(Insert{"TEXTY", {10, 10}, 0, -2, -2})) << "rotation by 180 degrees";
    // Attributes.
    Insert a{"ARROW", {10, 10}};
    a.attributes = {{"POS", "1", {20, 20}, 3.5, 0}, {"POS", "2", {20, 30}, 3.5, 0}};
    EXPECT_FALSE(d.addInsert(a)) << "repeated tag";
    a.attributes = {{"P S", "1", {20, 20}, 3.5, 0}};
    EXPECT_FALSE(d.addInsert(a)) << "bad tag";
    a.attributes = {{"POS", "1", {20, 20}, 4.0, 0}};
    EXPECT_FALSE(d.addInsert(a)) << "height outside GOST 2.304";
    a.attributes = {{"POS", "bad\nvalue", {20, 20}, 3.5, 0}};
    EXPECT_FALSE(d.addInsert(a)) << "control character";
    a.attributes = {{"POS", "1", {20, 20}, 3.5, 0}, {"NAME", "Кронштейн", {20, 30}, 5.0, 90}};
    EXPECT_TRUE(d.addInsert(a));
}

// ---- DXF ----

TEST(DrawingV2BlocksDxf, BlockStructureAndInsert) {
    const Drawing d = arrowDrawing();
    auto r = writeDxf(d);
    ASSERT_TRUE(r) << r.error().message;
    saveToFile(outPath("block_arrow.dxf"), r.value()).value();
    const DxfFile f = parseDxf(r.value());

    // BLOCK_RECORD: the two spaces and ARROW.
    const auto* tables = f.section("TABLES");
    ASSERT_NE(tables, nullptr);
    std::size_t blockRecords = 0;
    unsigned arrowRecord = 0;
    for (const auto& o : *tables) {
        if (o.type == "BLOCK_RECORD") {
            ++blockRecords;
            if (o.first(2) && *o.first(2) == "ARROW") arrowRecord = unsigned(std::stoul(*o.first(5), nullptr, 16));
        }
        if (o.type == "TABLE" && o.first(2) && *o.first(2) == "BLOCK_RECORD") EXPECT_EQ(*o.first(70), "3");
    }
    EXPECT_EQ(blockRecords, 3u);
    ASSERT_NE(arrowRecord, 0u);

    // BLOCKS: BLOCK ARROW, three LINE owned by its record, ENDBLK.
    const auto* blocks = f.section("BLOCKS");
    ASSERT_NE(blocks, nullptr);
    std::size_t begin = blocks->size();
    for (std::size_t i = 0; i < blocks->size(); ++i) {
        if ((*blocks)[i].type == "BLOCK" && (*blocks)[i].first(2) && *(*blocks)[i].first(2) == "ARROW") begin = i;
    }
    ASSERT_LT(begin + 4, blocks->size());
    const std::vector<std::pair<Point2, Point2>> expected = {{{0, 0}, {10, 0}}, {{10, 0}, {7, 2}}, {{10, 0}, {7, -2}}};
    for (std::size_t k = 0; k < 3; ++k) {
        const DxfObject& l = (*blocks)[begin + 1 + k];
        ASSERT_EQ(l.type, "LINE");
        EXPECT_EQ(unsigned(std::stoul(*l.first(330), nullptr, 16)), arrowRecord);
        EXPECT_NEAR(l.real(10), expected[k].first.x, 1e-9);
        EXPECT_NEAR(l.real(20), expected[k].first.y, 1e-9);
        EXPECT_NEAR(l.real(11), expected[k].second.x, 1e-9);
        EXPECT_NEAR(l.real(21), expected[k].second.y, 1e-9);
    }
    EXPECT_EQ((*blocks)[begin + 4].type, "ENDBLK");

    // ENTITIES: INSERT with the transformation.
    const auto* entities = f.section("ENTITIES");
    ASSERT_NE(entities, nullptr);
    const DxfObject* ins = findObject(*entities, "INSERT", 2, "ARROW");
    ASSERT_NE(ins, nullptr);
    EXPECT_NEAR(ins->real(10), 50.0, 1e-9);
    EXPECT_NEAR(ins->real(20), 40.0, 1e-9);
    EXPECT_NEAR(ins->real(41), 2.0, 1e-9);
    EXPECT_NEAR(ins->real(42), 2.0, 1e-9);
    EXPECT_NEAR(ins->real(50), 30.0, 1e-9);
    EXPECT_FALSE(ins->first(66)) << "no attributes";

    // Handles are unique.
    std::set<std::string> handles;
    for (const char* name : {"TABLES", "BLOCKS", "ENTITIES", "OBJECTS"}) {
        for (const auto& o : *f.section(name)) {
            if (o.type == "TABLE" || !o.first(5)) continue;
            EXPECT_TRUE(handles.insert(*o.first(5)).second) << o.type << " " << *o.first(5);
        }
    }
}

TEST(DrawingV2BlocksDxf, AttributesNestedInsertsAndSeqend) {
    auto d = a4();
    ASSERT_TRUE(d.addBlock(arrowBlock("ARROW")));
    BlockDef pair = arrowBlock("PAIR");
    Insert second{"ARROW", {0, 5}, 0, 1, -1};
    pair.inserts.push_back(second);
    ASSERT_TRUE(d.addBlock(pair));
    Insert in{"PAIR", {100, 100}, 90, 1, 1};
    in.attributes = {{"POS", "7", {110, 112}, 3.5, 0}, {"NAME", "Кронштейн", {110, 120}, 5.0, 0}};
    ASSERT_TRUE(d.addInsert(in));
    auto r = writeDxf(d);
    ASSERT_TRUE(r) << r.error().message;
    const DxfFile f = parseDxf(r.value());
    const auto* blocks = f.section("BLOCKS");
    // The nested INSERT lives inside the BLOCK PAIR.
    bool nested = false;
    for (const auto& o : *blocks) nested = nested || (o.type == "INSERT" && o.first(2) && *o.first(2) == "ARROW");
    EXPECT_TRUE(nested);
    const auto* entities = f.section("ENTITIES");
    std::vector<std::string> seq;
    for (const auto& o : *entities) seq.push_back(o.type);
    ASSERT_EQ(seq, (std::vector<std::string>{"INSERT", "ATTRIB", "ATTRIB", "SEQEND"}));
    const DxfObject& ins = (*entities)[0];
    EXPECT_EQ(*ins.first(66), "1");
    EXPECT_EQ((*entities)[1].first(2).value(), "POS");
    EXPECT_EQ((*entities)[1].first(1).value(), "7");
    EXPECT_NEAR((*entities)[1].real(10), 110.0, 1e-9);
    EXPECT_EQ((*entities)[2].first(2).value(), "NAME");
    EXPECT_EQ(decodeDxfUnicode((*entities)[2].first(1).value()), "Кронштейн");
    EXPECT_NEAR((*entities)[2].real(40), 5.0, 1e-9);
}

TEST(DrawingV2LayersDxf, FlagsColorPrintAndLineWeight) {
    auto d = a4();
    Layer off{"HIDDEN", 5};
    off.visible = false;
    Layer noPrint{"CONSTR", 3};
    noPrint.printable = false;
    Layer weight{"HEAVY", 1};
    weight.lineWeight = 0.7;
    ASSERT_TRUE(d.addLayer(off));
    ASSERT_TRUE(d.addLayer(noPrint));
    ASSERT_TRUE(d.addLayer(weight));
    auto r = writeDxf(d);
    ASSERT_TRUE(r) << r.error().message;
    const DxfFile f = parseDxf(r.value());
    const auto* tables = f.section("TABLES");
    auto layerRecord = [&](const std::string& name) { return findObject(*tables, "LAYER", 2, name); };
    const DxfObject* zero = layerRecord("0");
    ASSERT_NE(zero, nullptr);
    // The default layer: exactly the previous record.
    EXPECT_EQ(*zero->first(70), "0");
    EXPECT_EQ(*zero->first(62), "7");
    EXPECT_EQ(*zero->first(370), "-3");
    EXPECT_FALSE(zero->first(290));
    const DxfObject* h = layerRecord("HIDDEN");
    ASSERT_NE(h, nullptr);
    EXPECT_EQ(*h->first(70), "1") << "frozen";
    EXPECT_EQ(*h->first(62), "-5") << "negative colour: the layer is off";
    const DxfObject* c = layerRecord("CONSTR");
    EXPECT_EQ(*c->first(290), "0");
    EXPECT_EQ(*c->first(70), "0");
    const DxfObject* w = layerRecord("HEAVY");
    EXPECT_EQ(*w->first(370), "70");
    EXPECT_FALSE(w->first(290));
}

TEST(DrawingV2BlocksDxf, EzdxfAuditAndInsertTransformation) {
    const char* py = ezdxfPython();
    ASSERT_NE(py, nullptr) << "set BENDCORE_PYTHON_EZDXF to a python with ezdxf installed (the test is not skipped)";
    auto d = arrowDrawing();
    Layer off{"HIDDEN", 5};
    off.visible = false;
    ASSERT_TRUE(d.addLayer(off));
    ASSERT_TRUE(d.add({LineSeg{{10, 10}, {40, 10}}, "HIDDEN", LineType::SolidThick}));
    BlockDef pair = arrowBlock("PAIR");
    pair.inserts.push_back(Insert{"ARROW", {0, 5}, 0, 1, -1});
    ASSERT_TRUE(d.addBlock(pair));
    Insert in{"PAIR", {100, 100}, 90, 1, 1};
    in.attributes = {{"POS", "7", {110, 112}, 3.5, 0}};
    ASSERT_TRUE(d.addInsert(in));
    BlockDef arcs;
    arcs.name = "ARCS";
    arcs.entities.push_back({Arc{{5, 0}, 3, 20, 100}, "0", LineType::SolidThick});
    arcs.entities.push_back({Circle{{0, 5}, 2}, "0", LineType::SolidThick});
    ASSERT_TRUE(d.addBlock(arcs));
    ASSERT_TRUE(d.addInsert(Insert{"ARCS", {30, 20}, 15, -1.5, 1.5}));
    auto dxf = writeDxf(d);
    ASSERT_TRUE(dxf) << dxf.error().message;
    saveToFile(outPath("block_audit.dxf"), dxf.value()).value();

    const std::string script =
        "import sys, ezdxf\n"
        "doc = ezdxf.readfile(sys.argv[1])\n"
        "a = doc.audit()\n"
        "print('errors', len(a.errors), 'blocks', len(doc.blocks) - 2, 'frozen', int(doc.layers.get('HIDDEN').is_frozen()))\n"
        "def walk(ins):\n"
        "    for v in ins.virtual_entities():\n"
        "        t = v.dxftype()\n"
        "        if t == 'INSERT':\n"
        "            walk(v)\n"
        "        elif t == 'LINE':\n"
        "            print('L', repr(v.dxf.start.x), repr(v.dxf.start.y), repr(v.dxf.end.x), repr(v.dxf.end.y))\n"
        "        elif t == 'ARC':\n"
        "            s, e, c = v.start_point, v.end_point, v.ocs().to_wcs(v.dxf.center)\n"
        "            print('A', repr(c.x), repr(c.y), repr(v.dxf.radius), repr(s.x), repr(s.y), repr(e.x), repr(e.y))\n"
        "        elif t == 'CIRCLE':\n"
        "            c = v.ocs().to_wcs(v.dxf.center)\n"
        "            print('C', repr(c.x), repr(c.y), repr(v.dxf.radius))\n"
        "for ins in doc.modelspace().query('INSERT'):\n"
        "    print('insert', ins.dxf.name, len(list(ins.attribs)))\n"
        "    walk(ins)\n";
    saveToFile(outPath("block_audit.py"), script).value();
    int code = 0;
    const std::string out = runCommand(std::string(py) + " " + outPath("block_audit.py") + " " + outPath("block_audit.dxf"), &code);
    ASSERT_EQ(code, 0) << out;

    std::istringstream in2(out);
    std::string line;
    ASSERT_TRUE(std::getline(in2, line));
    EXPECT_EQ(line, "errors 0 blocks 3 frozen 1");
    std::vector<std::vector<double>> lines, arcsOut, circles;
    std::vector<std::string> inserts;
    while (std::getline(in2, line)) {
        if (line.rfind("insert", 0) == 0) inserts.push_back(line);
        else if (line.rfind("L ", 0) == 0) lines.push_back(numbersIn(line.substr(2)));
        else if (line.rfind("A ", 0) == 0) arcsOut.push_back(numbersIn(line.substr(2)));
        else if (line.rfind("C ", 0) == 0) circles.push_back(numbersIn(line.substr(2)));
    }
    EXPECT_EQ(inserts, (std::vector<std::string>{"insert ARROW 0", "insert PAIR 1", "insert ARCS 0"}));
    // 3 lines of the first insert, 6 of PAIR (its own three and the nested mirrored three).
    ASSERT_EQ(lines.size(), 3u + 6u);
    const std::vector<std::pair<Point2, Point2>> seg = {{{0, 0}, {10, 0}}, {{10, 0}, {7, 2}}, {{10, 0}, {7, -2}}};
    for (std::size_t k = 0; k < 3; ++k) {
        const Point2 a = placed(seg[k].first, {50, 40}, 30, 2, 2), b = placed(seg[k].second, {50, 40}, 30, 2, 2);
        EXPECT_NEAR(lines[k][0], a.x, 1e-6);
        EXPECT_NEAR(lines[k][1], a.y, 1e-6);
        EXPECT_NEAR(lines[k][2], b.x, 1e-6);
        EXPECT_NEAR(lines[k][3], b.y, 1e-6);
    }
    // The tip of the arrow (10, 0): (50 + 20 cos 30, 40 + 20 sin 30).
    EXPECT_NEAR(lines[0][2], 50.0 + 20.0 * std::sqrt(3.0) / 2.0, 1e-6);
    EXPECT_NEAR(lines[0][3], 50.0, 1e-6);
    // PAIR: own lines, then the nested ARROW mirrored in Y and moved to (0, 5), rotated by 90 degrees.
    for (std::size_t k = 0; k < 3; ++k) {
        const Point2 a = placed(seg[k].first, {100, 100}, 90, 1, 1);
        EXPECT_NEAR(lines[3 + k][0], a.x, 1e-6);
        EXPECT_NEAR(lines[3 + k][1], a.y, 1e-6);
        const Point2 inner = placed(seg[k].first, {0, 5}, 0, 1, -1);
        const Point2 outer = placed(inner, {100, 100}, 90, 1, 1);
        EXPECT_NEAR(lines[6 + k][0], outer.x, 1e-6);
        EXPECT_NEAR(lines[6 + k][1], outer.y, 1e-6);
    }
    // ARCS: the circle and the arc, uniform scale 1.5 mirrored in X, rotated by 15 degrees.
    ASSERT_EQ(circles.size(), 1u);
    const Point2 cc = placed({0, 5}, {30, 20}, 15, -1.5, 1.5);
    EXPECT_NEAR(circles[0][0], cc.x, 1e-6);
    EXPECT_NEAR(circles[0][1], cc.y, 1e-6);
    EXPECT_NEAR(circles[0][2], 3.0, 1e-6);
    ASSERT_EQ(arcsOut.size(), 1u);
    const Point2 ac = placed({5, 0}, {30, 20}, 15, -1.5, 1.5);
    EXPECT_NEAR(arcsOut[0][0], ac.x, 1e-6);
    EXPECT_NEAR(arcsOut[0][1], ac.y, 1e-6);
    EXPECT_NEAR(arcsOut[0][2], 4.5, 1e-6);
    // The ends of the arc (20 and 100 degrees), in any order.
    auto endPoint = [&](double deg) {
        return placed({5 + 3 * std::cos(deg * std::numbers::pi / 180.0), 3 * std::sin(deg * std::numbers::pi / 180.0)}, {30, 20}, 15, -1.5, 1.5);
    };
    const Point2 e0 = endPoint(20), e1 = endPoint(100);
    const bool direct = std::hypot(arcsOut[0][3] - e0.x, arcsOut[0][4] - e0.y) < 1e-6;
    const Point2 first = direct ? e0 : e1, second = direct ? e1 : e0;
    EXPECT_NEAR(arcsOut[0][3], first.x, 1e-6);
    EXPECT_NEAR(arcsOut[0][4], first.y, 1e-6);
    EXPECT_NEAR(arcsOut[0][5], second.x, 1e-6);
    EXPECT_NEAR(arcsOut[0][6], second.y, 1e-6);
}

// ---- PDF ----

TEST(DrawingV2BlocksPdf, InsertExpandedAtClosedFormCoordinates) {
    const Drawing d = arrowDrawing();
    auto r = writePdf(d);
    ASSERT_TRUE(r) << r.error().message;
    saveToFile(outPath("block_arrow.pdf"), r.value()).value();
    const std::string cs = pdfContent(r.value());
    // Shaft (0,0)-(10,0): (50, 40) -> (50 + 20 cos 30, 40 + 20 sin 30) = (67.3205, 50).
    const double tipX = 50.0 + 20.0 * std::sqrt(3.0) / 2.0;
    std::vector<std::vector<double>> segs;
    std::istringstream in(cs);
    std::string tok;
    std::vector<std::string> window;
    while (in >> tok) {
        window.push_back(tok);
        const std::size_t n = window.size();
        if (n >= 7 && window[n - 1] == "S" && window[n - 2] == "l" && window[n - 5] == "m") {
            segs.push_back({std::stod(window[n - 7]), std::stod(window[n - 6]), std::stod(window[n - 4]), std::stod(window[n - 3])});
        }
    }
    ASSERT_EQ(segs.size(), 3u);
    EXPECT_NEAR(segs[0][0], 50.0 * kPt, 1e-3);
    EXPECT_NEAR(segs[0][1], 40.0 * kPt, 1e-3);
    EXPECT_NEAR(segs[0][2], tipX * kPt, 1e-3);
    EXPECT_NEAR(segs[0][3], 50.0 * kPt, 1e-3);
    const Point2 barb = placed({7, 2}, {50, 40}, 30, 2, 2);
    EXPECT_NEAR(segs[1][2], barb.x * kPt, 1e-3);
    EXPECT_NEAR(segs[1][3], barb.y * kPt, 1e-3);
}

TEST(DrawingV2LayersPdf, HiddenAndUnprintedLayersAreNotDrawn) {
    auto base = a4();
    ASSERT_TRUE(base.add({LineSeg{{10, 10}, {60, 10}}, "0", LineType::SolidThick}));
    const std::string plain = writePdf(base).value();

    for (int variant = 0; variant < 2; ++variant) {
        auto d = a4();
        Layer l{"AUX", 3};
        l.visible = variant != 0;
        l.printable = variant != 1;
        ASSERT_TRUE(d.addLayer(l));
        ASSERT_TRUE(d.add({LineSeg{{10, 10}, {60, 10}}, "0", LineType::SolidThick}));
        ASSERT_TRUE(d.add({LineSeg{{10, 20}, {60, 20}}, "AUX", LineType::SolidThick}));
        ASSERT_TRUE(d.add({Text{{10, 30}, "Скрыто", 3.5}, "AUX", LineType::SolidThin}));
        // Text only on a hidden layer needs no font.
        auto r = writePdf(d);
        ASSERT_TRUE(r) << variant << ": " << r.error().message;
        EXPECT_EQ(pdfContent(r.value()), pdfContent(plain)) << "variant " << variant;
    }
    // A visible printable layer draws.
    auto d = a4();
    ASSERT_TRUE(d.addLayer({"AUX", 3}));
    ASSERT_TRUE(d.add({LineSeg{{10, 20}, {60, 20}}, "AUX", LineType::SolidThick}));
    EXPECT_NE(pdfContent(writePdf(d).value()).find("28.3465 56.6929 m"), std::string::npos);
}

TEST(DrawingV2BlocksPdf, InsertOnHiddenLayerAndStrokeTextInBlock) {
    auto d = arrowDrawing();
    Layer off{"HIDDEN", 5};
    off.visible = false;
    ASSERT_TRUE(d.addLayer(off));
    Insert hidden{"ARROW", {120, 100}};
    hidden.layer = "HIDDEN";
    ASSERT_TRUE(d.addInsert(hidden));
    EXPECT_EQ(pdfContent(writePdf(d).value()), pdfContent(writePdf(arrowDrawing()).value())) << "an insert on a hidden layer is not drawn";

    // Stroke font (GOST 2.304) text inside a block, scaled by 2: no TrueType font required.
    auto g = a4();
    g.setTextFont(TextFont::Gost2304);
    BlockDef b;
    b.name = "LABEL";
    b.entities.push_back({Text{{1, 1}, "A1", 3.5}, "0", LineType::SolidThin});
    ASSERT_TRUE(g.addBlock(b));
    ASSERT_TRUE(g.addInsert(Insert{"LABEL", {20, 20}, 0, 2, 2}));
    auto r = writePdf(g);
    ASSERT_TRUE(r) << r.error().message;
    // The line width of the strokes is 7 / 10 = 0.7 mm: the text of height 3.5 mm doubled.
    EXPECT_NE(pdfContent(r.value()).find(std::to_string(0.7 * kPt).substr(0, 5)), std::string::npos);
}

// ---- SVG ----

TEST(DrawingV2BlocksSvg, InsertGroupCoordinatesAndHiddenLayer) {
    auto d = arrowDrawing();
    Layer off{"HIDDEN", 5};
    off.visible = false;
    ASSERT_TRUE(d.addLayer(off));
    ASSERT_TRUE(d.add({LineSeg{{10, 10}, {40, 10}}, "HIDDEN", LineType::SolidThick}));
    BlockDef curved;
    curved.name = "CURVED";
    curved.entities.push_back({Arc{{5, 0}, 3, 20, 100}, "0", LineType::SolidThick});
    curved.entities.push_back({Text{{0, 5}, "Ab", 3.5}, "0", LineType::SolidThin});
    ASSERT_TRUE(d.addBlock(curved));
    ASSERT_TRUE(d.addInsert(Insert{"CURVED", {30, 20}, 15, 1.5, 1.5}));
    auto r = writeSvg(d);
    ASSERT_TRUE(r) << r.error().message;
    saveToFile(outPath("block_arrow.svg"), r.value()).value();
    const std::string& svg = r.value();
    EXPECT_EQ(svg.find("layer-HIDDEN"), std::string::npos);
    EXPECT_NE(svg.find("<g class=\"insert\" data-block=\"ARROW\">"), std::string::npos);
    EXPECT_NE(svg.find("<g class=\"insert\" data-block=\"CURVED\">"), std::string::npos);

    const double H = 297.0;
    // First line of the arrow: shaft from (50, 40) to the tip; y is flipped (y_svg = H - y).
    const double tipX = 50.0 + 20.0 * std::sqrt(3.0) / 2.0;
    const std::size_t g = svg.find("data-block=\"ARROW\"");
    ASSERT_NE(g, std::string::npos);
    const std::regex line(R"re(<line x1="([-0-9.]+)" y1="([-0-9.]+)" x2="([-0-9.]+)" y2="([-0-9.]+)")re");
    std::smatch m;
    const std::string tail = svg.substr(g);
    ASSERT_TRUE(std::regex_search(tail, m, line));
    EXPECT_NEAR(std::stod(m[1]), 50.0, 1e-5);
    EXPECT_NEAR(std::stod(m[2]), H - 40.0, 1e-5);
    EXPECT_NEAR(std::stod(m[3]), tipX, 1e-5);
    EXPECT_NEAR(std::stod(m[4]), H - 50.0, 1e-5);

    // The arc: radius 3 * 1.5, ends at the images of 20 and 100 degrees.
    const std::size_t c = svg.find("data-block=\"CURVED\"");
    ASSERT_NE(c, std::string::npos);
    const std::regex arc(R"re(<path d="M ([-0-9.]+) ([-0-9.]+) A ([-0-9.]+) ([-0-9.]+) 0 0 0 ([-0-9.]+) ([-0-9.]+)")re");
    const std::string ctail = svg.substr(c);
    ASSERT_TRUE(std::regex_search(ctail, m, arc));
    auto endPoint = [&](double deg) {
        return placed({5 + 3 * std::cos(deg * std::numbers::pi / 180.0), 3 * std::sin(deg * std::numbers::pi / 180.0)}, {30, 20}, 15, 1.5, 1.5);
    };
    const Point2 e0 = endPoint(20), e1 = endPoint(100);
    EXPECT_NEAR(std::stod(m[3]), 4.5, 1e-5);
    EXPECT_NEAR(std::stod(m[1]), e0.x, 1e-5);
    EXPECT_NEAR(std::stod(m[2]), H - e0.y, 1e-5);
    EXPECT_NEAR(std::stod(m[5]), e1.x, 1e-5);
    EXPECT_NEAR(std::stod(m[6]), H - e1.y, 1e-5);
    // The text: height 3.5 * 1.5, rotation 15 degrees (SVG: -15, y down), position of the image of (0, 5).
    const Point2 tp = placed({0, 5}, {30, 20}, 15, 1.5, 1.5);
    const std::regex text(R"re(<text x="0" y="0" transform="translate\(([-0-9.]+) ([-0-9.]+)\) rotate\(([-0-9.]+)\))re");
    ASSERT_TRUE(std::regex_search(ctail, m, text)) << ctail.substr(0, 1500);
    EXPECT_NEAR(std::stod(m[1]), tp.x, 1e-5);
    EXPECT_NEAR(std::stod(m[2]), H - tp.y, 1e-5);
    EXPECT_NEAR(std::stod(m[3]), -15.0, 1e-5);
    EXPECT_NE(ctail.find("data-cap-height=\"5.25\""), std::string::npos);
}

TEST(DrawingV2BlocksSvg, AttributesAreTextOnTheInsertLayer) {
    auto d = a4();
    ASSERT_TRUE(d.addLayer({"MARKS", 2}));
    ASSERT_TRUE(d.addBlock(arrowBlock()));
    Insert in{"ARROW", {20, 20}};
    in.layer = "MARKS";
    in.attributes = {{"POS", "7", {30, 30}, 3.5, 0}};
    ASSERT_TRUE(d.addInsert(in));
    auto r = writeSvg(d);
    ASSERT_TRUE(r) << r.error().message;
    const std::size_t g = r.value().find("<g id=\"layer-MARKS\">");
    ASSERT_NE(g, std::string::npos);
    EXPECT_NE(r.value().find(">7</text>", g), std::string::npos);
    EXPECT_EQ(r.value().find("layer-0"), std::string::npos) << "nothing on layer 0: the insert took its layer";
}
