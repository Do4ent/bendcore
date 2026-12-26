#pragma once

// Общие средства моделей стандартных изделий (подшипники, шпонки): ошибки построения,
// грани с геометрией для определения ролей, карта элементов с ролями и атрибутами.

#include <bendcore/kernel/result.hpp>
#include <bendcore/modeling/naming.hpp>

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iomanip>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace bendcore::assembly_v2::fasteners::detail {

struct PartFailure {
    kernel::ErrorCode code;
    std::string message;
};

[[noreturn]] inline void partFail(kernel::ErrorCode code, std::string message) {
    throw PartFailure{code, std::move(message)};
}

inline std::string partNum(double v) {
    std::ostringstream os;
    os << std::setprecision(10) << v;
    return os.str();
}

// Число для обозначения ГОСТ: без лишних нулей, разделитель — запятая.
inline std::string gostNumber(double v) {
    std::ostringstream os;
    os << std::setprecision(6) << v;
    std::string s = os.str();
    for (char& c : s)
        if (c == '.') c = ',';
    return s;
}

struct PartFace {
    TopoDS_Face face;
    GeomAbs_SurfaceType type = GeomAbs_OtherSurface;
    gp_Pnt centroid;
    gp_Dir normal;           // плоскость: наружная нормаль
    double radius = 0.0;     // цилиндр, сфера; тор — малый радиус
    double major = 0.0;      // тор — большой радиус
    int body = 0;            // номер тела (TopExp_Explorer по телам, с 0)
};

// Грани по телам формы (центр тяжести грани тела вращения лежит на оси, поэтому принадлежность
// кольцу определяется телом, а не положением грани).
inline std::vector<PartFace> partFaces(const TopoDS_Shape& shape) {
    std::vector<std::pair<TopoDS_Face, int>> list;
    int body = 0;
    for (TopExp_Explorer s(shape, TopAbs_SOLID); s.More(); s.Next(), ++body)
        for (TopExp_Explorer f(s.Current(), TopAbs_FACE); f.More(); f.Next()) list.emplace_back(TopoDS::Face(f.Current()), body);
    std::vector<PartFace> out;
    for (const auto& [face, b] : list) {
        PartFace g;
        g.face = face;
        g.body = b;
        BRepAdaptor_Surface s(g.face, true);
        g.type = s.GetType();
        GProp_GProps props;
        BRepGProp::SurfaceProperties(g.face, props);
        g.centroid = props.CentreOfMass();
        if (g.type == GeomAbs_Plane) {
            gp_Dir n = s.Plane().Axis().Direction();
            if (!s.Plane().Position().Direct()) n.Reverse();
            if (g.face.Orientation() == TopAbs_REVERSED) n.Reverse();
            g.normal = n;
        } else if (g.type == GeomAbs_Cylinder) {
            g.radius = s.Cylinder().Radius();
        } else if (g.type == GeomAbs_Sphere) {
            g.radius = s.Sphere().Radius();
            g.centroid = s.Sphere().Location();
        } else if (g.type == GeomAbs_Torus) {
            g.radius = s.Torus().MinorRadius();
            g.major = s.Torus().MajorRadius();
        }
        out.push_back(g);
    }
    return out;
}

inline double shapeVolume(const TopoDS_Shape& s) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(s, props);
    return props.Mass();
}

inline void requireValid(const TopoDS_Shape& s, const std::string& what) {
    BRepCheck_Analyzer check(s);
    if (!check.IsValid()) partFail(kernel::ErrorCode::OperationFailed, "standard part " + what + " is not valid (BRepCheck)");
}

// Вершина профиля тела вращения в плоскости XZ (x — радиус, z — ось) и радиус скругления угла
// в ней (0 — острый угол). Скругляются только прямые углы (стороны ⟂ друг другу).
struct ProfileVertex {
    double r = 0.0;
    double z = 0.0;
    double round = 0.0;
    // Ребро из этой вершины в следующую — дуга через точку (viaR, viaZ); у концов дуги round = 0.
    bool arc = false;
    double viaR = 0.0;
    double viaZ = 0.0;
};

