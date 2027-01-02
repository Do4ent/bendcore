// Снимки модели для документа чертежа: деталь (итоговое тело документа детали с картой имён) и
// сборка (компаунд деталей развёртки с принадлежностью рёбер определениям), загрузка по пути.
// docs/drawing/DRAWING_DOCUMENT.md, раздел «Модель».

#include <bendcore/assembly_v2/occt_entities.hpp>
#include <bendcore/assembly_v2/bom.hpp>
#include <bendcore/drawing_v2/drawing_document.hpp>
#ifdef BENDCORE_DRAWING_WITH_FASTENERS
#include <bendcore/assembly_v2/fasteners.hpp>
#endif
#include <bendcore/kernel/material.hpp>
#include <bendcore/modeling/part_features.hpp>

#include "model_items.hpp"

#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>

#include <cstdio>
#include <map>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace bendcore::drawing_v2::document {

namespace {

Error invalid(std::string message) { return Error{ErrorCode::InvalidInput, std::move(message)}; }

Result<std::string> readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return Error{ErrorCode::IoError, "cannot open '" + path + "'"};
    std::ostringstream s;
    s << in.rdbuf();
    if (!in.good() && !in.eof()) return Error{ErrorCode::IoError, "cannot read '" + path + "'"};
    return s.str();
}

}  // namespace

const char* toString(ModelKind kind) noexcept { return kind == ModelKind::Part ? "part" : "assembly"; }

std::string hashHex(std::uint64_t hash) {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(hash));
    return buf;
}

views::HatchMaterial hatchMaterialOf(std::string_view material) {
    if (const kernel::Material* found = kernel::findMaterial(material)) {
        const kernel::Material& m = *found;
        // PMMA — органическое стекло: «стекло и другие светопрозрачные материалы» (ГОСТ 2.306, п. 7).
        if (m.id == "plastic_pmma") return views::HatchMaterial::Glass;
        switch (m.category) {
            case kernel::MaterialCategory::Steel:
            case kernel::MaterialCategory::StainlessSteel:
            case kernel::MaterialCategory::Aluminum:
            case kernel::MaterialCategory::Titanium: return views::HatchMaterial::Metal;
            case kernel::MaterialCategory::Plastic: return views::HatchMaterial::NonMetal;
            case kernel::MaterialCategory::Other: break;
        }
    }
    return views::hatchMaterialByName(material);
}

ModelProperties titleProperties(const ModelProperties& link, const std::optional<ModelProperties>& doc) {
    ModelProperties p = link;
    // Материал чертежа из библиотеки (id или наименование) без плотности — плотность библиотеки.
    auto libraryDensity = [](ModelProperties& q) {
        if (q.density || q.material.empty()) return;
        if (const kernel::Material* m = kernel::findMaterial(q.material)) {
            q.material = kernel::materialTitle(q.material);
            q.density = m->density;
        }
    };
    if (!doc) {
        libraryDensity(p);
        return p;
    }
    auto take = [](std::string& to, const std::string& from) {
        if (!from.empty()) to = from;
    };
    take(p.designation, doc->designation);
    take(p.name, doc->name);
    take(p.material, doc->material);
    take(p.developer, doc->developer);
    take(p.organization, doc->organization);
    if (doc->density) p.density = doc->density;
    libraryDensity(p);
    return p;
}

