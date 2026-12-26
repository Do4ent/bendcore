# Обмен данными уровня 2 (этап C4)

Этап C4 плана «Деталь, уровень 2» (`docs/modeling/PART_LEVEL2_PLAN.md`): IGES с корпусом из
20 файлов, экспорт glTF и OBJ с цветами, STEP AP242 с размерами и допусками (PMI), экспорт STL и 3MF
с выбором точности. Parasolid, JT, ACIS и DWG не входят (нужны коммерческие библиотеки, ROADMAP §2.5).
Этот этап формат файла детали не менял (текущая `PartDocument::kFormatVersion` — 31, `part_document.hpp`).

Реализация в слоях:

| Слой | Где |
|---|---|
| Ядро: PMI, IGES | `include/bendcore/kernel/xcaf_io.hpp`, `src/kernel/xcaf_io.cpp` |
| Ядро: glTF, OBJ | `include/bendcore/kernel/mesh_formats.hpp`, `src/kernel/mesh_formats.cpp` |
| Ядро: STL, 3MF (с точностью) | `include/bendcore/kernel/mesh_export.hpp` (прежний модуль) |
| WASM | `src/wasm/exchange_common.hpp`, `src/wasm/modeling_bindings.cpp` (`docExport`, `docMeshStats`) |
| JS API | `src/wasm/bendcore_modeling_api.mjs`: `exportFile(format, options, target)`, `meshStats(options, target)` |
| Интерфейс | лента детали, вкладка «Анализ», группа «Обмен» (`ribbon-export`, `ribbon-export-gltf`, `ribbon-export-obj`, `ribbon-export-step-pmi`); диалог `src/ui/exchange/ExportDialog.tsx`; оболочка — «Экспорт…» вкладки детали |

## Форматы и параметры экспорта

`exportFile(format, options)`, `format`:

| format | Файл | Особенности |
|---|---|---|
| `step` | STEP AP214 или AP242 | `options.pmi` — размеры и допуски, схема тогда AP242 |
| `iges` | IGES 5.3 | `igesMode`: `brep` (тип 186) или `faces` (тип 144) |
| `stl` | STL | `stlFormat`: `binary` или `ascii`; точность сетки |
| `3mf` | 3MF | цвет материала детали (`displaycolor`), точность сетки |
| `glb` | glTF 2.0 бинарный | метры, Y вверх, цвет материала |
| `gltf` | glTF 2.0 JSON | буфер встроен как `data:` URI (один самодостаточный файл) |
| `obj` | OBJ | миллиметры, Z вверх (`objUp: 'y'` — поворот к Y вверх), без цвета |
| `obj-zip` | ZIP с `.obj` и `.mtl` | цвет материала в `.mtl` (`Kd`), `mtllib` ссылается на файл пакета |

Общие параметры сеток (STL, 3MF, glTF, OBJ): `linearDeflection` (мм, 0,0001…100, по умолчанию 0,05),
`angularDeflectionDeg` (0,5…90, по умолчанию 20). Вне диапазона — `InvalidInput`. Диалог даёт
наборы «черновая» (0,2 мм, 30°), «обычная» (0,05 мм, 20°), «тонкая» (0,01 мм, 10°) и «своя» и
показывает число треугольников и площадь сетки (`meshStats`) до записи. Все сетки вписаны в
поверхность: для окружности радиуса r со стрелой прогиба d многоугольник даёт долю
sin θ / θ, cos θ = 1 − d / r, то есть относительную недостачу площади и объёма не больше d / r.

`options.colors` (по умолчанию `true`) — записывать ли цвет материала детали в `glb`, `gltf`,
`obj-zip`, `3mf`. Цвет берётся из библиотеки материалов ядра по материалу активного исполнения
документа (`kernel::builtInMaterials()`); без материала или с материалом «custom» файл без цвета.
В STEP и IGES цвет детали не передаётся (поведение прежнее). Цвета граней в документе детали
не хранятся, поэтому на уровне детали цвет один; ядро (`AssemblyDocument`) пишет и цвета граней,
и цвета вхождений сборки — на этом основаны тесты ядра.

### glTF

