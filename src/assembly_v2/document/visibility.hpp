#pragma once

// Visibility from outside by a software ID buffer (docs/assembly/LARGE_ASSEMBLIES.md, section 4): the scene is
// drawn orthographically along the 26 directions of the neighbours of a cube cell with a z-buffer; a surface
// (a part or a face) is visible if it gets a pixel in any view. The same code runs in native, node and WASM.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bendcore::assembly_v2 {

struct Triangle {
    std::array<float, 3> a, b, c;
};

// Side of the square buffer of one view, in pixels. The scene is fitted into the buffer by its larger side
// in the view, so one pixel is (that side) / kVisibilityResolution: for a scene 1 m across it is about 1 mm.
// A gap in an occluder that is at least one pixel wide always lets the surface behind it through; a narrower
// gap does so only if it contains a pixel centre, which depends on the position, so it is not relied upon.
constexpr std::size_t kVisibilityResolution = 1024;

// The 26 directions of the neighbours of a cube cell, unit vectors (the viewer is far along the direction).
const std::vector<std::array<float, 3>>& directions26();

// Which of `surfaces` is visible from outside. Every triangle of every surface is an occluder, whatever its
// orientation. A surface is drawn with conservative coverage: a triangle that covers no pixel centre (smaller
// than a pixel) still counts for the pixels it overlaps, so a small exposed part is not lost; its pixel is
// visible when no nearer sample hides it. Surfaces at the same depth (flush faces) are both visible.
std::vector<bool> visibleSurfaces(const std::vector<std::vector<Triangle>>& surfaces,
                                  std::size_t resolution = kVisibilityResolution);

// Edge of a pixel in the scene units for a view of `extent` (the larger side of the scene in the view).
float visibilityPixelSize(float extent, std::size_t resolution = kVisibilityResolution);

}  // namespace bendcore::assembly_v2