namespace {

// Свойства документа детали для основной надписи; nullopt — документ их не задаёт.
std::optional<ModelProperties> partDocumentProperties(const modeling::PartDocument& document) {
    const modeling::ConfigurationProperties e = document.effectiveProperties();
    ModelProperties p;
    p.designation = e.designation;
    p.name = e.name;
    p.density = e.density;
    p.developer = document.properties().developer;
    p.organization = document.properties().organization;
    // «custom» — плотность, заданная вручную на странице детали: наименования материала нет.
    // Материал библиотеки (по id или наименованию) без плотности в файле — плотность библиотеки.
    if (!e.material.empty() && e.material != "custom") {
        p.material = e.material;
        if (const kernel::Material* m = kernel::findMaterial(e.material)) {
            p.material = kernel::materialTitle(e.material);
            if (!p.density) p.density = m->density;
        }
    }
    if (p.designation.empty() && p.name.empty() && p.material.empty() && !p.density && p.developer.empty() &&
        p.organization.empty())
        return std::nullopt;
    return p;
}

annotations::RefKind refKindOf(modeling::ElementKind k) {
    return k == modeling::ElementKind::Face ? annotations::RefKind::Face
           : k == modeling::ElementKind::Edge ? annotations::RefKind::Edge
                                              : annotations::RefKind::Vertex;
}

ModelMeasurement measurementHead(const std::string& id, const std::string& label, modeling::MeasurementType type,
                                 bool dangling, const std::string& reason, double value, const std::string& unit,
                                 const std::vector<kernel::Point3>& points, double diameter) {
    ModelMeasurement m;
    m.id = id;
    m.label = label;
    m.type = type;
    m.dangling = dangling;
    m.reason = reason;
    m.value = value;
    m.unit = unit;
    m.points = points;
    m.diameter = diameter;
    return m;
}

// Измерения документа детали. Элементы — индексы итоговой формы; если виды строятся по условной
// форме зубчатых венцов (другая топология), ссылки разрешаются в ней заново (имя → история →
// сигнатура).
std::vector<ModelMeasurement> partMeasurements(const modeling::PartDocument& document, const modeling::NamedShape& shown,
                                               bool conventional) {
    std::vector<ModelMeasurement> out;
    for (const modeling::MeasurementInfo& i : document.measurements()) {
        ModelMeasurement m = measurementHead(i.saved.id, i.saved.label, i.saved.type, i.dangling, i.reason, i.value,
                                             i.unit, i.points, i.diameter);
        if (!m.dangling) {
            std::vector<std::pair<const modeling::TopoReference*, std::size_t>> refs{{&i.saved.a, i.indexA}};
            if (i.saved.b) refs.push_back({&*i.saved.b, i.indexB});
            for (const auto& [ref, index] : refs) {
                std::size_t at = index;
                if (conventional) {
                    const modeling::Resolution r = modeling::resolveReference(*ref, shown);
                    if (r.method == modeling::ResolveMethod::Broken || r.indices.size() != 1) {
                        m.unresolved = "element '" + ref->name + "' is not found in the conventional gear representation: " + r.detail;
                        break;
                    }
                    at = r.indices[0];
                }
                m.elements.push_back({refKindOf(ref->kind), std::uint32_t(at)});
            }
            if (!m.unresolved.empty()) m.elements.clear();
        }
        out.push_back(std::move(m));
    }
    return out;
}

}  // namespace

Result<ModelSnapshot> snapshotPart(const modeling::PartDocument& document, const ModelProperties& properties) {
    modeling::NamedShape named = document.finalShape();
    if (named.isNull()) return invalid("drawing model: the part document has no body");
    ModelSnapshot s;
    s.kind = ModelKind::Part;
    // Зубчатые венцы: виды строятся по условной форме ГОСТ 2.402, масса — по форме с зубьями.
    const kernel::Shape real(named.shape());
    s.gears = modeling::gearsOf(named);
    if (!s.gears.empty()) {
        auto conv = annotations::conventionalGearModel(named, s.gears);
        if (!conv) return Error{conv.error().code, "drawing model: " + conv.error().message};
        named = std::move(conv).value();
    }
    s.shape = kernel::Shape(named.shape());
    s.measurements = partMeasurements(document, named, !s.gears.empty());
    s.items = partModelItems(document);
    s.features = partFeatureEntries(document);
    s.named = std::make_shared<const modeling::NamedShape>(std::move(named));
    s.historyNames = true;
    if (auto w = document.weldList(); w) s.welds = std::move(w).value();
    s.properties = properties;
    s.documentProperties = partDocumentProperties(document);
    auto hash = views::shapeContentHash(s.shape);
    if (!hash) return hash.error();
    s.contentHash = hash.value();
    // Швы не меняют форму, если они косметические: хэш включает их параметры, чтобы чертёж обновлялся.
    for (const modeling::WeldSeam& w : s.welds) {
        s.contentHash = s.contentHash * 1099511628211ull ^ std::hash<std::string>{}(w.name + w.designation + w.standard + w.kind);
        s.contentHash = s.contentHash * 1099511628211ull ^ std::hash<double>{}(w.leg * 31.0 + w.length + w.dashLength + w.pitch);
    }
    // Листовая деталь: плоский образец для вида «Развёртка». Параметры листа берутся из атрибутов
    // граней итогового тела; не листовая деталь развёртки не имеет (flatError пуст), ошибка
    // построения развёртки — в flatError (вид «Развёртка» сообщит её при обновлении).
    if (modeling::sheetParamsOf(*s.named)) {
        auto flat = modeling::documentFlatPattern(document);
        if (flat) {
            s.flat = std::make_shared<const modeling::DocumentFlatPattern>(std::move(flat).value());
            // Развёртка зависит от K-фактора, не меняющего форму сложенной детали: хэш содержимого
            // включает форму развёртки, чтобы изменение K обновляло чертёж.
            auto fh = views::shapeContentHash(kernel::Shape(s.flat->pattern.shape));
            if (!fh) return fh.error();
            s.contentHash = s.contentHash * 1099511628211ull ^ fh.value();
        } else {
            s.flatError = flat.error().message;
        }
    }
    // Плотность документа детали, иначе — записанная в чертеже.
    const std::optional<double> density = titleProperties(properties, s.documentProperties).density;
    if (density) {
        if (!(*density > 0)) return invalid("drawing model: density must be positive");
        auto vp = real.volumeProperties();
        if (!vp) return vp.error();
        // Объём, мм³ → м³ (1e-9) · плотность, кг/м³.
        s.massKg = std::abs(vp.value().volume) * 1e-9 * *density;
    }
    return s;
}