// Замкнутый профиль (вершины по обходу) → тело вращения на 360° вокруг Z, проверенное
// BRepCheck. Скругление угла — дуга радиуса round, касательная к обеим сторонам.
inline TopoDS_Shape revolveProfile(const std::vector<ProfileVertex>& v, const std::string& what) {
    const std::size_t n = v.size();
    if (n < 3) partFail(kernel::ErrorCode::InvalidInput, what + ": profile has fewer than 3 vertices");
    auto edge = [&](const gp_Pnt& a, const gp_Pnt& b) {
        BRepBuilderAPI_MakeEdge e(a, b);
        if (!e.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": profile edge failed");
        return e.Edge();
    };
    // Точки входа в угол и выхода из него (у острого угла совпадают).
    std::vector<gp_Pnt> in(n), out(n);
    std::vector<TopoDS_Edge> arcs(n);
    for (std::size_t i = 0; i < n; ++i) {
        const ProfileVertex& p = v[(i + n - 1) % n];
        const ProfileVertex& c = v[i];
        const ProfileVertex& q = v[(i + 1) % n];
        const gp_Pnt C(c.r, 0, c.z);
        if (c.round <= 0) {
            in[i] = out[i] = C;
            continue;
        }
        const double l1 = std::hypot(c.r - p.r, c.z - p.z), l2 = std::hypot(q.r - c.r, q.z - c.z);
        const double e1r = (c.r - p.r) / l1, e1z = (c.z - p.z) / l1, e2r = (q.r - c.r) / l2, e2z = (q.z - c.z) / l2;
        if (std::abs(e1r * e2r + e1z * e2z) > 1e-9 || c.round >= l1 || c.round >= l2)
            partFail(kernel::ErrorCode::InvalidInput, what + ": profile corner cannot be rounded");
        const double k = c.round, h = k * (1 - std::sqrt(0.5));
        in[i] = gp_Pnt(c.r - e1r * k, 0, c.z - e1z * k);
        out[i] = gp_Pnt(c.r + e2r * k, 0, c.z + e2z * k);
        const gp_Pnt mid(c.r - e1r * h + e2r * h, 0, c.z - e1z * h + e2z * h);
        GC_MakeArcOfCircle a(in[i], mid, out[i]);
        if (!a.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": profile arc failed");
        BRepBuilderAPI_MakeEdge e(a.Value());
        if (!e.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": profile arc failed");
        arcs[i] = e.Edge();
    }
    BRepBuilderAPI_MakeWire w;
    for (std::size_t i = 0; i < n; ++i) {
        if (!arcs[i].IsNull()) w.Add(arcs[i]);
        if (v[i].arc) {
            GC_MakeArcOfCircle a(out[i], gp_Pnt(v[i].viaR, 0, v[i].viaZ), in[(i + 1) % n]);
            if (!a.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": profile arc failed");
            BRepBuilderAPI_MakeEdge e(a.Value());
            if (!e.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": profile arc failed");
            w.Add(e.Edge());
        } else {
            w.Add(edge(out[i], in[(i + 1) % n]));
        }
    }
    if (!w.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": profile wire failed");
    BRepBuilderAPI_MakeFace f(w.Wire(), true);
    if (!f.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": profile face failed");
    BRepPrimAPI_MakeRevol rev(f.Face(), gp_Ax1(gp::Origin(), gp::DZ()), 2 * std::numbers::pi);
    rev.Build();
    if (!rev.IsDone()) partFail(kernel::ErrorCode::OperationFailed, what + ": revolution failed");
    requireValid(rev.Shape(), what);
    return rev.Shape();
}

// Роль грани: имя и ключ сортировки для нумерованных ролей (пустое имя — грань без роли).
struct FaceRole {
    std::string role;
    bool numbered = false;  // имя получает номер 1…n по возрастанию key
    double key = 0.0;
};

// Карта элементов: classify назначает роли (уникальные или нумерованные), attributes ставятся
// на все грани. Роль, которую получили две грани, или отсутствие обязательной — ошибка.
inline std::shared_ptr<const modeling::NamedShape> namePartFaces(const TopoDS_Shape& shape, const std::string& feature,
                                                                  const std::function<FaceRole(const PartFace&)>& classify,
                                                                  const std::vector<std::string>& required,
                                                                  const modeling::ElementAttributes& attributes) {
    std::vector<modeling::ElementRole> roles;
    std::map<std::string, std::vector<std::pair<double, TopoDS_Face>>> numbered;
    std::map<std::string, int> seen;
    modeling::NamingRequest req;
    for (const PartFace& g : partFaces(shape)) {
        req.attributes.emplace_back(g.face, attributes);
        const FaceRole r = classify(g);
        if (r.role.empty()) continue;
        if (r.numbered) {
            numbered[r.role].emplace_back(r.key, g.face);
            continue;
        }
        if (++seen[r.role] > 1) partFail(kernel::ErrorCode::OperationFailed, "standard part face role '" + feature + ":" + r.role + "' is not unique");
        roles.push_back({g.face, r.role, attributes});
    }
    for (auto& [role, list] : numbered) {
        std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (std::size_t i = 0; i < list.size(); ++i) {
            const std::string name = role + std::to_string(i + 1);
            roles.push_back({list[i].second, name, attributes});
            seen[name] = 1;
        }
    }
    for (const std::string& r : required)
        if (seen.count(r) == 0) partFail(kernel::ErrorCode::OperationFailed, "standard part face role '" + feature + ":" + r + "' not found");
    req.featureId = feature;
    req.result = shape;
    req.roles = std::move(roles);
    auto named = modeling::buildNamedShape(req);
    if (!named) partFail(named.error().code, "standard part naming: " + named.error().message);
    return std::make_shared<const modeling::NamedShape>(std::move(named).value());
}

inline std::optional<double> findDimension(const std::vector<std::pair<std::string, double>>& dims, const std::string& key) {
    for (const auto& [k, v] : dims)
        if (k == key) return v;
    return std::nullopt;
}

}  // namespace bendcore::assembly_v2::fasteners::detail
