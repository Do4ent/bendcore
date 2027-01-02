# Корпус STEP- и IGES-моделей bendcore

Корпус для регрессии импорта (docs/ROADMAP_GENERAL_CAD.md, фаза 0, п. 6).
Правило: в корпус попадают только файлы с подтверждённой лицензией на распространение;
источник и лицензия каждого файла указаны ниже.

## Состав

| Каталог | Источник | Лицензия |
|---|---|---|
| `generated/` | Сгенерирован программой `tests/corpus/generate_corpus.cpp` из этого репозитория (OCCT 8.0.1, `STEPCAFControl_Writer`) | MIT, как весь bendcore |
| `external/` | Публичные модели сторонних CAD. **Сейчас отсутствует** — см. «Внешние модели» | — |

### generated/ — синтетические модели с аналитическими эталонами

Ожидаемые значения в `generated/manifest.json` вычислены генератором **по формулам из
размеров**, а не измерением OCCT. Числа граней выведены из топологии построения.

| Файл | Протокол | Модель | Объём V | Граней |
|---|---|---|---|---|
| `box_100x60x20.step` | AP203 | параллелепипед a·b·c | abc | 6 |
| `cylinder_r20_h50.step` | AP214 | цилиндр | πr²h | 3 |
| `tube_R30_r10_h40.step` | AP214 | цилиндр с соосным сквозным отверстием (булева разность) | π(R²−r²)h | 4 |
| `plate_120x80x10_hole_d20.step` | AP214 | пластина с центральным отверстием | abc − πr²c | 7 |
| `torus_R50_r10.step` | AP242 | тор | 2π²Rr² | 1 |
| `sphere_R25.step` | AP214 | шар | 4/3·πR³ | 1 |
| `frustum_R30_R10_h40.step` | AP214 | усечённый конус | πh/3·(R1²+R1R2+R2²) | 3 |
| `plate_100x60x10_corner_fillets_r8.step` | AP214 | пластина, 4 вертикальных ребра скруглены | c(ab − (4−π)r²) | 10 |
| `box_80x60x40_all_fillets_r5.step` | AP214 | все 12 рёбер скруглены (сумма Минковского) | a'b'c' + 2r(a'b'+b'c'+c'a') + πr²(a'+b'+c') + 4/3πr³ | 26 |
| `l_bracket_60x40x8_w30.step` | AP214 | уголок: выдавленный L-профиль | (Lt + (H−t)t)·w | 8 |
| `multibody_two_boxes.step` | AP214 | одна деталь из двух тел (compound) | 1000 + 1000 | 12 |
| `assembly_bracket_pins_ap214.step` | AP214 | сборка XCAF: BASE_PLATE (красная) ×1, PIN (синий) ×2, SPACER (зелёная) ×1 | abc + 2πrp²hp + π(Rs²−rs²)hs | 12+4=16 |
| `assembly_bracket_pins_ap242.step` | AP242 | та же сборка в AP242 | то же | 16 |

IGES-копии 20 файлов (этап C4, `docs/modeling/EXCHANGE_LEVEL2.md`; 12 тел и 8 наборов поверхностей; тот же генератор, `IGESCAFControl_Writer`, единица мм) перечислены
в разделе `iges` манифеста: `file`, `model` (имя модели в `models`, чьи формулы — эталон) и
`mode` (`brep` — тела, тип 186; `faces` — только обрезанные поверхности, тип 144, читатель
сшивает их в тело):

| Файл | Модель | Режим |
|---|---|---|
| `box_100x60x20.igs` | `box_100x60x20` | brep |
| `cylinder_r20_h50.igs` | `cylinder_r20_h50` | brep |
| `l_bracket_60x40x8_w30.igs` | `l_bracket_60x40x8_w30` | brep |
| `plate_120x80x10_hole_d20_faces.igs` | `plate_120x80x10_hole_d20` | faces |
| `assembly_bracket_pins.igs` | `assembly_bracket_pins_ap214` | brep (4 тела под одним корнем) |
| `tube_R30_r10_h40.igs` | `tube_R30_r10_h40` | brep |
| `plate_120x80x10_hole_d20.igs` | `plate_120x80x10_hole_d20` | brep |
| `torus_R50_r10.igs` | `torus_R50_r10` | brep |
| `sphere_R25.igs` | `sphere_R25` | brep |
| `frustum_R30_R10_h40.igs` | `frustum_R30_R10_h40` | brep |
| `plate_100x60x10_corner_fillets_r8.igs` | `plate_100x60x10_corner_fillets_r8` | brep |
| `box_80x60x40_all_fillets_r5.igs` | `box_80x60x40_all_fillets_r5` | brep |
| `multibody_two_boxes.igs` | `multibody_two_boxes` | brep |
| `box_100x60x20_faces.igs` | `box_100x60x20` | faces |
| `cylinder_r20_h50_faces.igs` | `cylinder_r20_h50` | faces |
| `tube_R30_r10_h40_faces.igs` | `tube_R30_r10_h40` | faces |
| `frustum_R30_R10_h40_faces.igs` | `frustum_R30_R10_h40` | faces |
| `l_bracket_60x40x8_w30_faces.igs` | `l_bracket_60x40x8_w30` | faces |
| `plate_100x60x10_corner_fillets_r8_faces.igs` | `plate_100x60x10_corner_fillets_r8` | faces |
| `box_80x60x40_all_fillets_r5_faces.igs` | `box_80x60x40_all_fillets_r5` | faces |

