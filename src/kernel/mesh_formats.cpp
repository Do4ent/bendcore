#include <bendcore/kernel/mesh_formats.hpp>

#include "occt_failure.hpp"
#include "temp_xcaf_document.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <Message_ProgressRange.hxx>
#include <Quantity_Color.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <RWGltf_CafWriter.hxx>
#include <RWMesh_CoordinateSystemConverter.hxx>
#include <RWObj_CafWriter.hxx>
#include <TCollection_AsciiString.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TDataStd_Name.hxx>
#include <TopLoc_Location.hxx>
#include <XCAFDoc_ColorType.hxx>

namespace bendcore::kernel {

using detail::failureText;
using detail::TempXcafDocument;

namespace {

// Directory in the temporary area for the files an OCCT writer wants by name; removed with
// everything in it.
class ScratchDirectory {
public:
    ScratchDirectory() {
        static std::atomic<unsigned long> counter{0};
        std::error_code ec;
        const std::filesystem::path base = std::filesystem::temp_directory_path(ec);
        if (ec) {
            error_ = "no temporary directory: " + ec.message();
            return;
        }
        std::random_device rd;
        for (int attempt = 0; attempt < 8 && path_.empty(); ++attempt) {
            const std::filesystem::path candidate =
                base / ("bendcore-mesh-" + std::to_string(rd()) + "-" + std::to_string(++counter));
            if (std::filesystem::create_directory(candidate, ec)) {
                path_ = candidate;
            }
        }
        if (path_.empty()) error_ = "cannot create a temporary directory";
    }
    ~ScratchDirectory() {
        if (!path_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }
    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;

    bool ok() const { return !path_.empty(); }
    const std::string& error() const { return error_; }
    std::string file(const std::string& name) const { return (path_ / name).string(); }

private:
    std::filesystem::path path_;
    std::string error_;
};

bool readFile(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return static_cast<bool>(in) || in.eof();
}

std::string base64(const std::string& data) {
    static const char* kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        const std::uint32_t v = (std::uint8_t(data[i]) << 16) | (std::uint8_t(data[i + 1]) << 8) | std::uint8_t(data[i + 2]);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (i + 1 == data.size()) {
        const std::uint32_t v = std::uint8_t(data[i]) << 16;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == data.size()) {
        const std::uint32_t v = (std::uint8_t(data[i]) << 16) | (std::uint8_t(data[i + 1]) << 8);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

// Base name of an output file: letters, digits, '-' and '_' only (the name goes into a path
// and into the `mtllib` line of the OBJ).
std::string safeBaseName(const std::string& name) {
    std::string out;
    for (const unsigned char c : name) {
        if (std::isalnum(c) || c == '-' || c == '_') out += static_cast<char>(c);
        else if (c == ' ' || c == '.') out += '_';
    }
    return out.empty() ? std::string("model") : out;
}

Quantity_ColorRGBA toOcct(const AssemblyColor& c) {
    return Quantity_ColorRGBA(Quantity_Color(c.r, c.g, c.b, Quantity_TOC_sRGB), static_cast<float>(c.alpha));
}

Result<bool> checkParams(const MeshExportParams& p) {
    if (!std::isfinite(p.linearDeflection) || !(p.linearDeflection > 0.0) || !std::isfinite(p.angularDeflection) ||
        !(p.angularDeflection > 0.0)) {
        return Result<bool>::failure(ErrorCode::InvalidInput, "mesh deflections must be positive numbers");
    }
    return true;
}

// The XCAF document the OCCT mesh writers take: one assembly with every placed part of the
// document as a component (the prototype shared between the placements of one definition,
// the location of the placement, the name from the path, colours as in STEP), tessellated.
struct MeshDocument {
    TempXcafDocument xcaf;
    std::size_t parts = 0;
    bool hasColor = false;
};

Result<bool> buildMeshDocument(const AssemblyDocument& document, const MeshExportParams& mesh, MeshDocument& out) {
    using R = Result<bool>;
    auto placed = flattenAssembly(document);
    if (!placed) return R(placed.error());
    if (placed.value().empty()) return R::failure(ErrorCode::InvalidInput, "the document has no parts to export");
    const auto shapes = out.xcaf.shapes();
    const auto colors = out.xcaf.colors();
    const TDF_Label root = placed.value().size() > 1 ? shapes->NewShape() : TDF_Label();
    std::map<std::size_t, TDF_Label> prototypes;  // definition -> prototype label
    for (const PlacedPart& p : placed.value()) {
        if (p.shape.isNull()) return R::failure(ErrorCode::InvalidInput, "part '" + p.path + "' has no shape");
        BRepMesh_IncrementalMesh mesher(p.shape.occt(), mesh.linearDeflection, mesh.relative, mesh.angularDeflection,
                                        /*isInParallel=*/false);
        auto topology = TopologyIndex::build(p.shape);
        if (!topology) return R(topology.error());
        for (std::size_t f = 0; f < topology.value().faces().size(); ++f) {
            TopLoc_Location location;
            if (BRep_Tool::Triangulation(topology.value().faces()[f].face, location).IsNull()) {
                return R::failure(ErrorCode::OperationFailed,
                                  "part '" + p.path + "': face " + std::to_string(f) + " has no triangulation");
            }
        }
        TDF_Label label;
        const auto known = prototypes.find(p.definition);
        if (known != prototypes.end()) {
            label = known->second;
        } else {
            // The prototype is the shape without the placement; its triangulation is shared.
            const TopoDS_Shape bare = p.shape.occt().Located(TopLoc_Location());
            label = shapes->AddShape(bare, /*makeAssembly=*/false);
            if (label.IsNull()) return R::failure(ErrorCode::OperationFailed, "XCAF rejected part '" + p.path + "'");
            prototypes[p.definition] = label;
            for (const FaceColor& fc : p.faceColors) {
                if (fc.faceIndex >= topology.value().faces().size()) {
                    return R::failure(ErrorCode::InvalidInput, "part '" + p.path + "': face colour index out of range");
                }
                const TDF_Label sub = shapes->AddSubShape(label, topology.value().faces()[fc.faceIndex].face);
                if (sub.IsNull()) return R::failure(ErrorCode::OperationFailed, "XCAF rejected a face of '" + p.path + "'");
                colors->SetColor(sub, toOcct(fc.color), XCAFDoc_ColorSurf);
                out.hasColor = true;
            }
        }
        TDF_Label target = label;
        if (!root.IsNull()) {
            target = shapes->AddComponent(root, label, p.shape.occt().Location());
            if (target.IsNull()) return R::failure(ErrorCode::OperationFailed, "XCAF rejected component '" + p.path + "'");
        } else if (!p.shape.occt().Location().IsIdentity()) {
            // A single part moved by its placement: the placement is part of the shape itself.
            label = shapes->AddShape(p.shape.occt(), /*makeAssembly=*/false);
            target = label;
        }
        TDataStd_Name::Set(target, TCollection_ExtendedString(p.path.c_str(), true));
        if (p.color) {
            colors->SetColor(target, toOcct(*p.color), XCAFDoc_ColorSurf);
            out.hasColor = true;
        }
        ++out.parts;
    }
    if (!root.IsNull()) {
        TDataStd_Name::Set(root, TCollection_ExtendedString("assembly", true));
        shapes->UpdateAssemblies();
    }
    return true;
}

NCollection_IndexedDataMap<TCollection_AsciiString, TCollection_AsciiString> fileInfo(const std::string& name) {
    NCollection_IndexedDataMap<TCollection_AsciiString, TCollection_AsciiString> info;
    info.Add("Generator", "bendcore");
    if (!name.empty()) info.Add("Name", TCollection_AsciiString(name.c_str()));
    return info;
}

}  // namespace

Result<std::string> exportGltf(const AssemblyDocument& document, const GltfExportOptions& options) {
    using R = Result<std::string>;
    try {
        if (auto ok = checkParams(options.mesh); !ok) return R(ok.error());
        MeshDocument md;
        if (auto built = buildMeshDocument(document, options.mesh, md); !built) return R(built.error());
        ScratchDirectory dir;
        if (!dir.ok()) return R::failure(ErrorCode::IoError, dir.error());
        const std::string stem = safeBaseName(options.name);
        const std::string fileName = stem + (options.binary ? ".glb" : ".gltf");
        const std::string binName = stem + ".bin";

        RWMesh_CoordinateSystemConverter converter;
        // Scales are metres per unit: the model is in millimetres, glTF is in metres.
        converter.SetInputLengthUnit(0.001);
        converter.SetOutputLengthUnit(1.0);
        converter.SetInputCoordinateSystem(RWMesh_CoordinateSystem_Zup);
        converter.SetOutputCoordinateSystem(RWMesh_CoordinateSystem_glTF);
        RWGltf_CafWriter writer(TCollection_AsciiString(dir.file(fileName).c_str()), options.binary);
        writer.SetCoordinateSystemConverter(converter);
        if (!writer.Perform(md.xcaf.doc(), fileInfo(options.name), Message_ProgressRange())) {
            return R::failure(ErrorCode::IoError, "RWGltf_CafWriter could not write the glTF file");
        }
        std::string text;
        if (!readFile(dir.file(fileName), text) || text.empty()) {
            return R::failure(ErrorCode::IoError, "the glTF file written by OCCT cannot be read back");
        }
        if (options.binary) return text;

        std::string bin;
        if (!readFile(dir.file(binName), bin)) {
            return R::failure(ErrorCode::IoError, "the glTF buffer file written by OCCT cannot be read back");
        }
        const std::string reference = "\"uri\":\"" + binName + "\"";
        const std::size_t at = text.find(reference);
        if (at == std::string::npos) {
            return R::failure(ErrorCode::OperationFailed, "glTF buffer reference not found in the OCCT output");
        }
        text.replace(at, reference.size(), "\"uri\":\"data:application/octet-stream;base64," + base64(bin) + "\"");
        return text;
    } catch (const Standard_Failure& failure) {
        return R::failure(ErrorCode::OperationFailed, failureText(failure));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

Result<ObjExport> exportObj(const AssemblyDocument& document, const ObjExportOptions& options) {
    using R = Result<ObjExport>;
    try {
        if (auto ok = checkParams(options.mesh); !ok) return R(ok.error());
        MeshDocument md;
        if (auto built = buildMeshDocument(document, options.mesh, md); !built) return R(built.error());
        ScratchDirectory dir;
        if (!dir.ok()) return R::failure(ErrorCode::IoError, dir.error());
        const std::string stem = safeBaseName(options.name);

        RWMesh_CoordinateSystemConverter converter;
        // Scales are metres per unit: millimetres in and out, OBJ has no unit.
        converter.SetInputLengthUnit(0.001);
        converter.SetOutputLengthUnit(0.001);
        converter.SetInputCoordinateSystem(RWMesh_CoordinateSystem_Zup);
        converter.SetOutputCoordinateSystem(options.yUp ? RWMesh_CoordinateSystem_Yup : RWMesh_CoordinateSystem_Zup);
        RWObj_CafWriter writer(TCollection_AsciiString(dir.file(stem + ".obj").c_str()));
        writer.SetCoordinateSystemConverter(converter);
        if (!writer.Perform(md.xcaf.doc(), fileInfo(options.name), Message_ProgressRange())) {
            return R::failure(ErrorCode::IoError, "RWObj_CafWriter could not write the OBJ file");
        }
        ObjExport out;
        if (!readFile(dir.file(stem + ".obj"), out.obj) || out.obj.empty()) {
            return R::failure(ErrorCode::IoError, "the OBJ file written by OCCT cannot be read back");
        }
        // OCCT names the library after the output file and writes it next to it, also for a
        // model without colours (then with one default material); keep it only when needed.
        if (md.hasColor) {
            out.mtlFileName = stem + ".mtl";
            if (!readFile(dir.file(out.mtlFileName), out.mtl)) {
                return R::failure(ErrorCode::IoError, "the MTL file written by OCCT cannot be read back");
            }
        } else {
            std::string drop = "mtllib " + stem + ".mtl\n";
            const std::size_t at = out.obj.find(drop);
            if (at != std::string::npos) out.obj.erase(at, drop.size());
            std::string::size_type use = 0;
            while ((use = out.obj.find("usemtl ")) != std::string::npos) {
                const auto end = out.obj.find('\n', use);
                out.obj.erase(use, end == std::string::npos ? std::string::npos : end - use + 1);
            }
        }
        return out;
    } catch (const Standard_Failure& failure) {
        return R::failure(ErrorCode::OperationFailed, failureText(failure));
    } catch (const std::exception& e) {
        return R::failure(ErrorCode::OperationFailed, e.what());
    }
}

}  // namespace bendcore::kernel