namespace {

// Индекс элемента ссылки в форме определения детали — как AssemblyDocument разрешает ссылки
// сохранённых измерений: индекс, точное имя карты элементов, затем история и сигнатура.
Result<std::uint32_t> definitionIndex(const assembly_v2::AssemblyDocument& doc, const assembly_v2::GeometryRef& ref) {
    if (ref.path.empty()) return invalid("the reference has no occurrence path");
    const assembly_v2::Occurrence* leaf = doc.findOccurrence(ref.path.back());
    if (!leaf) return invalid("occurrence " + std::to_string(ref.path.back()) + " no longer exists");
    const assembly_v2::Definition& d = doc.definition(leaf->definition);
    if (!d.topology) return invalid("part '" + d.name + "' has no geometry");
    if (ref.element.index) return *ref.element.index;
    if (!d.elementMap) return invalid("part '" + d.name + "' has no element map for name '" + ref.element.name + "'");
    if (auto i = d.elementMap->find(ref.element.kind, ref.element.name)) return std::uint32_t(*i);
    const modeling::Resolution r = modeling::resolveReference({ref.element.name, ref.element.kind, {}}, *d.elementMap);
    if (r.method != modeling::ResolveMethod::Broken && r.indices.size() == 1) return std::uint32_t(r.indices[0]);
    return invalid("name '" + ref.element.name + "' is not found in '" + d.name + "'");
}

// Element of the definition of a machined component (assembly features) in the drawing model: the
// element itself or its first image, placed like the component.
std::optional<std::uint32_t> machinedIndex(const assembly_v2::AssemblyDocument& doc, const assembly_v2::PlacedOccurrence& child,
                                           modeling::ElementKind kind, std::uint32_t index,
                                           const kernel::TopologyIndex& topo) {
    auto machined = doc.machinedParts();
    if (!machined) return std::nullopt;
    const assembly_v2::Definition& d = doc.definition(child.definition);
    if (!d.topology) return std::nullopt;
    const TopoDS_Shape element = assembly_v2::elementAt(*d.topology, kind, index);
    if (element.IsNull()) return std::nullopt;
    for (const assembly_v2::MachinedPart& m : machined.value()) {
        if (m.path != child.path) continue;
        if (m.history->IsRemoved(element)) return std::nullopt;
        const auto& images = m.history->Modified(element);
        const TopoDS_Shape image = images.IsEmpty() ? element : images.First();
        const TopoDS_Shape placed = image.Moved(assembly_v2::toLocation(child.world));
        if (kind == modeling::ElementKind::Face) return topo.faceIndex(placed);
        if (kind == modeling::ElementKind::Edge) return topo.edgeIndex(placed);
        return topo.vertexIndex(placed);
    }
    return std::nullopt;
}

// Измерения сборки: элемент ссылки (путь вхождений + элемент детали) — та же подформа в
// компаунде снимка: форма вхождения из развёртки (placed, порядок дочерних форм компаунда) имеет
// ту же топологию, что и определение, поэтому индекс элемента в ней — индекс в определении.
Result<std::vector<ModelMeasurement>> assemblyMeasurements(const assembly_v2::AssemblyDocument& doc,
                                                           const std::vector<assembly_v2::PlacedOccurrence>& placed,
                                                           const std::vector<bool>& conventional,
                                                           const kernel::TopologyIndex& topo) {
    std::vector<const assembly_v2::PlacedOccurrence*> children;
    for (const assembly_v2::PlacedOccurrence& p : placed)
        if (!p.shape.IsNull()) children.push_back(&p);
    std::map<std::size_t, kernel::TopologyIndex> childTopo;
    std::vector<ModelMeasurement> out;
    for (const assembly_v2::AssemblyMeasurementInfo& i : doc.measurements()) {
        ModelMeasurement m = measurementHead(i.saved.id, i.saved.label, i.saved.type, i.dangling, i.reason, i.value,
                                             i.unit, i.points, i.diameter);
        if (!m.dangling) {
            std::vector<const assembly_v2::GeometryRef*> refs{&i.saved.a};
            if (i.saved.b) refs.push_back(&*i.saved.b);
            for (const assembly_v2::GeometryRef* ref : refs) {
                std::size_t c = 0;
                while (c < children.size() && children[c]->path != ref->path) ++c;
                if (c == children.size()) {
                    m.unresolved = "the component of the element is not in the drawing model";
                    break;
                }
                if (conventional[c]) {
                    m.unresolved = "part '" + doc.definition(children[c]->definition).name +
                                   "' is drawn in the conventional gear representation (GOST 2.402)";
                    break;
                }
                auto local = definitionIndex(doc, *ref);
                if (!local) {
                    m.unresolved = local.error().message;
                    break;
                }
                auto it = childTopo.find(c);
                if (it == childTopo.end()) {
                    auto t = kernel::TopologyIndex::build(kernel::Shape(children[c]->shape));
                    if (!t) return t.error();
                    it = childTopo.emplace(c, std::move(t).value()).first;
                }
                const kernel::TopologyIndex& ct = it->second;
                const std::uint32_t li = local.value();
                std::optional<std::uint32_t> global;
                if (children[c]->machined) {
                    global = machinedIndex(doc, *children[c], ref->element.kind, li, topo);
                    if (!global) {
                        m.unresolved = "the element was changed by an assembly feature";
                        break;
                    }
                } else if (ref->element.kind == modeling::ElementKind::Face && li < ct.faces().size()) global = topo.faceIndex(ct.faces()[li].face);
                else if (ref->element.kind == modeling::ElementKind::Edge && li < ct.edges().size()) global = topo.edgeIndex(ct.edges()[li].edge);
                else if (ref->element.kind == modeling::ElementKind::Vertex && li < ct.vertices().size())
                    global = topo.vertexIndex(ct.vertices()[li].vertex);
                if (!global) {
                    m.unresolved = std::string(modeling::toString(ref->element.kind)) + " " + std::to_string(li) +
                                   " of the component is not in the drawing model";
                    break;
                }
                m.elements.push_back({refKindOf(ref->element.kind), *global});
            }
            if (!m.unresolved.empty()) m.elements.clear();
        }
        out.push_back(std::move(m));
    }
    return out;
}

}  // namespace

