# Внешний корпус STEP сторонних CAD

Каталог `tests/corpus/external/`. Цель — проверить импорт STEP на файлах, записанных не нами
(CATIA V5, Pro/ENGINEER, NX, I-DEAS, CoCreate, Inventor, FreeCAD, Euclid, Open CASCADE/Datakit,
NIST MBE PMI), против данных самих файлов, а не против нашего кода.

## Состав (97 файлов)

| Источник (группа) | Файлов | Лицензия | Где лежат |
|---|---|---|---|
| `nist-pmi` — NIST MBE PMI CTC/FTC/STC (AP203, AP203 с PMI, AP242 ed. 1–3) | 33 | NIST: «The test cases, CAD models, and STEP files can be used without any restrictions» (страница NIST MBE PMI) | до 1,3 МБ — в git, остальные — загрузка |
| `caxif` — библиотека CAx-IF (AS1, DM1, IO1, S1, SG1: CATIA V5, Pro/E, NX, I-DEAS, CoCreate, Datakit) | 44 | явной лицензии нет | только загрузка |
| `nist-d2mi` — NIST D2MI (NX) | 5 | отчёт подрядчика NIST GCR 15-1009, разрешения нет | только загрузка |
| `occt-import-js-tests` (FreeCAD, Inventor, NX, Autodesk Translation Framework) | 10 | LGPL-2.1 (репозиторий) | только загрузка |
| `occt-data` (OCCT, Euclid) | 2 | LGPL-2.1 | только загрузка |
| `mayo-inputs` | 2 | BSD-2-Clause | в git |
| `cadquery-testdata` | 1 | Apache-2.0 | в git |

В git — 21 файл (11 МБ). Файлы без подтверждённой лицензии на распространение и файлы больше
1,3 МБ не хранятся: `fetch.py` скачивает их по закреплённому адресу (архив NIST с SHA-256,
либо `raw.githubusercontent.com/<репозиторий>/<коммит>/<путь>`) в кэш вне git
(`$BENDCORE_CORPUS_CACHE`, по умолчанию `~/.cache/bendcore-corpus`) и сверяет SHA-256 каждого
файла с `corpus.json`.

### Системы-источники

Система берётся из полей `FILE_NAME` (`originating_system`, `preprocessor_version`). NIST
удалил эти поля из своих файлов (README архива), поэтому 33 файла NIST записаны как
«NIST (CATIA/NX/Inventor/Creo/SolidWorks; соответствие файл-система NIST удалил)»: страница
NIST перечисляет эти пять систем, но не сопоставляет их файлам.

| Система | Файлов |
|---|---|
| NIST (система в файле не указана; CATIA V5, NX, Inventor, Creo, SolidWorks) | 33 |
| Pro/ENGINEER (Creo) | 15 |
| CATIA V5 | 14 |
| Siemens NX (Unigraphics через Theorem; NX 8; D2MI) | 17 |
| FreeCAD (OCCT) | 8 |
| Open CASCADE (Datakit) | 3 |
| Euclid (Matra Datavision) | 2 |
| I-DEAS, CoCreate Modeling, Autodesk Inventor, Autodesk Translation Framework, CadQuery | по 1 |

Файлов с эталонным объёмом (validation properties) — 28, сборок (есть NAUO) — 21.

## Эталон

`step_extract.py` разбирает текст Part 21 сам (без OCCT, без кода bendcore) и извлекает:

- заголовок, изделия, вхождения `NEXT_ASSEMBLY_USAGE_OCCURRENCE` (id, имя, родитель, потомок);
- положение потомка из `CONTEXT_DEPENDENT_SHAPE_REPRESENTATION` + `ITEM_DEFINED_TRANSFORMATION`
  (какое из двух представлений относится к потомку, определяется по
  `SHAPE_DEFINITION_REPRESENTATION`, не по порядку аргументов), в мм;
- число `MANIFOLD_SOLID_BREP`/`BREP_WITH_VOIDS` и граней их оболочек по изделиям и с учётом
  вхождений (обход дерева сборки);
- геометрические проверочные свойства исходной CAD (CAx-IF Recommended Practice for Geometric
  Validation Properties): объём, площадь поверхности, центр масс — с пересчётом единиц файла
  (дюйм, `DERIVED_UNIT_ELEMENT`, SI-приставки) в мм.

