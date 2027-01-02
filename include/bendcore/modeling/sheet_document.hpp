#pragma once

// Листовой металл в документе детали (docs/modeling/SHEET_METAL.md, "Документ детали").
//
// Типы операций, зарегистрированные registerPartFeatures:
//   SheetBaseFlange, SheetEdgeFlange, SheetContourFlange, SheetHem, SheetSketchedBend, SheetJog,
//   SheetNormalCut, SheetCornerRelief, SheetCloseCorner, SheetForm, SheetConvert,
//   SheetUnfold, SheetFold.
// Параметры листа хранятся в атрибутах «sheet.*» граней результата (sheetAttributes) и
// наследуются следующими операциями по истории; документ задаёт их выражениями
// (SheetMetalSettings, переменные SheetThickness, BendRadius, KFactor, ReliefWidth, ReliefDepth).

#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/sheet_metal.hpp>

namespace bendcore::modeling {

// Параметры листа тела: атрибуты «sheet.*» первой грани, которая их несёт.
// InvalidInput — тело не листовое.
Result<SheetParams> sheetParamsOf(const NamedShape& shape);

// Грани формующих элементов тела (атрибут «sheet.form»).
std::vector<TopoDS_Shape> sheetFormFaces(const NamedShape& shape);

// Плоский шаблон документа.
struct DocumentFlatPattern {
    FlatPattern pattern;
    SheetParams params;
    std::string fixedFace;  // имя неподвижной грани
};

// Плоский шаблон итогового тела документа: параметры листа из атрибутов, неподвижная грань —
// fixedFace, иначе SheetMetalSettings::flatFixedFace, иначе defaultFixedFace. Формующие
// элементы не переносятся (метки FlatPattern::formMarks). Ошибки: тело не листовое, ссылка не
// найдена, ошибки unfoldSheetByParams.
Result<DocumentFlatPattern> documentFlatPattern(const PartDocument& document,
                                                const std::optional<TopoReference>& fixedFace = std::nullopt);

}  // namespace bendcore::modeling