AssemblySnapshotOptions assemblyExplodeOptions(const assembly_v2::AssemblyDocument& document,
                                               const std::optional<AssemblyExplodeSetting>& setting,
                                               std::vector<std::string>& warnings) {
    AssemblySnapshotOptions out;
    if (!setting) return out;
    const auto& views = document.explodedViews();
    const auto named = [&](std::size_t i) { return i < views.size() && views[i].name == setting->name; };
    std::optional<std::size_t> found;
    if (named(setting->index)) found = setting->index;
    for (std::size_t i = 0; !found && i < views.size(); ++i)
        if (named(i)) found = i;
    if (!found && setting->index < views.size()) found = setting->index;
    if (!found) {
        warnings.push_back("exploded view '" + setting->name + "' is not in the assembly: the drawing shows the assembled state");
        return out;
    }
    out.explodedView = static_cast<std::uint32_t>(*found);
    if (setting->progress) out.progress = *setting->progress;
    return out;
}

Result<ModelSnapshot> snapshotAssembly(std::shared_ptr<const assembly_v2::AssemblyDocument> document) {
    return snapshotAssembly(std::move(document), AssemblySnapshotOptions{});
}

Result<ModelSnapshot> snapshotAssembly(std::shared_ptr<const assembly_v2::AssemblyDocument> document,
                                       const AssemblySnapshotOptions& options) {
    if (!document) return invalid("drawing model: null assembly document");
    std::optional<std::map<assembly_v2::OccurrenceId, assembly_v2::Transform>> top;
    std::optional<std::map<assembly_v2::OccurrencePath, assembly_v2::Transform>> nested;
    std::vector<assembly_v2::ExplodeLine> explode;
    if (options.explodedView) {
        if (*options.explodedView >= document->explodedViews().size())
            return invalid("drawing model: no exploded view " + std::to_string(*options.explodedView));
        const assembly_v2::ExplodedView& view = document->explodedViews()[*options.explodedView];
        const double progress = options.progress < 0.0 ? view.fullProgress() : options.progress;
        auto t = assembly_v2::explodedPlacements(*document, view, progress);
        if (!t) return t.error();
        auto n = assembly_v2::explodedNestedMotions(*document, view, progress);
        if (!n) return n.error();
        top = std::move(t).value();
        nested = std::move(n).value();
        if (view.showLines) {
            auto lines = assembly_v2::explodeLines(*document, view, progress);
            if (!lines) return lines.error();
            explode = std::move(lines).value();
        }
    }
    auto placed = document->placedParts(top ? &*top : nullptr, nested ? &*nested : nullptr);
    if (!placed) return placed.error();
    if (placed.value().empty()) return invalid("drawing model: the assembly has no parts");
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    std::vector<assembly_v2::DefinitionId> childOwner;
    std::vector<std::vector<assembly_v2::DefinitionId>> childChain;
    // Детали с зубчатыми венцами — условной формой ГОСТ 2.402 (впадины заполнены до окружности
    // вершин), одной на определение.
    std::map<assembly_v2::DefinitionId, std::pair<TopoDS_Shape, std::vector<modeling::GearInfo>>> conventional;
    std::vector<modeling::GearInfo> allGears;
    std::vector<std::size_t> gearChild;
    std::vector<annotations::BearingInfo> bearings;
    std::vector<annotations::FastenerInfo> fastenerInfos;
    std::vector<annotations::SpringInfo> springInfos;
    std::vector<std::string> fastenerWarnings;
    [[maybe_unused]] bool threadWarned = false;
#ifdef BENDCORE_DRAWING_WITH_FASTENERS
    std::map<std::string, std::optional<assembly_v2::fasteners::ThreadAttributes>> threadCache;
#endif
    std::vector<bool> childConventional;  // форма детали заменена условной формой венцов
    for (assembly_v2::PlacedOccurrence& p : placed.value()) {
        if (p.shape.IsNull()) continue;
        bool replaced = false;
        const assembly_v2::Definition& def = document->definition(p.definition);
        const std::size_t childIndex = childOwner.size();
        // A machined component (assembly features, B3) keeps its machined body: the condensed gear
        // form of the definition would lose the machining.
        if (def.elementMap && !def.shape.IsNull() && !p.machined) {
            auto it = conventional.find(p.definition);
            if (it == conventional.end()) {
                TopoDS_Shape conv;
                auto gears = modeling::gearsOf(*def.elementMap);
                if (!gears.empty()) {
                    auto c = annotations::conventionalGearShape(def.shape, gears);
                    if (!c) return Error{c.error().code, "drawing model: " + def.name + ": " + c.error().message};
                    conv = c.value().shape;
                }
                it = conventional.emplace(p.definition, std::make_pair(conv, std::move(gears))).first;
            }
            // Положение вхождения относительно формы определения: оно же переносит оси венцов.
            const TopLoc_Location place = p.shape.Location() * def.shape.Location().Inverted();
            if (!it->second.first.IsNull()) {
                p.shape = it->second.first.Moved(place);
                replaced = true;
            }
            for (modeling::GearInfo g : it->second.second) {
                g.gear.axis.Transform(place.Transformation());
                allGears.push_back(std::move(g));
                gearChild.push_back(childIndex);
            }
        }
        // Подшипник качения (ГОСТ 2.420): по телам качения в геометрии или по наименованию.
        if (auto b = annotations::recognizeBearing(p.shape, {def.properties.name, def.name})) {
            b->child = childIndex;
            bearings.push_back(*b);
        }
        // Standard fasteners and compression springs: dimensions from the named faces of the definition, moved by the placement.
        if (def.elementMap && !def.shape.IsNull() && !p.machined) {
            const gp_Trsf place = (p.shape.Location() * def.shape.Location().Inverted()).Transformation();
            auto moveInfo = [&](views::Vec3& origin, views::Vec3& axis) {
                gp_Pnt o(origin.x, origin.y, origin.z);
                gp_Dir a(axis.x, axis.y, axis.z);
                o.Transform(place);
                a.Transform(place);
                origin = {o.X(), o.Y(), o.Z()};
                axis = {a.X(), a.Y(), a.Z()};
            };
            if (p.fastener) {
                if (auto f = annotations::recognizeFastener(*def.elementMap)) {
                    f->child = childIndex;
#ifdef BENDCORE_DRAWING_WITH_FASTENERS
                    // The thread of a bolt or screw is not in the element map: from the table row the part was built from.
                    if ((f->shape == annotations::FastenerShape::HexBolt || f->shape == annotations::FastenerShape::SocketHeadScrew) &&
                        def.standard) {
                        const std::string key = def.standard->table + "|" + def.standard->designation + "|" +
                                                std::to_string(def.standard->length) + "|" + std::to_string(def.standard->pitch);
                        auto it = threadCache.find(key);
                        if (it == threadCache.end()) {
                            std::optional<assembly_v2::fasteners::ThreadAttributes> t;
                            if (const auto spec = assembly_v2::fasteners::fastenerSpecOf(*def.standard))
                                t = assembly_v2::fasteners::fastenerThreadOf(*spec);  // table row only, no solid is built
                            it = threadCache.emplace(key, t).first;
                        }
                        if (it->second) {
                            f->minorDiameter = it->second->minorDiameter;
                            f->threadLength = it->second->length;
                        }
                    }
#else
                    if (!threadWarned && (f->shape == annotations::FastenerShape::HexBolt || f->shape == annotations::FastenerShape::SocketHeadScrew)) {
                        threadWarned = true;
                        fastenerWarnings.push_back("fastener '" + def.name + "': the thread data of the standard parts is not available in this build; the thread lines are not drawn");
                    }
#endif
                    moveInfo(f->origin, f->axis);
                    fastenerInfos.push_back(*f);
                } else {
                    fastenerWarnings.push_back("fastener '" + def.name + "': its model has no dimensions the outline image needs");
                }
            }
            std::string why;
            if (auto sp = annotations::recognizeSpring(*def.elementMap, &why)) {
                sp->child = childIndex;
                moveInfo(sp->origin, sp->axis);
                springInfos.push_back(*sp);
            } else if (!why.empty()) {
                fastenerWarnings.push_back("spring '" + def.name + "': " + why);
            }
        }
        builder.Add(compound, p.shape);
        childConventional.push_back(replaced);
        childOwner.push_back(p.definition);
        std::vector<assembly_v2::DefinitionId> chain;
        for (assembly_v2::OccurrenceId id : p.path) {
            const assembly_v2::Occurrence* o = document->findOccurrence(id);
            if (!o) return invalid("drawing model: occurrence " + std::to_string(id) + " of a placed part is missing");
            chain.push_back(o->definition);
        }
        if (chain.empty() || chain.back() != p.definition) chain.push_back(p.definition);
        childChain.push_back(std::move(chain));
    }
    ModelSnapshot s;
    s.gears = std::move(allGears);
    s.gearChild = std::move(gearChild);
    s.bearings = std::move(bearings);
    s.fasteners = std::move(fastenerInfos);
    s.springs = std::move(springInfos);
    s.fastenerWarnings = std::move(fastenerWarnings);
    s.explodeLines = std::move(explode);
    s.childOwner = std::move(childOwner);
    s.childChain = std::move(childChain);
    s.kind = ModelKind::Assembly;
    s.shape = kernel::Shape(compound);
    s.assembly = document;
    auto topo = kernel::TopologyIndex::build(s.shape);
    if (!topo) return topo.error();
    // Принадлежность рёбер: развёртка даёт форму каждой детали в мировой СК, рёбра компаунда —
    // те же подформы (TShape + положение).
    s.edgeOwner.assign(topo.value().edges().size(), assembly_v2::DefinitionId(0));
    s.edgeChild.assign(topo.value().edges().size(), UINT32_MAX);
    s.faceChild.assign(topo.value().faces().size(), UINT32_MAX);
    std::uint32_t child = 0;
    for (const assembly_v2::PlacedOccurrence& p : placed.value()) {
        if (p.shape.IsNull()) continue;
        for (TopExp_Explorer ex(p.shape, TopAbs_EDGE); ex.More(); ex.Next()) {
            if (auto i = topo.value().edgeIndex(ex.Current())) {
                s.edgeOwner[*i] = p.definition;
                s.edgeChild[*i] = child;
            }
        }
        for (TopExp_Explorer ex(p.shape, TopAbs_FACE); ex.More(); ex.Next())
            if (auto i = topo.value().faceIndex(ex.Current())) s.faceChild[*i] = child;
        ++child;
    }
    if (auto ms = assemblyMeasurements(*document, placed.value(), childConventional, topo.value()); !ms) return ms.error();
    else s.measurements = std::move(ms).value();
    modeling::NamingRequest req;
    req.featureId = "Model";
    req.result = compound;
    auto named = modeling::buildNamedShape(req);
    if (!named) return named.error();
    s.named = std::make_shared<const modeling::NamedShape>(std::move(named).value());
    s.historyNames = false;
    const assembly_v2::Definition& root = document->definition(document->root());
    s.properties.designation = root.properties.designation;
    s.properties.name = root.properties.name.empty() ? root.name : root.properties.name;
    s.properties.material = root.properties.material;
    auto bom = assembly_v2::flatBom(*document);
    if (!bom) return bom.error();
    s.massKg = bom.value().totalMass;
    auto hash = views::shapeContentHash(s.shape);
    if (!hash) return hash.error();
    s.contentHash = hash.value();
    return s;
}

