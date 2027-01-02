// STEP AP242 semantic PMI: dimensions with tolerances, geometric tolerances and datums written
// by writeStepAssembly (docs/modeling/EXCHANGE_LEVEL2.md).
//
// The expected numbers come from the construction of the part (100 x 60 x 20 plate with a
// through hole of diameter 20 at (50, 30)) and from ISO 286-1 for the fit deviations. The file
// text is parsed here by hand (entities, references, numbers): the faces a dimension refers to
// are identified through the STEP geometry (PLANE location, CYLINDRICAL_SURFACE radius), not
// through the indices the writer was given.

#include <bendcore/kernel/xcaf_io.hpp>

#include <gtest/gtest.h>

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <NCollection_Sequence.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <TDocStd_Document.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDimTolObjects_DimensionObject.hxx>
#include <XCAFDoc_Dimension.hxx>
#include <XCAFDoc_DimTolTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <gp_Ax2.hxx>

#include <cmath>
#include <map>
#include <numbers>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace bendcore::kernel;

constexpr double kPi = std::numbers::pi;

// ----------------------------------------------------------------------------- the part

struct Plate {
    Shape shape;
    std::uint32_t faceX0 = 0, faceX100 = 0, faceY0 = 0, faceHole = 0, faceTop = 0, faceBottom = 0;
    std::uint32_t edgeTopX = 0;  // a straight edge of the top face along X, length 100
    std::uint32_t edgeHoleCircle = 0;
};

Plate makePlate() {
    TopoDS_Shape box = BRepPrimAPI_MakeBox(100.0, 60.0, 20.0).Shape();
    TopoDS_Shape pin = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(50, 30, -1), gp_Dir(0, 0, 1)), 10.0, 22.0).Shape();
    Plate p;
    p.shape = Shape(BRepAlgoAPI_Cut(box, pin).Shape());
    auto index = TopologyIndex::build(p.shape);
    EXPECT_TRUE(index.ok());
    const auto& faces = index.value().faces();
    for (std::uint32_t i = 0; i < faces.size(); ++i) {
        BRepAdaptor_Surface s(faces[i].face);
        if (s.GetType() == GeomAbs_Cylinder) {
            p.faceHole = i;
        } else if (s.GetType() == GeomAbs_Plane) {
            const gp_Pln pl = s.Plane();
            const gp_Pnt o = pl.Location();
            const gp_Dir n = pl.Axis().Direction();
            if (std::abs(n.X()) > 0.9) (o.X() < 1.0 ? p.faceX0 : p.faceX100) = i;
            if (std::abs(n.Y()) > 0.9 && o.Y() < 1.0) p.faceY0 = i;
            if (std::abs(n.Z()) > 0.9) (o.Z() < 1.0 ? p.faceBottom : p.faceTop) = i;
        }
    }
    const auto& edges = index.value().edges();
    for (std::uint32_t i = 0; i < edges.size(); ++i) {
        BRepAdaptor_Curve c(edges[i].edge);
        const gp_Pnt a = c.Value(c.FirstParameter()), b = c.Value(c.LastParameter());
        if (c.GetType() == GeomAbs_Line && std::abs(a.Z() - 20.0) < 1e-9 && std::abs(b.Z() - 20.0) < 1e-9 &&
            std::abs(std::abs(b.X() - a.X()) - 100.0) < 1e-9 && std::abs(a.Y() - b.Y()) < 1e-9) {
            p.edgeTopX = i;
        }
        if (c.GetType() == GeomAbs_Circle && std::abs(a.Z() - 20.0) < 1e-9) p.edgeHoleCircle = i;
    }
    return p;
}

AssemblyDocument documentOf(const Plate& p, PmiData pmi) {
    AssemblyDocument doc;
    AssemblyDefinition def;
    def.kind = DefinitionKind::Part;
    def.name = "Plate";
    def.shape = p.shape;
    def.pmi = std::move(pmi);
    doc.definitions.push_back(std::move(def));
    doc.roots = {0};
    return doc;
}

AssemblyWriteOptions ap242() {
    AssemblyWriteOptions o;
    o.schema = StepSchema::AP242;
    return o;
}

