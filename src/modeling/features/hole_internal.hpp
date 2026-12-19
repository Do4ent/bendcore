#pragma once

// Внутренние части отверстий (hole.cpp, hole_profiles.cpp, thread.cpp): образы граней
// инструмента в результате.

#include <bendcore/modeling/features.hpp>

#include <vector>

namespace bendcore::modeling::detail {

// Образы грани инструмента toolFace в result.shape: сама грань или её Modified-образы.
std::vector<TopoDS_Face> toolFaceImages(const FeatureResult& result, const TopoDS_Shape& toolFace);

}  // namespace bendcore::modeling::detail