std::optional<assembly_v2::DefinitionId> positionOwner(const ModelSnapshot& model, std::uint32_t edge,
                                                       const annotations::Specification& spec) {
    if (edge < model.edgeChild.size() && model.edgeChild[edge] < model.childChain.size()) {
        for (assembly_v2::DefinitionId d : model.childChain[model.edgeChild[edge]])
            if (spec.positionOf(d)) return d;
        return std::nullopt;
    }
    // Снимок без цепочек (собран вручную): владелец ребра — деталь.
    if (edge < model.edgeOwner.size() && spec.positionOf(model.edgeOwner[edge])) return model.edgeOwner[edge];
    return std::nullopt;
}

ModelLoader fileModelLoader(std::string baseDirectory) {
    return [base = std::move(baseDirectory)](const ModelLink& link) -> Result<ModelSnapshot> {
        if (link.path.empty()) return invalid("drawing model: the model path is empty");
        std::filesystem::path p(link.path);
        if (p.is_relative() && !base.empty()) p = std::filesystem::path(base) / p;
        if (link.kind == ModelKind::Part) {
            auto text = readText(p.string());
            if (!text) return text.error();
            auto doc = modeling::PartDocument::fromJson(text.value(), modeling::partRegistry());
            if (!doc) return doc.error();
            // Групповой чертёж ГОСТ 2.113: все исполнения таблицы параметров.
            if (link.withConfigurations) return snapshotPartConfigurations(doc.value(), link.properties);
            return snapshotPart(doc.value(), link.properties);
        }
        auto loaded = assembly_v2::AssemblyDocument::loadFile(p.string(), modeling::partRegistry());
        if (!loaded) return loaded.error();
        auto doc = std::make_shared<const assembly_v2::AssemblyDocument>(std::move(loaded.value().document));
        return snapshotAssembly(std::move(doc));
    };
}

Result<modeling::TopoReference> elementReference(const ModelSnapshot& model, modeling::ElementKind kind,
                                                 std::uint32_t index) {
    if (!model.named) return invalid("element reference: the model snapshot has no element map");
    if (index >= model.named->count(kind)) {
        return invalid(std::string("element reference: ") + modeling::toString(kind) + " index " +
                       std::to_string(index) + " out of range");
    }
    auto r = modeling::makeReference(*model.named, model.named->element(kind, index));
    if (!r) return r.error();
    if (!model.historyNames) r.value().name.clear();
    return r;
}

}  // namespace bendcore::drawing_v2::document