// ------------------------------------------------------------------- STEP text parsing

struct StepText {
    std::map<int, std::string> entity;  // #id -> text after '='

    explicit StepText(const std::string& text) {
        static const std::regex re(R"(#(\d+)\s*=\s*([^;]*);)");
        for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) {
            entity[std::stoi((*it)[1])] = (*it)[2];
        }
    }

    std::vector<int> withKeyword(const std::string& keyword) const {
        std::vector<int> out;
        for (const auto& [id, body] : entity) {
            const std::string collapsed = collapse(body);
            if (collapsed.rfind(keyword + "(", 0) == 0 || collapsed.find(" " + keyword + "(") != std::string::npos ||
                collapsed.find("(" + keyword + "(") != std::string::npos) {
                out.push_back(id);
            }
        }
        return out;
    }

    static std::string collapse(const std::string& s) {
        std::string out;
        for (char c : s) {
            if (c != '\n' && c != '\r') out += c;
        }
        return out;
    }

    // #refs in the text of an entity, in order.
    std::vector<int> refs(int id) const {
        std::vector<int> out;
        const std::string& body = entity.at(id);
        static const std::regex re(R"(#(\d+))");
        for (std::sregex_iterator it(body.begin(), body.end(), re), end; it != end; ++it) out.push_back(std::stoi((*it)[1]));
        return out;
    }

    // First real number following `prefix(` in the text of an entity.
    double number(int id, const std::string& prefix) const {
        const std::string body = collapse(entity.at(id));
        const std::size_t at = body.find(prefix + "(");
        EXPECT_NE(at, std::string::npos) << prefix << " in #" << id << ": " << body;
        return std::stod(body.substr(at + prefix.size() + 1));
    }

    // Numbers of the first parenthesised tuple "(a,b,c)" of an entity.
    std::vector<double> tuple(int id) const {
        const std::string body = collapse(entity.at(id));
        const std::size_t open = body.find("(", body.find("(") + 1);  // skip the argument list opener
        std::vector<double> out;
        std::stringstream ss(body.substr(open + 1, body.find(')', open) - open - 1));
        std::string item;
        while (std::getline(ss, item, ',')) out.push_back(std::stod(item));
        return out;
    }

    // What the face behind a shape aspect is: "PLANE x=<value>|y=..|z=.." or "CYLINDER r=<radius>".
    std::string faceOfAspect(int aspect) const {
        for (int usage : withKeyword("GEOMETRIC_ITEM_SPECIFIC_USAGE")) {
            const auto r = refs(usage);
            if (r.size() < 3 || r[0] != aspect) continue;
            const int face = r.back();
            if (collapse(entity.at(face)).rfind("ADVANCED_FACE", 0) != 0) continue;
            const auto fr = refs(face);
            const int surface = fr.back();
            const std::string body = collapse(entity.at(surface));
            const auto sr = refs(surface);
            const int placement = sr.front();
            const int point = refs(placement).front();
            const auto xyz = tuple(point);
            const auto dir = tuple(refs(placement)[1]);
            if (body.rfind("PLANE", 0) == 0) {
                const char axis = std::abs(dir[0]) > 0.9 ? 'x' : std::abs(dir[1]) > 0.9 ? 'y' : 'z';
                const double v = axis == 'x' ? xyz[0] : axis == 'y' ? xyz[1] : xyz[2];
                std::ostringstream os;
                os << "PLANE " << axis << "=" << v;
                return os.str();
            }
            if (body.rfind("CYLINDRICAL_SURFACE", 0) == 0) {
                const std::size_t comma = body.rfind(',');
                std::ostringstream os;
                os << "CYLINDER r=" << std::stod(body.substr(comma + 1));
                return os.str();
            }
            return body.substr(0, body.find('('));
        }
        return "no face";
    }
};

