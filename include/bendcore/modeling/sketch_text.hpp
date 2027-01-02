#pragma once

// Text in the sketch (docs/modeling/TEXT_WRAP.md): glyph outlines of a TrueType font as closed
// sketch curves. A glyph contour is a chain of straight segments and quadratic Bezier arcs
// (table glyf of the font); the arcs become B-splines of degree 2, so the outline is exact. The
// curves of several glyphs form regions with holes (the counter of "O"), ready for extrusion.
//
// The font parser is src/drawing_v2/truetype_font.cpp (no FreeType). Fonts are registered by
// name: the native build finds DejaVu Sans on the system (BENDCORE_DRAWING_FONT, findSystemFont),
// the WASM module has no file system, the page passes the bytes (registerTextFont).

#include <bendcore/drawing_v2/truetype_font.hpp>
#include <bendcore/modeling/sketch_profile.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bendcore::modeling {

enum class TextAlignH { Left, Center, Right };
// Vertical reference: Bottom - the baseline of the last line, Middle - the middle of the capital
// height of the whole block, Top - the cap line of the first line.
enum class TextAlignV { Bottom, Middle, Top };

const char* toString(TextAlignH a) noexcept;
const char* toString(TextAlignV a) noexcept;
std::optional<TextAlignH> textAlignHFromString(std::string_view text) noexcept;
std::optional<TextAlignV> textAlignVFromString(std::string_view text) noexcept;

struct TextSpec {
    std::string text;               // UTF-8; '\n' starts a new line
    double height = 5.0;            // height of the capital letters, mm (> 0)
    double slantDegrees = 0.0;      // italic shear from the vertical, degrees, (-60, 60); > 0 leans right
    double spacing = 1.0;           // factor of the advance widths (> 0): the interval between characters
    double angleDegrees = 0.0;      // rotation about the anchor, counter-clockwise
    TextAlignH alignH = TextAlignH::Left;
    TextAlignV alignV = TextAlignV::Bottom;
    Point2 anchor{0.0, 0.0};        // the reference point of the alignment, sketch coordinates
    // Text along a curve: glyphs are placed one by one on the curve, rotated to its tangent. The
    // alignment is then relative to the curve: Left starts the text at `curveOffset` from the start
    // of the curve, Center puts the middle of the text at the middle of the curve + `curveOffset`, Right
    // ends the text at the end of the curve + `curveOffset` (signed, mm); the vertical alignment
    // puts the baseline, the middle of the capitals or the cap line on the curve. One line only.
    std::optional<Curve2d> curve;
    double curveOffset = 0.0;
};

// Glyph outlines placed by the specification.
struct TextShape {
    std::vector<Curve2d> curves;       // lines and B-splines of degree 2, in the order of the glyphs
    std::vector<std::size_t> contour;  // global contour number of each curve (a closed chain)
    std::size_t contours = 0;
    std::size_t glyphs = 0;            // characters with an outline (spaces are not counted)
    double width = 0.0;                // advance width of the widest line, mm (along the curve: of the text)
    double blockHeight = 0.0;          // from the cap line of the first line to the baseline of the last, mm
    double fontScale = 0.0;            // mm per font unit
};

// Missing characters: ErrorCode::InvalidInput naming the first character that the font lacks.
Result<TextShape> buildText(const drawing_v2::TrueTypeFont& font, const TextSpec& spec);

// ---- fonts

struct TextFontInfo {
    std::string name;    // PostScript name, the key of the registry
    std::string source;  // file or "bytes"
    bool isDefault = false;
};

// Registers a font; returns its name. The first font registered becomes the default one.
// InvalidInput: not a TrueType font (the parser's message).
Result<std::string> registerTextFont(std::vector<std::uint8_t> bytes, const std::string& source);
// The font by name; an empty name is the default font. Without a registered font the native build
// loads the system DejaVu Sans / Liberation Sans (BENDCORE_DRAWING_FONT first). Error (InvalidInput)
// when there is no font or no font of this name: the message says how to supply one.
Result<std::shared_ptr<const drawing_v2::TrueTypeFont>> findTextFont(const std::string& name);
std::vector<TextFontInfo> textFonts();
// Removes all registered fonts (tests).
void clearTextFonts();

}  // namespace bendcore::modeling