Самопроверка разбора — `tests/qa/test_step_extract.py` (ctest `corpus_external_extract_selftest`):
синтетический файл в дюймах с поворотом, где ответы получены вручную из определения единиц и
матриц; и соответствие `corpus.json` свежему разбору локальных файлов.

## Тесты

| ctest | Что |
|---|---|
| `corpus_external_committed` | файлы из git, без сети |
| `corpus_external_fetch` | `fetch.py sync --best-effort` (фикстура; без сети выходит с 0) |
| `corpus_external_fetched` | загружаемые файлы; **пропуск (код 77) с причиной**, если ни одного нет |
| `corpus_external_extract_selftest` | самопроверка разбора STEP и актуальности `corpus.json` |
| `wasm_kernel_external` | WASM под node, файлы из git (сборка Emscripten) |

`test_step_external` на каждый файл (SHA-256 с манифестом, затем):

| Проверка | Эталон |
|---|---|
| `read` | `readStep` и `readStepAssembly` без ошибки (файл без B-Rep — чистый отказ с кодом) |
| `counts` | тел = числу в файле с учётом вхождений; граней не меньше `ADVANCED_FACE` файла |
| `valid` | `BRepCheck_Analyzer` (`Shape::checkValidity`) |
| `volume`, `volume_adaptive` | validation property «volume», допуск 0,1 % |
| `area`, `area_adaptive` | validation property «surface area», 0,1 % |
| `centroid` | validation property «centroid», 0,1 % диагонали габарита |
| `mass` | масса `computeMassProperties` при 7850 кг/м³ = объём файла × плотность, 0,1 % (плотности в файлах нет; проверяется вычисление массы, не материал) |
| `structure` | имена, число вхождений, прототипы, положения (1e-6 мм) = NAUO файла; корни |

«adaptive» — то же с `relativeTolerance = 1e-7` (адаптивное интегрирование BRepGProp). Для
сборок сверяются свойства деталей (прототипов) и корневой сборки (сумма по вхождениям).

Допустимое расхождение оформляется записью в `known_issues.json` (файл, проверка, причина): оно
печатается как «известное» и не роняет тест. Запись без объяснения недопустима.

## Результат (native, OCCT 8.0.1, `build-qa`)

97 файлов: прошло 95, с известными расхождениями 2 (K3, K4), ошибок 0 (после исправления K1, 2026-12-06; до — 93 и 4). Проверено файлов с validation
properties и сверкой объёма/площади/центра масс — см. таблицу ниже; полный вывод — запуск
`build-qa/test_step_external --corpus tests/corpus/external/corpus.json --known tests/corpus/external/known_issues.json`.

## Находки

- **K1. Стандартное интегрирование объёма/площади на свободных поверхностях неточно** (ядро,
  `src/kernel/analysis/mass_properties.cpp`, `Shape::volumeProperties`). При
  `relativeTolerance = 0` объём реальных деталей NX/I-DEAS отличается от validation property
  исходной CAD: `caxif/s1-tu-203/headback.stp` +1,14 %, `headfront.stp` −1,48 %,
  `dm1-id-214.stp` болт −0,60 %, гайка −0,29 % (площадь болта +0,11 %). С `relativeTolerance =
  1e-7` все значения совпадают с файлом в пределах 0,1 %. Следствие: масса детали с B-spline
  гранями в интерфейсе (вызовы без `relativeTolerance`) может отличаться от CAD до 1,5 %. Для
  инженера ядра: выбирать адаптивное интегрирование автоматически, если у тела есть грани не из
  {плоскость, цилиндр, конус, сфера, тор}; перед этим измерить время на крупных файлах.
  **Исправлено 2026-12-06** (инженер ядра, `docs/kernel/ANALYSIS.md`, «Точность интегрирования»):
  тело со свободной геометрией считается по граням — гауссово правило на аналитических гранях,
  адаптивное (10⁻⁹) на остальных, на NURBS-копии поверхностей выдавливания и вращения. Теперь
  без `relativeTolerance`: headback 5,5·10⁻⁵, headfront 3,4·10⁻⁵, болт `dm1-id-214` 1,6·10⁻⁶,
  гайка 2,8·10⁻⁷ от файла; время на этих файлах — как у гауссова правила (0,004–0,13 с), на STEP
  122 МиБ без свободной геометрии не изменилось. Записи K1 удалены из `known_issues.json`.