// Nominal value of a dimension: DIMENSIONAL_CHARACTERISTIC_REPRESENTATION(#dim, #shape_dimension_representation).
double nominalOf(const StepText& st, int dimension) {
    for (int dcr : st.withKeyword("DIMENSIONAL_CHARACTERISTIC_REPRESENTATION")) {
        const auto r = st.refs(dcr);
        if (r.size() < 2 || r[0] != dimension) continue;
        const int sdr = r[1];
        const int item = st.refs(sdr).front();
        const std::string body = StepText::collapse(st.entity.at(item));
        static const std::regex re(R"(POSITIVE_(?:LENGTH|PLANE_ANGLE)_MEASURE\(([^)]*)\))");
        std::smatch m;
        EXPECT_TRUE(std::regex_search(body, m, re)) << body;
        return std::stod(m[1]);
    }
    ADD_FAILURE() << "no nominal value for #" << dimension;
    return 0.0;
}

// {lower, upper} of the PLUS_MINUS_TOLERANCE of a dimension.
std::pair<double, double> toleranceOf(const StepText& st, int dimension) {
    for (int pm : st.withKeyword("PLUS_MINUS_TOLERANCE")) {
        const auto r = st.refs(pm);
        if (r.size() < 2 || r[1] != dimension) continue;
        if (StepText::collapse(st.entity.at(r[0])).rfind("TOLERANCE_VALUE", 0) != 0) continue;
        const auto v = st.refs(r[0]);  // TOLERANCE_VALUE(#lower, #upper)
        auto measure = [&](int id) {
            const std::string body = StepText::collapse(st.entity.at(id));
            return std::stod(body.substr(body.find('(') + 1));
        };
        return {measure(v[0]), measure(v[1])};
    }
    ADD_FAILURE() << "no PLUS_MINUS_TOLERANCE for #" << dimension;
    return {0, 0};
}

PmiDimension distance(std::uint32_t a, std::uint32_t b, double value) {
    PmiDimension d;
    d.type = PmiDimensionType::LinearDistance;
    d.elements = {{PmiElementKind::Face, a}, {PmiElementKind::Face, b}};
    d.value = value;
    return d;
}

// ---------------------------------------------------------------------------- dimensions