Объём и площадь каждого файла после чтения сверяются с формулой модели (не с результатом записи); тор в режиме поверхностей в корпус не входит (OCCT читает такую грань с нулевой площадью, писатель отказывает с `Unsupported`). Их читают `test_kernel_iges` (native), `tests/wasm/exchange.test.mjs` (WASM) и сквозной тест
`tests/e2e-app/exchange.spec.ts`.

Для каждой модели манифест содержит также площадь поверхности (формула в поле
`formula`), точные габариты, ожидаемое ключевое слово `FILE_SCHEMA`, имя верхней формы,
а для сборок — имена деталей, число вхождений и цвета. Допуск объёма и площади —
относительный 1e-6, у модели со скруглением всех рёбер 1e-4 (угловые сопряжения OCCT
строит приближёнными поверхностями); габариты — абсолютный 1e-4 мм.

Перегенерация (после изменения генератора):

```bash
cmake --build build-occt --target generate_corpus
build-occt/generate_corpus tests/corpus/generated
```

Файлы в `generated/` закоммичены намеренно: тест `corpus_step_committed` читает
неизменные файлы и ловит регрессии читателя и OCCT; тест `corpus_step_fresh` дополнительно
проверяет цикл «запись текущим OCCT → чтение» на свежесгенерированных файлах.

## Внешние модели

Каталог `tests/corpus/external/` — 97 файлов STEP сторонних CAD (CATIA V5, Pro/ENGINEER, NX,
I-DEAS, CoCreate, Inventor, FreeCAD, Euclid, Open CASCADE/Datakit, NIST MBE PMI). Полное
описание, эталон, находки — `docs/qa/CORPUS_EXTERNAL.md`.

Источник, лицензия, система-источник и SHA-256 **каждого** файла — в
`tests/corpus/external/corpus.json` (поля `group`, `member`, `sha256`, `system`,
`system_basis`; лицензия группы — `groups[<группа>].license` и `licenses`); способ получения —
`sources.json` (адрес архива или репозиторий + коммит + путь).

| Группа | Источник (закреплённый адрес) | Лицензия | Файлов | В git |
|---|---|---|---|---|
| `nist-pmi` | NIST MBE PMI STEP Files, `https://www.nist.gov/document/nist-pmi-step-files` (архив, SHA-256 `8fa78429e6d8d9b0d7681d223b6aa9ec98c3772185c55b1a0e3679b21c181911`, загружен 2026-12-05) | NIST: «The test cases, CAD models, and STEP files can be used without any restrictions» | 33 | 18 (до 1,3 МБ) |
| `nist-d2mi` | `https://www.nist.gov/system/files/documents/el/msid/infotest/NIST-D2MI-Models.zip` (SHA-256 `f20e36fb68633129dfedadf209ba4836bb0e42e18f12e7a2c28140ecdfb26cf3`) | отчёт подрядчика NIST GCR 15-1009, разрешение не подтверждено | 5 | нет |
| `caxif` | CAx-IF STEP library, копия в `kovacsv/occt-import-js`, коммит `41e4708`, `test/testfiles/cax-if/` | явной лицензии нет | 44 | нет |
| `occt-import-js-tests` | `kovacsv/occt-import-js`, коммит `41e4708`, `test/testfiles/` | LGPL-2.1 | 10 | нет |
| `occt-data` | `Open-Cascade-SAS/OCCT`, коммит `4dbfdcc`, `data/step/` | LGPL-2.1 | 2 | нет |
| `mayo-inputs` | `fougue/mayo`, коммит `6bc23c0`, `tests/inputs/` | BSD-2-Clause | 2 | да |
| `cadquery-testdata` | `CadQuery/cadquery`, коммит `c3486d1`, `tests/testdata/` | Apache-2.0 | 1 | да |

Правила: в git — только файлы с подтверждённой лицензией на распространение и размером до
1,3 МБ; остальные скачивает `fetch.py` в кэш вне git с проверкой SHA-256. В NIST-файлах система
исходной CAD удалена самим NIST, поэтому у них система записана группой.

Эталонные значения (число тел и граней, структура сборок, положения, validation properties
объём/площадь/центр масс) извлекает `external/step_extract.py` независимым разбором текста
файла; генерация и проверка — `external/fetch.py update` / `sync`.
