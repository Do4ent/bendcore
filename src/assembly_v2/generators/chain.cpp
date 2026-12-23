// Roller chain drive with a chain PR of GOST 13568 (table written from memory, needs a human check).

#include "internal.hpp"

namespace bendcore::assembly_v2::generators::detail {

const std::vector<ChainSize>& chainSizes() {
    static const std::vector<ChainSize> sizes = {
        {"ПР-9,525-9,1", 9.525, 6.35, 5.72, 3.28, 8.5, 1.3, 9.1, 0.45},
        {"ПР-12,7-18,2", 12.7, 8.51, 7.75, 4.45, 11.8, 1.6, 18.2, 0.75},
        {"ПР-15,875-23", 15.875, 10.16, 9.65, 5.08, 14.8, 2.0, 23.0, 1.0},
        {"ПР-19,05-31,8", 19.05, 11.91, 12.7, 5.96, 18.2, 2.4, 31.8, 1.9},
        {"ПР-25,4-60", 25.4, 15.88, 15.88, 7.95, 24.2, 3.2, 60.0, 2.6},
        {"ПР-31,75-89", 31.75, 19.05, 19.05, 9.55, 30.2, 4.0, 89.0, 3.8},
        {"ПР-38,1-127", 38.1, 22.23, 25.4, 11.12, 36.2, 5.0, 127.0, 5.5},
        {"ПР-44,45-172,4", 44.45, 25.4, 25.4, 12.72, 42.4, 6.0, 172.4, 7.5},
        {"ПР-50,8-227", 50.8, 28.58, 31.75, 14.29, 48.3, 6.4, 227.0, 9.7},
    };
    return sizes;
}

ChainResult calculateChain(const Params& p) {
    ChainResult out;
    Chain& c = out.drive;
    const std::string name = p.str("chain");
    for (const ChainSize& s : chainSizes())
        if (name == s.designation) c.size = &s;
    const ChainSize& s = *c.size;
    c.z1 = p.integer("z1", 9, 120);
    c.z2 = p.integer("z2", 9, 120);
    const double t = s.pitch;
    const double desired = p.positive("centerDistance");
    const double power = p.positive("power"), speed = p.positive("speed");
    const double ke = p.positive("serviceFactor"), required = p.positive("safety");
    c.bore1 = p.positive("bore1");
    c.bore2 = p.positive("bore2");

    const double sum = 0.5 * (c.z1 + c.z2);
    const double diff = (c.z2 - c.z1) / (2 * kPi);
    auto pitchDiameter = [&](int z) { return t / std::sin(kPi / z); };
    auto outer = [&](int z) { return t * (0.5 + 1.0 / std::tan(kPi / z)); };
    for (const auto& [z, bore] : {std::pair{c.z1, c.bore1}, std::pair{c.z2, c.bore2}})
        if (bore >= pitchDiameter(z) - 1.2 * s.roller - 4) throw InputError("the sprocket bore is too large for the sprocket");
    const double minimal = 0.5 * (outer(c.z1) + outer(c.z2)) + 1.0;
    if (desired < minimal) throw InputError("the center distance is smaller than the sprockets need");

    const double exact = 2 * desired / t + sum + diff * diff * t / desired;
    c.links = 2 * static_cast<int>(std::llround(exact / 2.0));
    auto center = [&](int links) {
        const double k = links - sum, disc = k * k - 8 * diff * diff;
        return disc < 0 ? -1.0 : t / 4 * (k + std::sqrt(disc));
    };
    while (center(c.links) < minimal) c.links += 2;
    c.a = center(c.links);
    if (c.links > 400) throw InputError("the chain needs more than 400 links: reduce the center distance");

    const double v = c.z1 * speed * t / 60000.0;
    const double force = power * 1000 / v;
    const double centrifugal = s.mass * v * v;
    const double sag = 9.81 * 6 * s.mass * c.a / 1000;
    const double safety = s.breaking * 1000 / (ke * force + centrifugal + sag);
    const double area = s.pin * (s.innerWidth + 2 * s.plate);
    const double pressure = ke * force / area;

    Builder b;
    b.report.titleRu = "Расчёт цепной передачи";
    b.report.titleEn = "Roller chain drive calculation";
    b.section("geometry", "Геометрия", "Geometry");
    b.text("chain", "Цепь", "Chain", name);
    b.row("pitch", "Шаг цепи", "Pitch", t, "mm");
    b.row("ratio", "Передаточное отношение", "Ratio", static_cast<double>(c.z2) / c.z1);
    b.row("d1", "Делительный диаметр z1", "Pitch diameter z1", pitchDiameter(c.z1), "mm");
    b.row("d2", "Делительный диаметр z2", "Pitch diameter z2", pitchDiameter(c.z2), "mm");
    b.row("de1", "Диаметр выступов z1", "Outer diameter z1", outer(c.z1), "mm");
    b.row("de2", "Диаметр выступов z2", "Outer diameter z2", outer(c.z2), "mm");
    b.row("linksExact", "Расчётное число звеньев", "Calculated number of links", exact);
    b.row("links", "Число звеньев", "Number of links", c.links);
    b.row("centerDistance", "Межосевое расстояние", "Center distance", c.a, "mm");
    b.row("chainLength", "Длина цепи", "Chain length", c.links * t, "mm");
    b.section("load", "Нагрузка", "Load");
    b.row("speed", "Скорость цепи", "Chain speed", v, "m/s");
    b.row("force", "Окружная сила", "Peripheral force", force, "N");
    b.row("centrifugal", "Центробежная сила", "Centrifugal force", centrifugal, "N");
    b.row("sag", "Сила от провисания", "Sag force", sag, "N");
    b.row("pressure", "Давление в шарнире", "Joint pressure", pressure, "MPa");
    b.row("safety", "Запас прочности по разрушающей нагрузке", "Safety against breaking load", safety);
    b.row("safetyRequired", "Требуемый запас", "Required safety factor", required);
    b.row("impacts", "Число ударов в секунду", "Impacts per second", 4 * c.z1 * speed / (60.0 * c.links), "1/s");

    if (safety < required) b.warn("Запас прочности цепи меньше требуемого", "The chain safety factor is below the required one");
    if (pressure > 30) b.warn("Давление в шарнире больше 30 МПа", "The joint pressure exceeds 30 MPa");
    if (std::min(c.z1, c.z2) < 17) b.warn("Меньше 17 зубьев: повышенная неравномерность хода", "Fewer than 17 teeth: uneven motion");
    if (c.a < 30 * t || c.a > 50 * t)
        b.warn("Межосевое расстояние вне рекомендуемых 30…50 шагов", "The center distance is outside the recommended 30 to 50 pitches");
    b.review("Таблица цепей ПР требует сверки с ГОСТ 13568; толщина пластин принята приближённо; профиль зуба упрощён (ГОСТ 591 не воспроизведён)",
             "The chain table needs a check against GOST 13568; the plate thickness is approximate; the tooth profile is approximate (not GOST 591)");
    b.review("Звенья модели расставлены по окружностям длиной z·t; центры шарниров отличаются от точной многоугольной посадки на доли миллиметра",
             "Model links follow circles of circumference z·t; joint centres differ from the exact polygon seating by fractions of a millimetre");
    out.report = std::move(b.report);
    return out;
}

}  // namespace bendcore::assembly_v2::generators::detail