TEST(KernelPmi, DimensionsWithTolerancesAreWrittenAgainstTheGeometry) {
    const Plate p = makePlate();
    PmiData pmi;
    PmiDimension width = distance(p.faceX0, p.faceX100, 100.0);
    width.tolerance = PmiTolerance{0.1, -0.2};
    pmi.dimensions.push_back(width);
    // Diameter 20 H7: ISO 286-1 gives ES = +21 um, EI = 0 for 18..30 mm.
    PmiDimension hole;
    hole.type = PmiDimensionType::Diameter;
    hole.elements = {{PmiElementKind::Face, p.faceHole}};
    hole.value = 20.0;
    hole.tolerance = PmiTolerance{0.021, 0.0};
    hole.toleranceClass = "H7";
    pmi.dimensions.push_back(hole);
    // Interference k6 on 20: ei = +2 um, es = +15 um: both deviations positive.
    PmiDimension shaft = hole;
    shaft.tolerance = PmiTolerance{0.015, 0.002};
    shaft.toleranceClass = "k6";
    pmi.dimensions.push_back(shaft);
    PmiDimension angle;
    angle.type = PmiDimensionType::Angle;
    angle.elements = {{PmiElementKind::Face, p.faceX0}, {PmiElementKind::Face, p.faceY0}};
    angle.value = 90.0;
    angle.tolerance = PmiTolerance{0.5, -0.5};
    pmi.dimensions.push_back(angle);
    PmiDimension length;
    length.type = PmiDimensionType::Length;
    length.elements = {{PmiElementKind::Edge, p.edgeTopX}};
    length.value = 100.0;
    pmi.dimensions.push_back(length);

    auto written = writeStepAssembly(documentOf(p, pmi), ap242());
    ASSERT_TRUE(written.ok()) << written.error().message;
    const std::string& text = written.value();
    EXPECT_NE(text.find("AP242_MANAGED_MODEL_BASED_3D_ENGINEERING"), std::string::npos);

    const StepText st(text);
    const auto locations = st.withKeyword("DIMENSIONAL_LOCATION");
    const auto sizes = st.withKeyword("DIMENSIONAL_SIZE");
    const auto angles = st.withKeyword("ANGULAR_LOCATION");
    ASSERT_EQ(locations.size(), 1u);
    ASSERT_EQ(angles.size(), 1u);
    ASSERT_EQ(sizes.size(), 3u);  // two diameters and the curve length

    // Distance between planes x = 0 and x = 100.
    {
        const int d = locations[0];
        const auto r = st.refs(d);
        std::vector<std::string> faces = {st.faceOfAspect(r[0]), st.faceOfAspect(r[1])};
        std::sort(faces.begin(), faces.end());
        EXPECT_EQ(faces[0], "PLANE x=0");
        EXPECT_EQ(faces[1], "PLANE x=100");
        EXPECT_DOUBLE_EQ(nominalOf(st, d), 100.0);
        const auto [lower, upper] = toleranceOf(st, d);
        EXPECT_DOUBLE_EQ(lower, -0.2);
        EXPECT_DOUBLE_EQ(upper, 0.1);
    }
    // Angle between x = 0 and y = 0: pi/2 in radians, +-0.5 degree.
    {
        const int d = angles[0];
        const auto r = st.refs(d);
        std::vector<std::string> faces = {st.faceOfAspect(r[0]), st.faceOfAspect(r[1])};
        std::sort(faces.begin(), faces.end());
        EXPECT_EQ(faces[0], "PLANE x=0");
        EXPECT_EQ(faces[1], "PLANE y=0");
        EXPECT_NEAR(nominalOf(st, d), kPi / 2.0, 1e-9);
        const auto [lower, upper] = toleranceOf(st, d);
        EXPECT_NEAR(lower, -0.5 * kPi / 180.0, 1e-9);
        EXPECT_NEAR(upper, 0.5 * kPi / 180.0, 1e-9);
    }
    // Diameters on the cylinder of radius 10; the H7 and k6 tolerances; the curve length has none.
    int holeCount = 0;
    for (int d : sizes) {
        const double nominal = nominalOf(st, d);
        const std::string face = st.faceOfAspect(st.refs(d).front());
        if (nominal == 100.0) {
            continue;  // length of the edge: no face behind it
        }
        ++holeCount;
        EXPECT_EQ(face, "CYLINDER r=10") << "diameter " << nominal << " is attached to " << face;
        EXPECT_DOUBLE_EQ(nominal, 20.0);
        const auto [lower, upper] = toleranceOf(st, d);
        if (upper > 0.02) {
            EXPECT_NEAR(upper, 0.021, 1e-12);
            EXPECT_NEAR(lower, 0.0, 1e-12);
        } else {
            EXPECT_NEAR(upper, 0.015, 1e-12);
            EXPECT_NEAR(lower, 0.002, 1e-12);
        }
    }
    EXPECT_EQ(holeCount, 2);
}

TEST(KernelPmi, ReadBackThroughXcafGivesTheSameDimensions) {
    const Plate p = makePlate();
    PmiData pmi;
    PmiDimension width = distance(p.faceX0, p.faceX100, 100.0);
    width.tolerance = PmiTolerance{0.1, -0.2};
    pmi.dimensions.push_back(width);
    PmiDimension hole;
    hole.type = PmiDimensionType::Diameter;
    hole.elements = {{PmiElementKind::Face, p.faceHole}};
    hole.value = 20.0;
    hole.tolerance = PmiTolerance{0.021, 0.0};
    pmi.dimensions.push_back(hole);
    auto written = writeStepAssembly(documentOf(p, pmi), ap242());
    ASSERT_TRUE(written.ok()) << written.error().message;

    Handle(XCAFApp_Application) app = XCAFApp_Application::GetApplication();
    Handle(TDocStd_Document) doc;
    app->NewDocument("MDTV-XCAF", doc);
    STEPCAFControl_Reader reader;
    reader.SetGDTMode(true);
    std::istringstream in(written.value());
    ASSERT_EQ(reader.ReadStream("pmi.step", in), IFSelect_RetDone);
    ASSERT_TRUE(reader.Transfer(doc));
    Handle(XCAFDoc_DimTolTool) tool = XCAFDoc_DocumentTool::DimTolTool(doc->Main());
    NCollection_Sequence<TDF_Label> labels;
    tool->GetDimensionLabels(labels);
    ASSERT_EQ(labels.Length(), 2);
    bool sawDistance = false, sawDiameter = false;
    for (int i = 1; i <= labels.Length(); ++i) {
        Handle(XCAFDoc_Dimension) attr;
        ASSERT_TRUE(labels.Value(i).FindAttribute(XCAFDoc_Dimension::GetID(), attr));
        auto object = attr->GetObject();
        if (object->GetType() == XCAFDimTolObjects_DimensionType_Location_LinearDistance) {
            sawDistance = true;
            EXPECT_DOUBLE_EQ(object->GetValue(), 100.0);
            EXPECT_DOUBLE_EQ(object->GetUpperTolValue(), 0.1);
            EXPECT_DOUBLE_EQ(object->GetLowerTolValue(), 0.2);  // OCCT keeps the magnitude below nominal
        } else if (object->GetType() == XCAFDimTolObjects_DimensionType_Size_Diameter) {
            sawDiameter = true;
            EXPECT_DOUBLE_EQ(object->GetValue(), 20.0);
            EXPECT_DOUBLE_EQ(object->GetUpperTolValue(), 0.021);
        }
    }
    EXPECT_TRUE(sawDistance);
    EXPECT_TRUE(sawDiameter);
    app->Close(doc);
}