Писатель — `RWGltf_CafWriter` (TKDEGLTF, нужен RapidJSON при сборке OCCT: `third_party/rapidjson`,
MIT). Преобразование координат: вход миллиметры и Z вверх, выход метры и Y вверх (по
спецификации glTF 2.0): точка модели (x, y, z) мм → (x, z, −y) · 10⁻³ м. Материал — `pbrMetallicRoughness`
с `baseColorFactor` в линейном пространстве (sRGB библиотеки материалов переводится по IEC 61966-2-1).
Детали сборки пишутся узлами с матрицами положения; общий прототип пишется один раз.

### OBJ

Писатель — `RWObj_CafWriter` (TKDEOBJ), единицы — миллиметры без пересчёта (OBJ единиц не
хранит), `objUp: 'z'` оставляет оси модели. Грани с цветом получают `usemtl`; без цвета строки
`mtllib` и `usemtl` удаляются, так что `obj` — только геометрия.

### STL и 3MF

Прежние писатели (`mesh_export.hpp`): тесселяция `BRepMesh_IncrementalMesh`, сварка совпадающих
вершин, 3MF — ZIP (в WASM записи хранятся без сжатия, в native — deflate) с цветом объекта.

## PMI: размеры и допуски в STEP AP242

Источник размеров — сохранённые измерения документа детали (`doc.measurements()`:
расстояние, угол, радиус, длина; площадь размером не является и пропускается). Преобразование «сохранённые измерения → `PmiDimension`» вынесено в библиотеку документа модели
(`include/bendcore/modeling/pmi_export.hpp`: `pmiElementOf`, `pmiDimensionOf`, `pmiDimensionsOf`, без
`emscripten::val`) и общее для привязок моделирования и сборки (`STEP набором файлов` с PMI, номиналы:
`docs/assembly/EXCHANGE.md`, раздел 3); поведение привязки моделирования не менялось. Связка с чертёжным
модулем: допуски по ISO 286 берутся из `drawing_v2::annotations::limitDeviations` (тот же код, что
ставит допуски на чертеже), номинал и ссылки на грани и рёбра — те же, что у размеров чертежа.

`options.pmi` (только `format: 'step'`, цель `final`):

```js
doc.exportFile('step', {
  pmi: {
    dimensions: 'all' | [{ id: 'Measure001', diameter?: true, class?: 'H7', upper?: 0.1, lower?: -0.2 }],
    datums: [{ label: 'A', element: { kind: 'face', index: 3 } }],
    geometric: [{ type: 'flatness', element: { kind: 'face', index: 3 }, value: 0.05, diameterZone?: false, datums?: ['A'] }],
  },
});
```

- `dimensions: 'all'` (или без поля) — все измерения без допусков, только номинал; массив — выбранные
  с допуском: `class` берёт отклонения ISO 286 для номинального размера (диаметр для радиуса с
  `diameter: true`), `upper`/`lower` — явные отклонения в мм (в градусах для угла); класс вместе с
  отклонениями — `InvalidInput`. Висячее измерение, площадь, неизвестный класс, `upper < lower` —
  `InvalidInput` с названием измерения.
- Записываются `DIMENSIONAL_LOCATION` (расстояние), `ANGULAR_LOCATION` (угол), `DIMENSIONAL_SIZE`
  (диаметр, радиус, длина дуги) с `PLUS_MINUS_TOLERANCE`; допуски формы и расположения —
  `FLATNESS_TOLERANCE`, `PARALLELISM_TOLERANCE` и остальные 15 видов ISO 1101 с базами
  (`DATUM`, `DATUM_REFERENCE_COMPARTMENT`, `DATUM_SYSTEM`). Тип допуска — по названию
  (`flatness`, `position`, …; список в `bendcore_kernel_api.d.mts`).
- Схема: без явного `schema` при наличии PMI пишется AP242; явная `AP214` — `InvalidInput`. PMI
  в IGES, STL и других форматах — `InvalidInput` (WASM) или `Unsupported` (ядро).
- Индексы граней и рёбер — по конечной форме, как везде в API; ядро пересчитывает их в
  `TopologyIndex` экспортируемой формы через сам подэлемент.

**Особенность OCCT.** Класс допуска (`LIMITS_AND_FITS`) OCCT пишет со сдвигом квалитета на два
(IT7 записывается как «9»), поэтому класс в файл не пишется: допуск передаётся числами
`PLUS_MINUS_TOLERANCE`, а класс остаётся в отчёте вызывающего. Допуски в файле детали не хранятся —
они задаются при экспорте, формат файла не меняется.