- **K2. OCCT разрезает часть граней при чтении**: граней больше, чем `ADVANCED_FACE`
  (+1…+18: `nist_ftc_10_asme1_ap242-e2` +18, `nist_ctc_02_asme1_rc` +1 и др.). Потери граней нет;
  источник — разрезание замкнутых периодических граней/шва в читателе OCCT. Для проверки
  `counts` принято «не меньше».
- **K3. `caxif/as1-oc-214.stp`**: площадь детали `rod` в файле (записал Datakit/OCC 6.1) на 0,135 %
  меньше результата bendcore; та же деталь в `as1-tu-203.stp` (NX) совпадает с bendcore в
  пределах 0,1 %, адаптивное интегрирование результата не меняет (6440,265 против 6440,271).
  Отнесено к эталону файла.
- **K4. `caxif/dm1-id-214.stp` (I-DEAS)**: центр масс сборки `dm1` в файле (31,905; 14,825; 50,0)
  не согласуется с его же свойствами деталей и положениями: расчёт по данным файла даёт
  (33,263; 16,949; 50,0), как bendcore (33,263; 16,949; 50,0). Объём сборки совпадает.
- **K10. `Shape::volumeProperties()` включал свободные оболочки (исправлено)**. В файлах NIST есть
  `MANIFOLD_SURFACE_SHAPE_REPRESENTATION` (открытая оболочка рядом с телом); `BRepGProp::
  VolumeProperties` по всему компаунду давал лишний объём: у `nist_ctc_05_asme1_rd.stp` 12 828 991
  мм³ вместо 12 694 915 (+1,06 %), у `nist_ctc_02_asme1_rc.stp` 47 847 994 вместо 47 101 527
  (+1,58 %); находка в WASM-тесте (`importModel` + `volumeProperties`), в native `computeMassProperties`
  (по телам) ошибки не имел. Исправление в `src/kernel/shape.cpp`: объём суммируется по телам
  (`TopAbs_SOLID`); проверка `volume_whole` в `test_step_external` и node-тест держат результат.
- **K5. `nist_stc_06_asme1_ap242-e3.stp`**: в файле validation properties объёма и площади равны
  нулю (дефект файла NIST); изделие не сверяется, проверяются тела, грани и валидность.
- **K6. Файлы без B-Rep**: `nist_ftc_08_asme1_ap242-e1-tg.stp` (только тесселяция) —
  `readStep` возвращает `OperationFailed: STEP transfer produced an empty shape`, без падения;
  `s1-c5-214`, `s1_pe_214`, `s1-tu-203` (сборки с внешними ссылками на файлы деталей) —
  структура читается и сверяется, геометрии нет.
- **K7. Имя вхождения при пустом имени NAUO**: OCCT подставляет имя прототипа (`NUT::1`,
  `ROD`); `instanceId` совпадает с id NAUO. Проверяется только непустое имя.
- **K8. `nist_ftc_09_asme1_ap242-e1.stp`**: в файле четыре изделия, MANIFOLD_SOLID_BREP нет,
  геометрия — оболочки; читатель возвращает одно тело с 163 гранями (тело строится из оболочки).
- **K9. Сообщение OCCT** `StepReaderData: Unresolved Reference` при чтении
  `nist_stc_10_asme1_ap242-e2.stp`: импорт успешен, значения совпадают.

## Как пользоваться

```bash
python3 -I tests/corpus/external/fetch.py sync              # скачать недостающие файлы в кэш
cmake --build build-occt --target test_step_external
ctest --test-dir build-occt -R corpus_external --output-on-failure
node tests/corpus/external/kernel_external.test.mjs --module build-wasm-qa/wasm_kernel
python3 -I tests/corpus/external/fetch.py update            # сопровождающему: пересчитать corpus.json
```

Добавить файлы: дописать группу в `sources.json` (лицензия — только из подтверждённых,
`redistribute` в записи лицензии), запустить `fetch.py update`, при расхождении — запись в
`known_issues.json` с объяснением, затем обновить `tests/corpus/README.md` и этот документ.

## Не проверено

- Открытие наших STEP в сторонних CAD (в корпусе только чтение их файлов).
- Масса против эталонной CAD с материалом: плотность в файлах не записана (проверяется объём ×
  плотность условного материала).
- SolidWorks, Creo (современный) и Inventor-сборки: отдельных файлов с указанной системой нет;
  NIST не раскрывает соответствие.
- Положения вхождений сверяются с NAUO файла, а не с положениями в сторонней CAD после
  загрузки: файлов с эталонными положениями из GUI CAD нет.
