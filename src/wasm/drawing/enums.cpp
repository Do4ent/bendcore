// Drawing WebAssembly module: enums (docs/ui/DRAWING_UI.md).

#include "drawing_internal.hpp"

namespace dw {

const Table<dv::GostFormat> kFormats = {{dv::GostFormat::A0, "A0"}, {dv::GostFormat::A1, "A1"}, {dv::GostFormat::A2, "A2"},
                                        {dv::GostFormat::A3, "A3"}, {dv::GostFormat::A4, "A4"}};

const Table<dv::Orientation> kOrient = {{dv::Orientation::Portrait, "portrait"}, {dv::Orientation::Landscape, "landscape"}};

const Table<dd::ViewKind> kViewKinds = {{dd::ViewKind::Base, "base"},
                                        {dd::ViewKind::Projected, "projected"},
                                        {dd::ViewKind::Axonometric, "axonometric"},
                                        {dd::ViewKind::Section, "section"},
                                        {dd::ViewKind::Detail, "detail"},
                                        {dd::ViewKind::Auxiliary, "auxiliary"},
                                        {dd::ViewKind::Flat, "flat"}};

const Table<an::HoleMarking> kHoleMarkings = {{an::HoleMarking::PerHole, "perHole"}, {an::HoleMarking::ByType, "byType"}};

const Table<vw::ProjectionMethod> kProjection = {{vw::ProjectionMethod::FirstAngle, "firstAngle"},
                                                 {vw::ProjectionMethod::ThirdAngle, "thirdAngle"}};

const Table<dd::SheetStyle> kSheetStyles = {{dd::SheetStyle::Eskd, "eskd"}, {dd::SheetStyle::Iso7200, "iso7200"}};

const Table<vw::SheetSide> kSides = {{vw::SheetSide::Above, "above"},
                                     {vw::SheetSide::Below, "below"},
                                     {vw::SheetSide::LeftOf, "leftOf"},
                                     {vw::SheetSide::RightOf, "rightOf"}};

const Table<vw::StandardView> kStandard = {{vw::StandardView::Front, "front"}, {vw::StandardView::Top, "top"},
                                           {vw::StandardView::Left, "left"},   {vw::StandardView::Right, "right"},
                                           {vw::StandardView::Bottom, "bottom"}, {vw::StandardView::Rear, "rear"}};

const Table<vw::Axonometry> kAxo = {{vw::Axonometry::Isometric, "isometric"}, {vw::Axonometry::Dimetric, "dimetric"}};

const Table<vw::SectionKind> kSecKinds = {{vw::SectionKind::Cut, "cut"}, {vw::SectionKind::Slice, "slice"}};

const Table<an::DimensionType> kDimTypes = {{an::DimensionType::Horizontal, "horizontal"}, {an::DimensionType::Vertical, "vertical"},
                                            {an::DimensionType::Aligned, "aligned"},       {an::DimensionType::Radius, "radius"},
                                            {an::DimensionType::Diameter, "diameter"},     {an::DimensionType::Angle, "angle"},
                                            {an::DimensionType::Chamfer, "chamfer"},       {an::DimensionType::ArcLength, "arcLength"},
                                            {an::DimensionType::CircleDistance, "circleDistance"}, {an::DimensionType::Ordinate, "ordinate"},
                                            {an::DimensionType::Taper, "taper"},           {an::DimensionType::Slope, "slope"}};

const Table<an::CircleDistanceMode> kCircleModes = {{an::CircleDistanceMode::Centers, "centers"},
                                                    {an::CircleDistanceMode::Nearest, "nearest"},
                                                    {an::CircleDistanceMode::Farthest, "farthest"}};
const Table<an::ArrowPlacement> kArrowPlacements = {{an::ArrowPlacement::Auto, "auto"}, {an::ArrowPlacement::Inside, "inside"},
                                                    {an::ArrowPlacement::Outside, "outside"}};
const Table<an::TextPlacement> kTextPlacements = {{an::TextPlacement::Auto, "auto"}, {an::TextPlacement::Between, "between"},
                                                  {an::TextPlacement::Extension, "extension"}, {an::TextPlacement::Shelf, "shelf"}};
const Table<an::DimensionNotation> kNotations = {{an::DimensionNotation::None, "none"}, {an::DimensionNotation::Sphere, "sphere"},
                                                 {an::DimensionNotation::Square, "square"}, {an::DimensionNotation::Thickness, "thickness"},
                                                 {an::DimensionNotation::Depth, "depth"}};

const Table<an::ToleranceDisplay> kTolDisp = {{an::ToleranceDisplay::ClassOnly, "classOnly"},
                                              {an::ToleranceDisplay::Deviations, "deviations"},
                                              {an::ToleranceDisplay::ClassAndDeviations, "classAndDeviations"}};

const Table<an::RoughnessMethod> kRoughMethods = {{an::RoughnessMethod::Unspecified, "unspecified"},
                                                  {an::RoughnessMethod::MaterialRemoval, "materialRemoval"},
                                                  {an::RoughnessMethod::NoMaterialRemoval, "noMaterialRemoval"}};

const Table<an::GeometricCharacteristic> kGeomChars = {
    {an::GeometricCharacteristic::Straightness, "straightness"},
    {an::GeometricCharacteristic::Flatness, "flatness"},
    {an::GeometricCharacteristic::Roundness, "roundness"},
    {an::GeometricCharacteristic::Cylindricity, "cylindricity"},
    {an::GeometricCharacteristic::LineProfile, "lineProfile"},
    {an::GeometricCharacteristic::SurfaceProfile, "surfaceProfile"},
    {an::GeometricCharacteristic::Parallelism, "parallelism"},
    {an::GeometricCharacteristic::Perpendicularity, "perpendicularity"},
    {an::GeometricCharacteristic::Angularity, "angularity"},
    {an::GeometricCharacteristic::Position, "position"},
    {an::GeometricCharacteristic::Coaxiality, "coaxiality"},
    {an::GeometricCharacteristic::Symmetry, "symmetry"},
    {an::GeometricCharacteristic::CircularRunout, "circularRunout"},
    {an::GeometricCharacteristic::TotalRunout, "totalRunout"}};

const Table<vw::EdgeClass> kEdgeClasses = {{vw::EdgeClass::Sharp, "sharp"},
                                           {vw::EdgeClass::Smooth, "smooth"},
                                           {vw::EdgeClass::Silhouette, "silhouette"},
                                           {vw::EdgeClass::SectionCut, "sectionCut"}};

const Table<an::SpecSection> kSpecSections = {{an::SpecSection::Documentation, "documentation"},
                                              {an::SpecSection::Complexes, "complexes"},
                                              {an::SpecSection::AssemblyUnits, "assemblyUnits"},
                                              {an::SpecSection::Parts, "parts"},
                                              {an::SpecSection::StandardProducts, "standardProducts"},
                                              {an::SpecSection::OtherProducts, "otherProducts"},
                                              {an::SpecSection::Materials, "materials"},
                                              {an::SpecSection::Kits, "kits"}};

}  // namespace dw