// ------------------------------------------------------------------ geometric tolerances

TEST(KernelPmi, GeometricTolerancesWithDatums) {
    const Plate p = makePlate();
    PmiData pmi;
    pmi.datums.push_back({"A", {PmiElementKind::Face, p.faceBottom}});
    pmi.datums.push_back({"B", {PmiElementKind::Face, p.faceX0}});
    PmiGeometricTolerance flat;
    flat.type = PmiGeometricToleranceType::Flatness;
    flat.element = {PmiElementKind::Face, p.faceTop};
    flat.value = 0.05;
    pmi.geometricTolerances.push_back(flat);
    PmiGeometricTolerance parallel;
    parallel.type = PmiGeometricToleranceType::Parallelism;
    parallel.element = {PmiElementKind::Face, p.faceTop};
    parallel.value = 0.1;
    parallel.datums = {"A"};
    pmi.geometricTolerances.push_back(parallel);
    PmiGeometricTolerance position;
    position.type = PmiGeometricToleranceType::Position;
    position.element = {PmiElementKind::Face, p.faceHole};
    position.value = 0.2;
    position.diameterZone = true;
    position.datums = {"A", "B"};
    pmi.geometricTolerances.push_back(position);

    auto written = writeStepAssembly(documentOf(p, pmi), ap242());
    ASSERT_TRUE(written.ok()) << written.error().message;
    const StepText st(written.value());
    EXPECT_EQ(st.withKeyword("FLATNESS_TOLERANCE").size(), 1u);
    EXPECT_EQ(st.withKeyword("PARALLELISM_TOLERANCE").size(), 1u);
    EXPECT_EQ(st.withKeyword("POSITION_TOLERANCE").size(), 1u);
    // Datum A is the primary datum of two tolerances (one DATUM entity), B the secondary of one.
    std::vector<std::string> labels;
    for (int id : st.withKeyword("DATUM")) {
        const std::string body = StepText::collapse(st.entity.at(id));
        if (body.rfind("DATUM(", 0) == 0) labels.push_back(body.substr(body.rfind(",") + 2, 1));
    }
    std::sort(labels.begin(), labels.end());
    EXPECT_EQ(labels, (std::vector<std::string>{"A", "B"}));
    // The tolerance values 0.05, 0.1, 0.2 are LENGTH_MEASURE_WITH_UNIT in the file.
    std::vector<double> values;
    for (int id : st.withKeyword("LENGTH_MEASURE_WITH_UNIT")) {
        const std::string body = StepText::collapse(st.entity.at(id));
        const std::size_t at = body.find("LENGTH_MEASURE(");
        if (at != std::string::npos) values.push_back(std::stod(body.substr(at + 15)));
    }
    for (double want : {0.05, 0.1, 0.2}) {
        EXPECT_TRUE(std::any_of(values.begin(), values.end(), [&](double v) { return std::abs(v - want) < 1e-12; }))
            << "tolerance value " << want << " is not in the file";
    }
    // The datum feature of A sits on the bottom plane z = 0.
    bool aOnBottom = false;
    for (int id : st.withKeyword("DATUM_FEATURE")) {
        if (st.faceOfAspect(id) == "PLANE z=0") aOnBottom = true;
    }
    EXPECT_TRUE(aOnBottom);
}