PMI в файл не читается обратно (`readStepAssembly` его пропускает); геометрия после записи
читается как прежде.

## IGES

Импорт и экспорт — `readIgesAssembly`/`writeIgesAssembly` (`docs/kernel/XCAF_IO.md`), тулкит TKDEIGES.
Корпус проверки — 20 файлов (`tests/corpus/generated/*.igs`, 12 в режиме тел и 8 в режиме
поверхностей; параллелепипед, цилиндр, труба, усечённый конус, сфера, тор, пластина с отверстием и со
скруглёнными углами, уголок, параллелепипед со скруглёнными рёбрами, два тела). Эталон каждого —
формула модели из `tests/corpus/generate_corpus.cpp` (объём и площадь), не результат чтения.
Тор в режиме поверхностей не записывается (`Unsupported`, раздел IGES в `XCAF_IO.md`).

## Проверки

| Проверка | Файл | Эталон |
|---|---|---|
| PMI: привязка к граням, номиналы, отклонения H7/k6, угол в радианах, базы, ошибки | `tests/kernel/test_kernel_pmi.cpp` (4) | собственный разбор текста STEP, геометрия граней |
| glTF/OBJ в ядре: число треугольников и вершин куба, метры и Y вверх, стрела прогиба цилиндра, цвета, сборка | `tests/kernel/test_kernel_mesh_formats.cpp` (9) | формулы, собственные чтецы GLB/glTF/OBJ/MTL |
| IGES: 20 файлов, запись→чтение 13 моделей в двух режимах | `tests/kernel/test_kernel_iges.cpp` (9) | объём и площадь по формулам |
| WASM: те же форматы из документа детали, 3MF и ZIP читаются `zipfile` Python, STEP PMI читается ядром | `tests/wasm/exchange_level2.test.mjs` (16) → ctest `wasm_exchange_level2` | формулы: объём, площадь, габарит, число треугольников и стрела прогиба |
| WASM: IGES корпус из 20 файлов с площадью | `tests/wasm/exchange.test.mjs` → `wasm_exchange` | `manifest.json` |
| Интерфейс: форматы, пресеты, строки PMI | `src/ui/exchange/__tests__/exchange.test.ts` | — |
| Playwright | `tests/e2e-modeling/exchange_level2.spec.ts` | число треугольников, файл по ссылке |

## Сборка OCCT

Три тулкита добавлены в `third_party/occt_toolkits.txt`: `TKRWMesh`, `TKDEGLTF`, `TKDEOBJ`. Для
записи glTF OCCT собирается с RapidJSON (`-DUSE_RAPIDJSON=ON`, заголовки в `third_party/rapidjson`);
`third_party/build_occt.sh` и `build_occt_wasm.sh` делают это сами. К уже собранной установке
тулкиты добавляет `third_party/build_occt_extra.sh native|wasm|wasm-mt` (компилирует только эти три
тулкита и копирует заголовки; полная пересборка OCCT не нужна). См. `docs/kernel/OCCT_BUILD.md`.

## Ограничения и что требует человека

- Параметры PMI не хранятся в файле детали: допуски задаются при каждом экспорте (диалог запоминает
  их только на время сеанса). Хранение в файле потребует v13 и не входит в C4.
- Цвета граней в документе детали отсутствуют: цвет файла — цвет материала. Цвета сборки
  (`AssemblyDocument`) пишутся полностью.
- Файлы glTF, OBJ, 3MF и STEP AP242 PMI проверены собственными чтецами и `zipfile`; открытие в
  сторонних программах (Blender, MeshLab, CAD-системы с PMI) человеком не проверялось.
- Нормы: ISO 286-1/-2 (допуски), ISO 1101 и ASME Y14.5 (допуски формы), ISO 10303-242 (PMI),
  glTF 2.0, 3MF Core 1.x — в `docs/STANDARDS_VERIFICATION.md`, статус «требует человека».
- Класс допуска ISO 286 не попадает в STEP из-за сдвига квалитета в OCCT (выше).
- Тор в IGES в режиме поверхностей (выше).
