#pragma once

// Комплекты чертежей эталонных деталей (docs/modeling/REFERENCE_PARTS.md, №4–26): общая часть.
// Деталь строится документом детали теми же построителями, что и в тесте модели
// (tests/modeling/reference_parts_phase1.cpp, reference_parts_phase2.cpp — одна копия на оба
// теста). Комплект — лист (главный вид, вид сверху, вид слева, изометрия, разрез), размеры,
// знаки шероховатости, основная надпись, технические требования, экспорт PDF/DXF/SVG; runKit
// выполняет проверки комплекта (docs/drawing/DRAWING_DOCUMENT.md, «Комплекты эталонных деталей»).

#include "test_drawing_document_support.hpp"

#include "../modeling/reference_parts.hpp"

#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kittest {

using namespace ddtest;
using bendcore::modeling::ElementKind;
using bendcore::modeling::PartDocument;
using bendcore::modeling::refparts::ReferencePart;
using bendcore::modeling::refparts::Values;
using annotations::AnchorKind;
using annotations::DimensionType;

constexpr double kPiKit = 3.14159265358979323846;

// Деталь реестра эталонных деталей по имени (ReferencePart::name); пустое имя в результате —
// деталь не найдена.
ReferencePart referencePart(const std::string& name);

// Документ детали с базовыми значениями параметров, построенный.
std::unique_ptr<PartDocument> instantiate(const ReferencePart& part);

// Значение размера: параметр модели или выражение из параметров.
struct Expected {
    std::string id;
    std::function<double(const Values&)> value;
    bool linear = false;  // проверять длину размерной линии
    bool horizontal = false;
};

Expected param(const std::string& id, const std::string& name, bool linear = false, bool horizontal = false);

// Знак шероховатости на обработанной поверхности: ребро (его изображение на виде) ищется по
// геометрии независимо от карты имён модели.
struct Rough {
    std::string id;
    std::string view;
    std::function<std::optional<std::uint32_t>(const ModelSnapshot&)> edge;
    std::string value;  // «1,6» (Ra, мкм)
    double at = 0.5;    // положение вершины знака вдоль линии
};

struct KitCase {
    std::string base;  // имя файлов комплекта
    ReferencePart part;
    ModelProperties props;
    Vec3 size;  // габарит детали по X, Y, Z (мм) при базовых параметрах
    std::function<Vec3(const Values&)> sizeOf;  // габарит при изменённых параметрах (необязательно)
    // Разрез: направление к наблюдателю, «вправо», точка плоскости, вид с обозначением.
    struct Section {
        Vec3 toward, right, point;
        std::string markView;
    };
    std::optional<Section> section;
    std::function<void(SheetDef&, const ModelSnapshot&)> annotate;
    std::vector<Expected> expected;
    std::vector<Rough> rough;              // шероховатость обработанных поверхностей (ГОСТ 2.309)
    // Дополнительные проверки вычисленного листа и DXF комплекта (необязательно).
    std::function<void(const ComputedSheet&, const DxfContent&)> extra;
    std::map<std::string, double> change;  // изменение параметров модели
    std::vector<std::string> changedIds;   // размеры, значения которых меняются
};

// Привязки размеров по геометрии модели.
annotations::Anchor vtx(const ModelSnapshot& m, Vec3 p, double tol = 1e-6);
annotations::Anchor circ(const ModelSnapshot& m, Vec3 c, double r, AnchorKind k = AnchorKind::Center);
annotations::Anchor onSection(const ModelSnapshot& m, ElementKind kind, std::optional<std::uint32_t> face, Point2 at);
// Плоская грань с нормалью ±n, содержащая точку p (единственная).
std::optional<std::uint32_t> planeFace(const ModelSnapshot& m, Vec3 p, Vec3 n, double tol = 1e-6);
// Цилиндрическая грань радиуса r, содержащая точку p.
std::optional<std::uint32_t> cylinderFaceAt(const ModelSnapshot& m, double r, Vec3 p, double tol = 1e-6);
void diameter(SheetDef& s, const std::string& id, const std::string& view, annotations::Anchor a, double angle);

// Знаки шероховатости листа по списку rough (ребро — по геометрии модели); в edges — индексы рёбер
// модели. Результат — пустая строка или причина ошибки.
std::string addRoughness(SheetDef& s, const ModelSnapshot& m, const std::vector<Rough>& rough, std::vector<std::uint32_t>& edges);
// Проверка знаков шероховатости вычисленного листа: все построены; вершина знака (или конец линии-
// выноски) лежит на изображении ребра модели — видимой линии вида (по геометрии листа, независимо от
// кода размещения); линии и тексты «Ra …» знаков и знака «остальное» (Ra 6,3) есть в DXF листа.
void checkRoughnessSigns(const std::string& base, const ComputedSheet& cs, const std::vector<Rough>& rough,
                         const std::vector<std::uint32_t>& edges, const DxfContent& dxf);

// Полный комплект: построение детали и чертежа, проверки, экспорт, изменение параметра.
void runKit(KitCase c);

}  // namespace kittest