// ------------------------------------------------------------------------------ errors

TEST(KernelPmi, Errors) {
    const Plate p = makePlate();
    auto write = [&](PmiData pmi, AssemblyWriteOptions options = ap242()) {
        return writeStepAssembly(documentOf(p, std::move(pmi)), options);
    };
    PmiData ok;
    ok.dimensions.push_back(distance(p.faceX0, p.faceX100, 100.0));

    // AP214 cannot carry PMI.
    EXPECT_EQ(write(ok, AssemblyWriteOptions{}).error().code, ErrorCode::InvalidInput);
    {
        PmiData bad = ok;
        bad.dimensions[0].elements.pop_back();
        auto r = write(bad);
        ASSERT_FALSE(r.ok());
        EXPECT_EQ(r.error().code, ErrorCode::InvalidInput);
        EXPECT_NE(r.error().message.find("needs 2 element"), std::string::npos) << r.error().message;
    }
    {
        PmiData bad = ok;
        bad.dimensions[0].elements[1].index = 9999;
        EXPECT_EQ(write(bad).error().code, ErrorCode::InvalidInput);
    }
    {
        PmiData bad = ok;
        bad.dimensions[0].value = 0.0;
        EXPECT_EQ(write(bad).error().code, ErrorCode::InvalidInput);
        bad.dimensions[0].value = std::nan("");
        EXPECT_EQ(write(bad).error().code, ErrorCode::InvalidInput);
    }
    {
        PmiData bad = ok;
        bad.dimensions[0].tolerance = PmiTolerance{-0.1, 0.1};  // upper below lower
        EXPECT_EQ(write(bad).error().code, ErrorCode::InvalidInput);
    }
    {
        PmiData bad;  // orientation tolerance without datum
        PmiGeometricTolerance g;
        g.type = PmiGeometricToleranceType::Parallelism;
        g.element = {PmiElementKind::Face, p.faceTop};
        g.value = 0.1;
        bad.geometricTolerances.push_back(g);
        auto r = write(bad);
        ASSERT_FALSE(r.ok());
        EXPECT_NE(r.error().message.find("needs 1 to 3 datums"), std::string::npos) << r.error().message;
        bad.geometricTolerances[0].type = PmiGeometricToleranceType::Flatness;  // a form tolerance takes none
        bad.geometricTolerances[0].datums = {"A"};
        EXPECT_EQ(write(bad).error().code, ErrorCode::InvalidInput);
        bad.geometricTolerances[0].type = PmiGeometricToleranceType::Parallelism;  // undefined datum
        EXPECT_EQ(write(bad).error().code, ErrorCode::InvalidInput);
        bad.datums.push_back({"A", {PmiElementKind::Face, p.faceBottom}});
        bad.datums.push_back({"A", {PmiElementKind::Face, p.faceTop}});  // defined twice
        EXPECT_EQ(write(bad).error().code, ErrorCode::InvalidInput);
    }
    // IGES has no PMI: refused, not dropped silently.
    {
        auto r = writeIgesAssembly(documentOf(p, ok.dimensions.empty() ? PmiData{} : ok));
        ASSERT_FALSE(r.ok());
        EXPECT_EQ(r.error().code, ErrorCode::Unsupported);
    }
    // Without PMI the AP242 file has none (no accidental GD&T entities).
    {
        auto r = writeStepAssembly(documentOf(p, PmiData{}), ap242());
        ASSERT_TRUE(r.ok());
        const StepText st(r.value());
        EXPECT_TRUE(st.withKeyword("DIMENSIONAL_LOCATION").empty());
        EXPECT_TRUE(st.withKeyword("DIMENSIONAL_SIZE").empty());
    }
}

}  // namespace
