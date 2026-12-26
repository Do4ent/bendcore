// Surface bodies of the part document (B4a, docs/modeling/SURFACES.md): the list of the free shells and
// faces of the final shape with their properties, and their visibility.

#include "part_document_internal.hpp"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRep_Tool.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>

namespace bendcore::modeling {

std::vector<SurfaceInfo> PartDocument::surfaceBodies() const {
    const NamedShape s = finalShape();
    std::vector<SurfaceInfo> out;
    for (std::size_t i = 0; i < s.surfaceCount(); ++i) {
        SurfaceInfo info;
        info.name = s.surfaceName(i);
        const TopoDS_Shape& body = s.surface(i);
        GProp_GProps props;
        BRepGProp::SurfaceProperties(body, props);
        info.area = props.Mass();
        for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next()) ++info.faces;
        // Free edges: edges that exactly one face occurrence uses (a seam is used twice by its face;
        // degenerated edges do not count).
        kernel::ShapeIndexMap edges;
        std::vector<int> uses;
        for (TopExp_Explorer fx(body, TopAbs_FACE); fx.More(); fx.Next())
            for (TopExp_Explorer ex(fx.Current(), TopAbs_EDGE); ex.More(); ex.Next()) {
                int at = edges.FindIndex(ex.Current());
                if (at == 0) {
                    at = edges.Add(ex.Current());
                    uses.push_back(0);
                }
                ++uses[static_cast<std::size_t>(at - 1)];
            }
        for (int k = 1; k <= edges.Extent(); ++k)
            if (uses[static_cast<std::size_t>(k - 1)] == 1 && !BRep_Tool::Degenerated(TopoDS::Edge(edges(k)))) ++info.freeEdges;
        info.closed = info.freeEdges == 0;
        info.visible = std::find(hiddenSurfaces_.begin(), hiddenSurfaces_.end(), info.name) == hiddenSurfaces_.end();
        out.push_back(std::move(info));
    }
    return out;
}

Status PartDocument::setSurfaceVisible(const std::string& name, bool visible) {
    const NamedShape s = finalShape();
    if (!s.findSurface(name))
        return Status::failure(ErrorCode::InvalidInput, "there is no surface body '" + name + "' in the part");
    const bool hidden = std::find(hiddenSurfaces_.begin(), hiddenSurfaces_.end(), name) != hiddenSurfaces_.end();
    if (hidden == !visible) return std::monostate{};
    State before = captureState();
    if (visible) {
        hiddenSurfaces_.erase(std::remove(hiddenSurfaces_.begin(), hiddenSurfaces_.end(), name), hiddenSurfaces_.end());
    } else {
        hiddenSurfaces_.push_back(name);
        std::sort(hiddenSurfaces_.begin(), hiddenSurfaces_.end());
    }
    recordEdit(std::string(visible ? "show" : "hide") + " surface " + name, std::move(before));
    return std::monostate{};
}

}  // namespace bendcore::modeling
