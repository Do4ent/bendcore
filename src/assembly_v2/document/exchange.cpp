// Обмен документа сборки: XCAF/STEP (bendcore_kernel_xcaf) и загрузка деталей из файлов
// (docs/assembly/ASSEMBLY_DOCUMENT.md, разделы 2 и 9).

#include <bendcore/assembly_v2/frames.hpp>
#include <bendcore/assembly_v2/assembly_document.hpp>

#include <bendcore/kernel/brep_io.hpp>
#include <bendcore/kernel/material.hpp>
#include <bendcore/kernel/step_io.hpp>
#include <bendcore/modeling/part_document.hpp>
#include <bendcore/modeling/pmi_export.hpp>

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <Standard_Failure.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

namespace bendcore::assembly_v2 {

using kernel::Error;
using kernel::ErrorCode;
using kernel::Result;

TopLoc_Location toLocation(const Transform& t) {
    gp_Trsf trsf;
    const Quat q = t.rotation.normalized();
    trsf.SetTransformation(gp_Quaternion(q.x(), q.y(), q.z(), q.w()),
                           gp_Vec(t.position.x(), t.position.y(), t.position.z()));
    return TopLoc_Location(trsf);
}

Result<Transform> fromLocation(const TopLoc_Location& location) {
    const gp_Trsf trsf = location.Transformation();
    if (std::abs(trsf.ScaleFactor() - 1.0) > 1e-9 || trsf.IsNegative())
        return Error{ErrorCode::Unsupported, "placement with scale or mirror is not a rigid motion"};
    const gp_Quaternion q = trsf.GetRotation();
    const gp_XYZ p = trsf.TranslationPart();
    Transform t;
    t.rotation = Quat(q.W(), q.X(), q.Y(), q.Z()).normalized();
    t.position = Vec3(p.X(), p.Y(), p.Z());
    return t;
}

// ---------------------------------------------------------------- PMI of parts

namespace {

double volumeOf(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

// Size of an element: area of a face, length of an edge, 0 for a vertex.
double sizeOf(const TopoDS_Shape& element) {
    GProp_GProps props;
    if (element.ShapeType() == TopAbs_FACE) BRepGProp::SurfaceProperties(element, props);
    else if (element.ShapeType() == TopAbs_EDGE) BRepGProp::LinearProperties(element, props);
    else return 0.0;
    return props.Mass();
}

bool close(double a, double b) { return std::abs(a - b) <= 1e-7 * std::max({1.0, std::abs(a), std::abs(b)}); }

// Nominal dimensions of the saved measurements of a part, in the element numbering of the shape the
// assembly holds. The measurements were found on the final shape of a part document rebuilt here; they
// are valid for `shape` only when that rebuild is the same body (the element numbering follows the
// structure of the shape), which is checked by the counts of the elements, the volume and the size of
// every element a dimension refers to. Otherwise the part goes without PMI and `warning` says why.
kernel::PmiData partPmi(const modeling::PartDocument& document, const std::string& name, const TopoDS_Shape& shape,
                        std::vector<std::string>& warnings) {
    kernel::PmiData none;
    const modeling::NamedShape named = document.finalShape();
    if (named.isNull()) return none;
    const std::vector<modeling::MeasurementInfo> measurements = document.measurements();
    const auto isDimension = [](const modeling::MeasurementInfo& m) {
        return !m.dangling && m.saved.type != modeling::MeasurementType::Area;
    };
    if (std::none_of(measurements.begin(), measurements.end(), isDimension)) {
        for (const modeling::MeasurementInfo& m : measurements)
            if (m.dangling) warnings.push_back("part '" + name + "': " + m.saved.id + " is dangling (" + m.reason + "), not written");
        return none;
    }
    auto own = kernel::TopologyIndex::build(kernel::Shape(shape));
    auto rebuilt = kernel::TopologyIndex::build(kernel::Shape(named.shape()));
    if (!own || !rebuilt) {
        warnings.push_back("part '" + name + "': PMI not written, the topology of the part cannot be indexed");
        return none;
    }
    const auto& a = own.value();
    const auto& b = rebuilt.value();
    if (a.faces().size() != b.faces().size() || a.edges().size() != b.edges().size() ||
        a.vertices().size() != b.vertices().size() || !close(volumeOf(shape), volumeOf(named.shape()))) {
        warnings.push_back("part '" + name + "': PMI not written, the part in the assembly is not the body its measurements were made on");
        return none;
    }
    std::vector<std::string> skipped;
    auto dimensions = modeling::pmiDimensionsOf(measurements, named, b, &skipped, true, "measurement");
    if (!dimensions) {
        warnings.push_back("part '" + name + "': PMI not written: " + dimensions.error().message);
        return none;
    }
    for (const kernel::PmiDimension& d : dimensions.value()) {
        for (const kernel::PmiElement& e : d.elements) {
            const auto element = [&](const kernel::TopologyIndex& t) -> TopoDS_Shape {
                if (e.kind == kernel::PmiElementKind::Face) return t.faces().at(e.index).face;
                if (e.kind == kernel::PmiElementKind::Edge) return t.edges().at(e.index).edge;
                return t.vertices().at(e.index).vertex;
            };
            const TopoDS_Shape x = element(a), y = element(b);
            if (!close(sizeOf(x), sizeOf(y))) {
                warnings.push_back("part '" + name + "': PMI not written, an element of a dimension differs in the assembly body");
                return none;
            }
        }
    }
    for (const std::string& w : skipped) warnings.push_back("part '" + name + "': " + w);
    kernel::PmiData pmi;
    pmi.dimensions = std::move(dimensions).value();
    return pmi;
}

}  // namespace

// ---------------------------------------------------------------- XCAF

Result<kernel::AssemblyDocument> AssemblyDocument::toXcaf(std::vector<std::vector<OccurrencePath>>* pathsOut, PmiExport* pmi) const {
    // Только достижимые от корня определения, в порядке обхода в глубину.
    std::map<DefinitionId, std::size_t> index;
    std::vector<DefinitionId> order;
    std::function<void(DefinitionId)> visit = [&](DefinitionId id) {
        if (index.count(id)) return;
        index[id] = order.size();
        order.push_back(id);
        for (const Occurrence& o : definitions_[id].occurrences)
            if (!o.suppressed && !definitions_[o.definition].skeleton) visit(o.definition);
    };
    visit(root());
    kernel::AssemblyDocument out;
    std::vector<kernel::AssemblyDefinition> flexibleDefinitions;  // прототипы гибких вхождений
    // For the assembly features: the occurrence path (relative to the definition) of every component.
    std::vector<std::vector<OccurrencePath>> componentPaths, flexiblePaths;
    for (DefinitionId id : order) {
        std::vector<OccurrencePath> paths;
        const Definition& d = geom(id);
        kernel::AssemblyDefinition x;
        x.kind = d.kind == DefinitionKind::Part ? kernel::DefinitionKind::Part : kernel::DefinitionKind::Assembly;
        x.name = d.name;
        x.color = d.color;
        // Обозначение — PRODUCT id (пустое: id = имя), наименование — PRODUCT description.
        if (!d.properties.designation.empty()) x.productId = d.properties.designation;
        x.description = d.properties.name;
        if (d.kind == DefinitionKind::Part) {
            if (d.shape.IsNull())
                return Error{ErrorCode::InvalidInput, "part '" + d.name + "' has no geometry: " + d.loadError};
            x.shape = kernel::Shape(d.shape);
            x.faceColors = d.faceColors;
            if (pmi && d.partDocument && !d.skeleton) {
                auto part = partDocumentOf(id);
                if (part) x.pmi = partPmi(part.value(), d.name, d.shape, pmi->warnings);
                else pmi->warnings.push_back("part '" + d.name + "': PMI not written: " + part.error().message);
            }
        }
        for (const Occurrence& o : d.occurrences) {
            // A skeleton is reference geometry, not a component of the product.
            if (o.suppressed || definitions_[o.definition].skeleton) continue;
            kernel::AssemblyComponent c;
            c.name = o.name;
            if (!o.designation.empty()) c.referenceDesignator = o.designation;
            c.definition = index.at(o.definition);
            if (o.flexible && id == root()) {
                // Гибкая подсборка: у вхождения свои положения деталей, поэтому оно пишется своим
                // прототипом — плоским составом деталей в СК вхождения.
                auto comps = flexibleComponents(o.id);
                if (!comps) return comps.error();
                kernel::AssemblyDefinition flat;
                flat.kind = kernel::DefinitionKind::Assembly;
                flat.name = definitions_[o.definition].name;
                flat.color = definitions_[o.definition].color;
                if (!definitions_[o.definition].properties.designation.empty())
                    flat.productId = definitions_[o.definition].properties.designation;
                flat.description = definitions_[o.definition].properties.name;
                std::vector<OccurrencePath> flatPaths;
                for (const auto& [path, pose] : comps.value()) {
                    const Occurrence* leaf = findOccurrence(path.back());
                    if (definitions_[leaf->definition].skeleton) continue;
                    kernel::AssemblyComponent lc;
                    lc.name = leaf->name;
                    if (!leaf->designation.empty()) lc.referenceDesignator = leaf->designation;
                    lc.definition = index.at(leaf->definition);
                    lc.location = toLocation(pose.placement);
                    lc.color = leaf->color;
                    flat.components.push_back(std::move(lc));
                    // The path of a flexible component starts with the occurrence itself.
                    flatPaths.push_back(OccurrencePath(path.begin() + 1, path.end()));
                }
                flexiblePaths.push_back(std::move(flatPaths));
                c.definition = order.size() + flexibleDefinitions.size();
                flexibleDefinitions.push_back(std::move(flat));
            }
            c.location = toLocation(o.placement);
            c.color = o.color;
            x.components.push_back(std::move(c));
            paths.push_back({o.id});
        }
        out.definitions.push_back(std::move(x));
        componentPaths.push_back(std::move(paths));
    }
    for (kernel::AssemblyDefinition& f : flexibleDefinitions) out.definitions.push_back(std::move(f));
    for (std::vector<OccurrencePath>& f : flexiblePaths) componentPaths.push_back(std::move(f));
    out.roots = {0};
    // Assembly features: a machined component gets its own prototypes along its path.
    auto machined = machinedParts();
    if (!machined) return machined.error();
    if (!machined.value().empty()) {
        std::map<OccurrencePath, const MachinedPart*> byPath;
        for (const MachinedPart& m : machined.value()) byPath[m.path] = &m;
        std::function<std::size_t(std::size_t, const OccurrencePath&)> own = [&](std::size_t index, const OccurrencePath& prefix) {
            if (out.definitions[index].kind == kernel::DefinitionKind::Part) {
                const auto it = byPath.find(prefix);
                if (it == byPath.end()) return index;
                kernel::AssemblyDefinition copy = out.definitions[index];
                copy.shape = kernel::Shape(it->second->shape);
                copy.faceColors.clear();  // the faces of the machined body are not those of the part
                if (!copy.pmi.empty() && pmi) {
                    pmi->warnings.push_back("part '" + copy.name + "': PMI not written, the component is machined by an assembly feature");
                }
                copy.pmi = {};  // the elements of the dimensions belong to the body before machining
                out.definitions.push_back(std::move(copy));
                return out.definitions.size() - 1;
            }
            kernel::AssemblyDefinition copy = out.definitions[index];
            const std::vector<OccurrencePath> relative = componentPaths.at(index);
            bool changed = false;
            for (std::size_t k = 0; k < copy.components.size(); ++k) {
                OccurrencePath path = prefix;
                path.insert(path.end(), relative[k].begin(), relative[k].end());
                const std::size_t child = own(copy.components[k].definition, path);
                changed = changed || child != copy.components[k].definition;
                copy.components[k].definition = child;
            }
            if (!changed) return index;
            out.definitions.push_back(std::move(copy));
            componentPaths.resize(out.definitions.size());
            componentPaths.back() = relative;
            return out.definitions.size() - 1;
        };
        const std::size_t top = own(0, {});
        // Drop the prototypes that nothing uses now (every instance has its own machined copy).
        std::vector<std::size_t> index(out.definitions.size(), out.definitions.size());
        std::vector<kernel::AssemblyDefinition> used;
        std::function<std::size_t(std::size_t)> keep = [&](std::size_t i) {
            if (index[i] != out.definitions.size()) return index[i];
            const std::size_t at = used.size();
            index[i] = at;
            used.push_back(out.definitions[i]);
            for (std::size_t k = 0; k < out.definitions[i].components.size(); ++k) {
                const std::size_t child = keep(out.definitions[i].components[k].definition);
                used[at].components[k].definition = child;
            }
            return at;
        };
        keep(top);
        out.definitions = std::move(used);
        out.roots = {0};
        std::vector<std::vector<OccurrencePath>> kept(out.definitions.size());
        for (std::size_t i = 0; i < index.size(); ++i) {
            if (index[i] < kept.size() && i < componentPaths.size()) kept[index[i]] = componentPaths[i];
        }
        componentPaths = std::move(kept);
    }
    if (pathsOut) *pathsOut = std::move(componentPaths);
    return out;
}

Result<AssemblyDocument> AssemblyDocument::fromXcaf(const kernel::AssemblyDocument& x) {
    if (auto check = kernel::flattenAssembly(x); !check) return check.error();
    const bool singleAssemblyRoot =
        x.roots.size() == 1 && x.definitions[x.roots[0]].kind == kernel::DefinitionKind::Assembly;
    AssemblyDocument doc(singleAssemblyRoot ? x.definitions[x.roots[0]].name : std::string("Assembly"));
    // PRODUCT id, совпадающий с именем, — умолчание OCCT и многих систем, а не обозначение.
    auto propertiesOf = [](const kernel::AssemblyDefinition& d) {
        PartProperties p;
        if (d.productId && *d.productId != d.name) p.designation = *d.productId;
        p.name = d.description;
        return p;
    };
    if (singleAssemblyRoot) {
        doc.definitions_[0].color = x.definitions[x.roots[0]].color;
        doc.definitions_[0].properties = propertiesOf(x.definitions[x.roots[0]]);
    }
    std::vector<DefinitionId> map(x.definitions.size(), 0);
    for (std::size_t i = 0; i < x.definitions.size(); ++i) {
        const kernel::AssemblyDefinition& d = x.definitions[i];
        if (singleAssemblyRoot && i == x.roots[0]) {
            map[i] = doc.root();
            continue;
        }
        if (d.kind == kernel::DefinitionKind::Part) {
            // Форма, как её хранит файл сборки: импорт и его повтор дают один текст документа.
            auto shape = canonicalPartShape(d.shape.occt());
            if (!shape) return Error{shape.error().code, "part '" + d.name + "': " + shape.error().message};
            auto id = doc.addPart(d.name, PartData{shape.value(), nullptr});
            if (!id) return Error{id.error().code, "part '" + d.name + "': " + id.error().message};
            map[i] = id.value();
            doc.definitions_[map[i]].faceColors = d.faceColors;
            for (const kernel::PmiDimension& dim : d.pmi.dimensions)
                doc.definitions_[map[i]].importedDimensions.push_back({dim.type, dim.value, dim.tolerance});
        } else {
            map[i] = doc.addSubassembly(d.name).value();
        }
        doc.definitions_[map[i]].color = d.color;
        doc.definitions_[map[i]].properties = propertiesOf(d);
    }
    for (std::size_t i = 0; i < x.definitions.size(); ++i) {
        const kernel::AssemblyDefinition& d = x.definitions[i];
        if (d.kind != kernel::DefinitionKind::Assembly) continue;
        for (const kernel::AssemblyComponent& c : d.components) {
            auto t = fromLocation(c.location);
            if (!t) return Error{t.error().code, "component '" + c.name + "': " + t.error().message};
            auto id = doc.addOccurrence(map[c.definition], t.value(), c.name, map[i]);
            if (!id) return id.error();
            doc.findOccurrenceMutable(id.value())->color = c.color;
            doc.findOccurrenceMutable(id.value())->designation = c.referenceDesignator.value_or(std::string());
        }
    }
    if (!singleAssemblyRoot) {
        for (std::size_t r : x.roots) {
            auto id = doc.addOccurrence(map[r], Transform::identity(), x.definitions[r].name);
            if (!id) return id.error();
        }
    }
    return doc;
}

Result<std::string> AssemblyDocument::exportStep(const kernel::AssemblyWriteOptions& options) const {
    auto x = toXcaf();
    if (!x) return x.error();
    return kernel::writeStepAssembly(x.value(), options);
}

Result<AssemblyDocument> AssemblyDocument::importStep(std::string_view step) {
    auto x = kernel::readStepAssembly(step);
    if (!x) return x.error();
    return fromXcaf(x.value());
}

// ---------------------------------------------------------------- источники деталей

namespace {

// Свойства документа детали с активным исполнением (PartDocument::effectiveProperties);
// nullopt — документ не задаёт ни одного свойства.
std::optional<PartProperties> documentProperties(const modeling::PartDocument& document) {
    const modeling::ConfigurationProperties e = document.effectiveProperties();
    PartProperties p;
    p.designation = e.designation;
    p.name = e.name;
    p.density = e.density;
    p.note = document.properties().note;
    // «custom» — плотность задана вручную (страница детали): материала-наименования нет.
    // Материал библиотеки (по id или наименованию) без плотности в файле — плотность библиотеки.
    if (!e.material.empty() && e.material != "custom") {
        p.material = e.material;  // материал не из библиотеки — как записан
        if (const kernel::Material* m = kernel::findMaterial(e.material)) {
            p.material = kernel::materialTitle(e.material);
            if (!p.density) p.density = m->density;
        }
    }
    if (p.designation.empty() && p.name.empty() && p.material.empty() && !p.density && p.note.empty()) return std::nullopt;
    return p;
}

}  // namespace

Result<PartData> partDataFromDocument(const modeling::PartDocument& document) {
    modeling::NamedShape named = document.finalShape();
    bool skeleton = false;
    if (named.isNull()) {
        auto reference = document.referenceGeometry();
        if (!reference) return Error{ErrorCode::InvalidInput, "part document has no valid shape"};
        named = std::move(reference).value();
        skeleton = true;
    }
    PartData data;
    data.skeleton = skeleton;
    data.shape = named.shape();
    data.elementMap = std::make_shared<const modeling::NamedShape>(std::move(named));
    data.properties = documentProperties(document);
    auto stock = frames::stockOfPart(document);
    if (!stock) return stock.error();
    data.stock = std::move(stock).value();
    for (const modeling::MateReferenceInfo& r : document.mateReferences()) {
        if (r.dangling) continue;
        PartMateReference ref;
        ref.name = r.saved.name;
        ref.kind = r.saved.element.kind;
        ref.index = static_cast<std::uint32_t>(r.index);
        ref.use = r.saved.use == modeling::MateReferenceUse::Axis    ? EntityUse::Axis
                  : r.saved.use == modeling::MateReferenceUse::Point ? EntityUse::Point
                                                                     : EntityUse::Auto;
        data.mateReferences.push_back(std::move(ref));
    }
    if (skeleton) {
        // A skeleton has no other source of geometry: the document travels with the data.
        auto text = document.toJson();
        if (!text) return text.error();
        data.document = std::make_shared<const std::string>(text.value());
    }
    // Массивы операций: построенные узлы с копиями (FeatureInfo::copies) — для массивов
    // компонентов «по массиву детали» (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 5).
    for (const std::string& id : document.featureIds()) {
        auto f = document.feature(id);
        if (!f || f.value().copies.empty()) continue;
        if (f.value().state != modeling::FeatureState::Ok && f.value().state != modeling::FeatureState::Warning) continue;
        const modeling::FeatureInfo& info = f.value();
        PartFeaturePattern p;
        p.feature = info.id;
        p.label = info.label;
        p.type = info.type;
        // Ключи копий: линейный — «i,j» (порядок копий: j внешний, i внутренний, без (0, 0)),
        // круговой — «k».
        const bool linear = info.type == "LinearPattern" || info.type == "BodyLinearPattern";
        int count1 = 0;
        if (linear) {
            auto it = info.values.find("count1");
            count1 = it == info.values.end() ? 0 : static_cast<int>(std::llround(it->second));
        }
        for (std::size_t k = 0; k < info.copies.size(); ++k) {
            const gp_Trsf& t = info.copies[k];
            const gp_XYZ v = t.TranslationPart();
            const gp_Quaternion q = t.GetRotation();
            Transform tr;
            tr.position = Vec3(v.X(), v.Y(), v.Z());
            tr.rotation = Quat(q.W(), q.X(), q.Y(), q.Z());
            tr.rotation.normalize();
            p.transforms.push_back(tr);
            if (linear && count1 > 0) {
                const std::size_t n = k + 1;  // индекс в полном ряду с исходным
                p.keys.push_back(std::to_string(n % static_cast<std::size_t>(count1)) + "," +
                                 std::to_string(n / static_cast<std::size_t>(count1)));
            } else {
                p.keys.push_back(std::to_string(k + 1));
            }
        }
        data.patterns.push_back(std::move(p));
    }
    return data;
}

Result<PartData> partDataFromDocument(modeling::PartDocument& document, const std::string& configuration) {
    if (!configuration.empty() && !document.configurationTable().rowOf(configuration)) {
        return Error{ErrorCode::InvalidInput, "the part has no configuration '" + configuration + "'"};
    }
    if (document.activeConfiguration() != configuration) {
        if (auto st = document.activateConfiguration(configuration); !st) return st.error();
    }
    const modeling::RebuildReport report = document.rebuild();
    if (!report.failed.empty()) {
        std::string why;
        for (const std::string& id : report.failed) {
            auto f = document.feature(id);
            why += (why.empty() ? "" : "; ") + std::string("feature '") + id + "'";
            if (f && !f.value().messages.empty()) why += ": " + f.value().messages.front();
        }
        return Error{ErrorCode::InvalidInput, "configuration '" + (configuration.empty() ? std::string("<base>") : configuration) +
                                                  "' does not build: " + why};
    }
    return partDataFromDocument(static_cast<const modeling::PartDocument&>(document));
}

kernel::AssemblyDocument partStepDocument(const modeling::PartDocument& document, const std::string& fallbackName) {
    kernel::AssemblyDocument x;
    const modeling::NamedShape named = document.finalShape();
    const modeling::ConfigurationProperties p = document.effectiveProperties();
    kernel::AssemblyDefinition def;
    def.kind = kernel::DefinitionKind::Part;
    // PRODUCT name — наименование (иначе обозначение, иначе имя файла), id — обозначение,
    // description — наименование (как у деталей сборки, раздел 9).
    def.name = !p.name.empty() ? p.name : !p.designation.empty() ? p.designation
                                       : fallbackName.empty() ? std::string("Part") : fallbackName;
    if (!p.designation.empty()) def.productId = p.designation;
    def.description = p.name;
    if (!named.isNull()) def.shape = kernel::Shape(named.shape());
    x.definitions.push_back(std::move(def));
    x.roots = {0};
    return x;
}

std::string configurationSource(const std::string& path, const std::string& configuration) {
    return configuration.empty() ? path : path + "#" + configuration;
}

std::pair<std::string, std::string> splitConfigurationSource(const std::string& source) {
    const auto hash = source.rfind('#');
    if (hash == std::string::npos) return {source, {}};
    return {source.substr(0, hash), source.substr(hash + 1)};
}

PartResolver filePartResolver(std::shared_ptr<const modeling::FeatureRegistry> registry, std::string baseDirectory) {
    return [registry = std::move(registry), base = std::move(baseDirectory)](const std::string& fullSource)
               -> Result<PartData> {
        const auto [source, configuration] = splitConfigurationSource(fullSource);
        std::filesystem::path path(source);
        if (path.is_relative() && !base.empty()) path = std::filesystem::path(base) / path;
        std::ifstream in(path, std::ios::binary);
        if (!in) return Error{ErrorCode::IoError, "cannot open '" + path.string() + "'"};
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in.bad()) return Error{ErrorCode::IoError, "cannot read '" + path.string() + "'"};
        const std::uint64_t hash = sourceTextHash(text);
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
        try {
            if (ext == ".json") {
                if (!registry) return Error{ErrorCode::InvalidInput, "no feature registry for part documents"};
                auto doc = modeling::PartDocument::fromJson(text, registry);
                if (!doc) return doc.error();
                auto data = configuration.empty() ? partDataFromDocument(doc.value())
                                                  : partDataFromDocument(doc.value(), configuration);
                if (data) {
                    // The text of the document: the part can be edited in context and written back (docs/assembly/IN_CONTEXT.md).
                    if (configuration.empty()) data.value().document = std::make_shared<const std::string>(text);
                    data.value().sourceHash = hash;
                }
                return data;
            }
            if (!configuration.empty()) {
                return Error{ErrorCode::InvalidInput, "configuration '" + configuration + "' needs a part document (.json), not '" +
                                                          ext + "'"};
            }
            if (ext == ".step" || ext == ".stp") {
                auto s = kernel::readStep(text);
                if (!s) return s.error();
                PartData data{s.value().occt(), nullptr};
                data.sourceHash = hash;
                return data;
            }
            if (ext == ".brep") {
                const bool isText = text.rfind("DBRep_DrawableShape", 0) == 0 || text.rfind("CASCADE Topology", 0) == 0;
                auto s = isText ? kernel::readBrepText(text)
                                : kernel::readBrepBinary(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
                if (!s) return s.error();
                PartData data{s.value().occt(), nullptr};
                data.sourceHash = hash;
                return data;
            }
        } catch (const Standard_Failure& e) {
            return Error{ErrorCode::OperationFailed, std::string("OCCT exception while loading part: ") + e.what()};
        }
        return Error{ErrorCode::Unsupported, "unsupported part file type '" + ext + "' (expected .json, .step, .stp, .brep)"};
    };
}

}  // namespace bendcore::assembly_v2
