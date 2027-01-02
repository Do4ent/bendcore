#pragma once

// Private helper of bendcore_kernel_xcaf: a temporary XCAF document in millimetres.

#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DimTolTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_LayerTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <Standard_Failure.hxx>
#include <TDocStd_Document.hxx>
#include <UnitsMethods_LengthUnit.hxx>

namespace bendcore::kernel::detail {

// Temporary XCAF document, closed on scope exit (the application keeps a list of open
// documents, so an unclosed one would leak).
class TempXcafDocument {
public:
    TempXcafDocument() : app_(XCAFApp_Application::GetApplication()) {
        app_->NewDocument("MDTV-XCAF", doc_);
        // Model space of bendcore is millimetres: the reader converts the file unit to the
        // document unit, and the writer takes the local unit of the model from it.
        XCAFDoc_DocumentTool::SetLengthUnit(doc_, 1.0, UnitsMethods_LengthUnit_Millimeter);
    }
    ~TempXcafDocument() {
        try {
            if (!doc_.IsNull() && doc_->IsOpened()) {
                app_->Close(doc_);
            }
        } catch (const Standard_Failure&) {
            // Close() failing leaves the document to the application; nothing to report.
        }
    }
    TempXcafDocument(const TempXcafDocument&) = delete;
    TempXcafDocument& operator=(const TempXcafDocument&) = delete;

    const Handle(TDocStd_Document)& doc() const { return doc_; }
    Handle(XCAFDoc_ShapeTool) shapes() const { return XCAFDoc_DocumentTool::ShapeTool(doc_->Main()); }
    Handle(XCAFDoc_ColorTool) colors() const { return XCAFDoc_DocumentTool::ColorTool(doc_->Main()); }
    Handle(XCAFDoc_LayerTool) layers() const { return XCAFDoc_DocumentTool::LayerTool(doc_->Main()); }
    Handle(XCAFDoc_DimTolTool) dimTols() const { return XCAFDoc_DocumentTool::DimTolTool(doc_->Main()); }

private:
    Handle(XCAFApp_Application) app_;
    Handle(TDocStd_Document) doc_;
};


}  // namespace bendcore::kernel::detail
