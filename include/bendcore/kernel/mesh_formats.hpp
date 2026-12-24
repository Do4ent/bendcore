#pragma once

// glTF 2.0 and Wavefront OBJ export of a part or an assembly with colours, through the Open
// CASCADE writers of TKDEGLTF and TKDEOBJ (RWGltf_CafWriter, RWObj_CafWriter) over an XCAF
// document built from AssemblyDocument (docs/modeling/EXCHANGE_LEVEL2.md). Everything goes
// through memory: the writers need file names, so the output is written to a temporary
// directory (MEMFS in WebAssembly), read back and removed.
//
// Colours are the surface colours of the AssemblyDocument (definition, component, face), as in
// STEP: glTF gets a pbrMetallicRoughness material per distinct colour, OBJ gets a .mtl file.
// A part without any colour is written with the OCCT default material.
//
// glTF is metres and Y-up by specification: the writer converts from the millimetres and Z-up
// of bendcore. OBJ has no unit; it is written in millimetres, Z-up by default.

#include <bendcore/kernel/mesh_export.hpp>
#include <bendcore/kernel/result.hpp>
#include <bendcore/kernel/xcaf_io.hpp>

#include <string>

namespace bendcore::kernel {

struct GltfExportOptions {
    // Deflections of the tessellation (BRepMesh_IncrementalMesh) that the file carries.
    MeshExportParams mesh;
    // true: binary glTF (.glb, one file). false: .gltf JSON with the geometry buffer embedded
    // as a base64 data URI (one self-contained file, a third larger than the binary).
    bool binary = true;
    // Written to the asset block as the model name ("generator" is always bendcore).
    std::string name;
    // true: the node tree follows the assembly structure (subassemblies are parent nodes) and
    // the placements of one part definition share one mesh (glTF instancing; a component
    // colour of its own gives a mesh of its own). false: one node per placed part.
    bool hierarchy = false;
};

struct ObjExportOptions {
    MeshExportParams mesh;
    bool yUp = false;  // true: rotate to Y-up (-Z forward); false: keep the Z-up of the model
    std::string name;  // base name of the .mtl file referenced by `mtllib`
};

struct ObjExport {
    std::string obj;
    // Material library; empty when no part or face of the document has a colour (the OBJ
    // then has no `mtllib` line).
    std::string mtl;
    std::string mtlFileName;  // name referenced by the `mtllib` line of `obj`
};

// Errors: structure problems of the document, as of flattenAssembly() -> InvalidInput; a face
// the mesher could not triangulate -> OperationFailed with the face index; writer failure ->
// IoError; deflections outside (0, +inf) -> InvalidInput.
Result<std::string> exportGltf(const AssemblyDocument& document, const GltfExportOptions& options = {});
Result<ObjExport> exportObj(const AssemblyDocument& document, const ObjExportOptions& options = {});

}  // namespace bendcore::kernel
