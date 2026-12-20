// Выпуск файлов обмена для проверки в сторонних программах (docs/qa/QA.md, раздел «Сторонние
// программы»): документы чертежей из каталога (examples/gearbox) -> DXF и SVG каждого листа и
// PDF всех листов одним файлом. Файлы затем читают независимые программы (tests/qa/check_export_interop.py).
//   qa_export_sheets <каталог с *.bcdrw.json и моделями> <каталог вывода>
#include <bendcore/drawing_v2/drawing_document.hpp>
#include <bendcore/drawing_v2/export.hpp>
#include <bendcore/drawing_v2/truetype_font.hpp>
#include <bendcore/drawing_v2/view_cache.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace dd = bendcore::drawing_v2;
namespace dc = bendcore::drawing_v2::document;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: qa_export_sheets <documents dir> <output dir>\n");
        return 2;
    }
    const fs::path in = argv[1], out = argv[2];
    fs::create_directories(out);

    std::unique_ptr<dd::TrueTypeFont> font;
    if (auto p = dd::findSystemFont(); p.ok())
        if (auto f = dd::TrueTypeFont::loadFile(p.value()); f.ok()) font = std::make_unique<dd::TrueTypeFont>(std::move(f).value());

    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(in))
        if (e.path().string().ends_with(".bcdrw.json")) files.push_back(e.path());
    std::sort(files.begin(), files.end());
    if (files.empty()) {
        std::fprintf(stderr, "no .bcdrw.json files in %s\n", in.string().c_str());
        return 2;
    }

    dd::views::ViewCache cache(64, 2);
    std::vector<dd::Drawing> allSheets;
    for (const fs::path& f : files) {
        auto d = dc::DrawingDocument::loadFile(f.string());
        if (!d.ok()) { std::fprintf(stderr, "%s: %s\n", f.string().c_str(), d.error().message.c_str()); return 1; }
        auto up = d.value().update(dc::fileModelLoader(in.string()), cache);
        if (!up.ok()) { std::fprintf(stderr, "%s update: %s\n", f.string().c_str(), up.error().message.c_str()); return 1; }
        auto sheets = d.value().render(font.get());
        if (!sheets.ok()) { std::fprintf(stderr, "%s render: %s\n", f.string().c_str(), sheets.error().message.c_str()); return 1; }
        std::string base = f.filename().string();
        base.resize(base.size() - std::string(".bcdrw.json").size());
        for (std::size_t i = 0; i < sheets.value().size(); ++i) {
            const std::string stem = (out / (base + "_S" + std::to_string(i + 1))).string();
            auto dxf = dd::writeDxf(sheets.value()[i]);
            auto svg = dd::writeSvg(sheets.value()[i]);
            if (!dxf.ok() || !svg.ok()) { std::fprintf(stderr, "%s: export failed\n", base.c_str()); return 1; }
            if (!dd::saveToFile(stem + ".dxf", dxf.value()).ok() || !dd::saveToFile(stem + ".svg", svg.value()).ok()) return 1;
        }
        for (auto& s : sheets.value()) allSheets.push_back(std::move(s));
    }
    std::vector<const dd::Drawing*> pages;
    for (const auto& s : allSheets) pages.push_back(&s);
    dd::PdfOptions po;
    po.font = font.get();
    auto pdf = dd::writePdfPages(pages, po);
    if (!pdf.ok() || !dd::saveToFile((out / "kit.pdf").string(), pdf.value()).ok()) { std::fprintf(stderr, "PDF failed\n"); return 1; }
    std::printf("sheets: %zu\n", allSheets.size());
    return 0;
}
