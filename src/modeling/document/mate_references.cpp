// Mate references of the part document (A1b, docs/modeling/PART_DOCUMENT.md, "Ссылки сопряжений").
// A reference is a name on an element of the final shape; like saved measurements it lives outside
// the feature tree (no rebuild), is recorded for undo, and finds its element again through the
// topological naming of the final shape.

#include "part_document_internal.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cctype>

namespace bendcore::modeling {

namespace {
std::string trimmedText(const std::string& text);
char32_t foldCodepoint(char32_t c);
void appendUtf8(std::string& out, char32_t c);
}  // namespace

std::string mateReferenceKey(const std::string& name) {
    const std::string t = trimmedText(name);
    std::string out;
    for (std::size_t i = 0; i < t.size();) {
        const unsigned char b = static_cast<unsigned char>(t[i]);
        std::size_t len = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 1;
        if (i + len > t.size()) len = 1;
        char32_t c = len == 1 ? b : (b & (0xFF >> (len + 1)));
        for (std::size_t k = 1; k < len; ++k) c = (c << 6) | (static_cast<unsigned char>(t[i + k]) & 0x3F);
        appendUtf8(out, foldCodepoint(len == 1 && b >= 0x80 ? b : c));
        i += len;
    }
    return out;
}

const char* toString(MateReferenceUse use) noexcept {
    switch (use) {
        case MateReferenceUse::Auto: return "auto";
        case MateReferenceUse::Axis: return "axis";
        case MateReferenceUse::Point: return "point";
    }
    return "auto";
}

std::optional<MateReferenceUse> mateReferenceUseFromString(std::string_view text) noexcept {
    for (MateReferenceUse u : {MateReferenceUse::Auto, MateReferenceUse::Axis, MateReferenceUse::Point}) {
        if (text == toString(u)) return u;
    }
    return std::nullopt;
}

namespace {

constexpr std::size_t kMaxNameLength = 64;

char32_t foldCodepoint(char32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;  // Latin-1 letters
    if (c >= 0x391 && c <= 0x3A9) return c + 32;             // Greek
    if (c >= 0x410 && c <= 0x42F) return c + 32;             // Cyrillic А-Я
    if (c >= 0x400 && c <= 0x40F) return c + 80;             // Cyrillic Ѐ-Џ
    return c;
}

void appendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

std::string trimmedText(const std::string& text) {
    std::size_t b = 0, e = text.size();
    while (b < e && std::isspace(static_cast<unsigned char>(text[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(text[e - 1]))) --e;
    return text.substr(b, e - b);
}

bool sameName(const std::string& a, const std::string& b) { return mateReferenceKey(a) == mateReferenceKey(b); }

std::vector<std::string> referenceIds(const std::vector<SavedMateReference>& v) {
    std::vector<std::string> out;
    for (const auto& r : v) out.push_back(r.id);
    return out;
}

struct Found {
    std::size_t index = 0;
    std::string name;
    std::string detail;
};

Found findElement(const TopoReference& ref, const NamedShape& shape) {
    Found f;
    if (shape.isNull()) {
        f.detail = "element '" + ref.name + "': the part has no body";
        return f;
    }
    Resolution r = resolveReference(ref, shape);
    if (r.method == ResolveMethod::Broken || r.indices.empty()) {
        f.detail = "element '" + ref.name + "' is gone: " + r.detail;
        return f;
    }
    if (r.indices.size() != 1) {
        f.detail = "element '" + ref.name + "' now matches " + std::to_string(r.indices.size()) + " elements";
        return f;
    }
    f.index = r.indices[0];
    f.name = r.names.empty() ? ref.name : r.names[0];
    return f;
}

// Empty string: the element can give the entity that `use` asks for; otherwise the reason.
std::string checkUse(ElementKind kind, const TopoDS_Shape& element, MateReferenceUse use) {
    if (kind == ElementKind::Vertex) {
        return use == MateReferenceUse::Axis ? "a vertex has no axis" : std::string();
    }
    if (kind == ElementKind::Face) {
        const GeomAbs_SurfaceType t = BRepAdaptor_Surface(TopoDS::Face(element)).GetType();
        switch (use) {
            case MateReferenceUse::Auto:
                if (t == GeomAbs_Plane || t == GeomAbs_Cylinder || t == GeomAbs_Cone || t == GeomAbs_Sphere) return {};
                return "the face is neither flat, cylindrical, conical nor spherical";
            case MateReferenceUse::Axis:
                if (t == GeomAbs_Cylinder || t == GeomAbs_Cone) return {};
                return "only a cylindrical or conical face has an axis";
            case MateReferenceUse::Point:
                if (t == GeomAbs_Sphere) return {};
                return "only a spherical face has a centre point";
        }
    }
    const GeomAbs_CurveType t = BRepAdaptor_Curve(TopoDS::Edge(element)).GetType();
    switch (use) {
        case MateReferenceUse::Auto:
        case MateReferenceUse::Axis:
            if (t == GeomAbs_Line || t == GeomAbs_Circle) return {};
            return "the edge is neither straight nor circular";
        case MateReferenceUse::Point:
            if (t == GeomAbs_Circle) return {};
            return "only a circular edge has a centre point";
    }
    return {};
}

}  // namespace

Result<std::string> PartDocument::addMateReference(std::string name, TopoReference element, MateReferenceUse use) {
    using R = Result<std::string>;
    name = trimmedText(name);
    if (name.empty()) return R::failure(ErrorCode::InvalidInput, "the mate reference name is empty");
    if (name.size() > kMaxNameLength)
        return R::failure(ErrorCode::InvalidInput, "the mate reference name is longer than 64 characters");
    for (const SavedMateReference& r : mateReferences_) {
        if (sameName(r.name, name)) return R::failure(ErrorCode::InvalidInput, "the mate reference '" + name + "' already exists");
    }
    const NamedShape shape = finalShape();
    const Found f = findElement(element, shape);
    if (!f.detail.empty()) return R::failure(ErrorCode::InvalidInput, f.detail);
    const std::string why = checkUse(element.kind, shape.element(element.kind, f.index), use);
    if (!why.empty()) return R::failure(ErrorCode::InvalidInput, why);
    SavedMateReference ref;
    ref.id = nextSavedId("MateRef", referenceIds(mateReferences_));
    ref.name = std::move(name);
    ref.element = std::move(element);
    ref.use = use;
    State before = captureState();
    const std::string id = ref.id;
    mateReferences_.push_back(std::move(ref));
    recordEdit("add mate reference " + id, std::move(before));
    return id;
}

Status PartDocument::editMateReference(const std::string& id, std::string name, std::optional<MateReferenceUse> use) {
    auto it = std::find_if(mateReferences_.begin(), mateReferences_.end(), [&](const SavedMateReference& r) { return r.id == id; });
    if (it == mateReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no mate reference '" + id + "'");
    name = trimmedText(name);
    if (name.empty()) name = it->name;
    if (name.size() > kMaxNameLength)
        return Status::failure(ErrorCode::InvalidInput, "the mate reference name is longer than 64 characters");
    for (const SavedMateReference& r : mateReferences_) {
        if (r.id != id && sameName(r.name, name))
            return Status::failure(ErrorCode::InvalidInput, "the mate reference '" + name + "' already exists");
    }
    const MateReferenceUse newUse = use.value_or(it->use);
    if (newUse != it->use) {
        const NamedShape shape = finalShape();
        const Found f = findElement(it->element, shape);
        if (!f.detail.empty()) return Status::failure(ErrorCode::InvalidInput, f.detail);
        const std::string why = checkUse(it->element.kind, shape.element(it->element.kind, f.index), newUse);
        if (!why.empty()) return Status::failure(ErrorCode::InvalidInput, why);
    }
    State before = captureState();
    it->name = std::move(name);
    it->use = newUse;
    recordEdit("edit mate reference " + id, std::move(before));
    return std::monostate{};
}

Status PartDocument::removeMateReference(const std::string& id) {
    auto it = std::find_if(mateReferences_.begin(), mateReferences_.end(), [&](const SavedMateReference& r) { return r.id == id; });
    if (it == mateReferences_.end()) return Status::failure(ErrorCode::InvalidInput, "no mate reference '" + id + "'");
    State before = captureState();
    mateReferences_.erase(it);
    recordEdit("remove mate reference " + id, std::move(before));
    return std::monostate{};
}

std::vector<MateReferenceInfo> PartDocument::mateReferences() const {
    std::vector<MateReferenceInfo> out;
    if (mateReferences_.empty()) return out;
    const NamedShape shape = finalShape();
    for (const SavedMateReference& r : mateReferences_) {
        MateReferenceInfo info;
        info.saved = r;
        const Found f = findElement(r.element, shape);
        if (!f.detail.empty()) {
            info.dangling = true;
            info.reason = f.detail;
        } else {
            info.elementName = f.name;
            info.index = f.index;
            const std::string why = checkUse(r.element.kind, shape.element(r.element.kind, f.index), r.use);
            if (!why.empty()) {
                info.dangling = true;
                info.reason = why;
            }
        }
        out.push_back(std::move(info));
    }
    return out;
}

}  // namespace bendcore::modeling
