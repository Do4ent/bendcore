# Таблицы стандартов и база материалов в JSON

Этап F5a (вопросы 25, 49, 50 плана `OPEN_ISSUES_PLAN.md`); F5b добавил таблицы `spherical-roller` (ГОСТ 5721) и `spring-position` (позиции пружин, пустая) и схемы библиотеки.

**Состояние.** Программа читает таблицы и материалы из JSON: файлы встраиваются при сборке
(`cmake/assembly_standard_data.cmake`, native и WASM, без чтения с диска). Источник истины —
`data/standards` и `data/materials`; массивов в C++ нет. Перенос проверен тестом
`standard_data_transfer`: снимок всех значений, 21 марки и 719 моделей, записанный до удаления массивов
(`tests/assembly_v2/golden/standard_transfer.json`; размеры точно, объём и масса 1e-9). Снимок
сравнивает всё, что человек не менял: значения и модели таблицы с `tableVersion != 1` (и построенного по
ней) и марка с `version != 1` исключаются, тест печатает список исключённого; у сверенной таблицы или
марки не сравнивается и статус сверки. Пропускается тест, только когда изменено всё.

## 1. Раскладка файлов

| Путь | Содержимое |
|---|---|
| `data/standards/schema/standard_table.schema.json` | JSON Schema (draft 2020-12) таблицы стандарта |
| `data/standards/<tableId>.json` | 56 таблиц, 935 строк (таблица ниже); таблицы `belt-power-gost1284` и `spring-position` (позиции пружин ГОСТ 13766–13776, F5b) пустые |
| `data/materials/schema/material_set.schema.json` | JSON Schema набора материалов |
| `data/materials/<категория>.json` | 5 файлов, 21 марка: `steel`, `stainless_steel`, `aluminum`, `titanium`, `plastic` |
| `include/bendcore/assembly_v2/standard_data.hpp` | загрузчик: уровни, проверка схемы, версии и отпечатки строк |
| `scripts/check_standard_data.py` | проверка схем и уникальности |
| `data/library/schema/library_table.schema.json`, `library_file.schema.json` | схемы строк библиотеки пользователя (`bendcore-library-table`) и файла библиотеки (`bendcore-library`), F5b; не таблицы стандартов (`FASTENERS.md`, 18) |

Файл `data/bending_profiles.json` (оснастка трубогибов, не материалы) к этим таблицам не относится. Старый `data/materials.json` (33 записи, другая схема, единицы ГПа, значения без источника) удалён в F5b: ни один файл кода его не читал (`git grep`), установщик Electron не упаковывал каталог `data/` (`package.json`, `build.files` — `dist`, `node_modules`, `package.json`), список марок трубного приложения зашит в `src/ui/TubeDialog.tsx` и `src/ui/NewTubeDialog.tsx`.

| Таблицы | Файлов | Код, который читает |
|---|---|---|
| Семейства `StandardFamily`; `tableId` = идентификатор семейства (`ball-radial`, `o-ring-gost`, …) | 31 | `src/assembly_v2/fasteners/` (`standard_parts`, `bearings`, `roller_bearings`, `hardware`, `springs`, `shaft_connections`) |
| Крепёж `FastenerStandard` (`hex-bolt-*`, `socket-screw-*`, `hex-nut-*`, `plain-washer-*`, `spring-washer-*`, `parallel-pin-*`) | 12 | `fasteners/tables.cpp`, ряды длин — `smart.cpp` |
| Шаги резьбы (`thread-pitch-metric`) | 1 | `fasteners/tables.cpp` |
| Шпонки призматические (`key-parallel-gost23360`) | 1 | `fasteners/keys.cpp` |
| Трубы и фитинги (`pipe-*`, `elbow-*`, `tee-*`, `reducer-*`, `cap-*`, `flange-*`) | 8 | `piping/tables.cpp` |

## 2. Формат таблицы стандарта

```json
{
  "$schema": "schema/standard_table.schema.json",
  "format": "bendcore-standard-table", "formatVersion": 1,
  "tableId": "thrust-ball", "family": "thrust-ball", "kind": "standardPart",
  "standards": [{"designation": "ГОСТ 7872-89", "edition": "1989"}, {"designation": "ISO 104", "edition": null}],
  "units": {"length": "mm"},
  "tableVersion": 1,
  "source": "по памяти, без доступа к тексту стандарта",
  "verification": {"verified": false, "verifiedBy": null, "verifiedAt": null, "clause": null},
  "rows": [
    {"designation": "8104", "aliases": ["51104"], "values": {"d": 20, "D": 35, "T": 10, "r": 0.3},
     "verification": {"verified": false, "verifiedBy": null, "verifiedAt": null, "clause": null}}
  ]
}
```

- `kind`: `standardPart`, `fastener`, `threadPitch`, `key`, `pipe`, `fitting`, `beltPower`, `springPosition`. Только
  таблицы `beltPower` и `springPosition` могут быть пустыми (`rows: []`). `springPosition` — позиции пружин
  (`FASTENERS.md`, 15.1): строка — `designation` («13766-12»), `series` (класс и разряд, «1-1») и `values` `F3`, `d`, `D1`, `c1`,
  `s3`; загрузка проверяет самосогласованность строки (`c1 ≈ G·d⁴/(8(D1−d)³)`, `s3 ≈ F3/c1`, допуск 5 %). `beltPower`: мощность на ремень P0 по ГОСТ 1284.3 (`GENERATORS.md`, 3.2), строка —
  `series` (сечение Z, A–E) и `values` `d1`, `n` (мин⁻¹), `p0` (кВт).
- `standards[].edition` — год из обозначения в коде (`-89` → 1989); у ISO и DIN без года — `null`.
- Единицы длины — мм. Без единиц: числа зубьев и витков (`z`, `n` у пружин; `n` у корончатой гайки —
  ширина прорези, мм), `pn` — номинальное давление, `n` у фланца — число отверстий, `dn` — Ду.
- `designation` строки — ключ, который принимает код (`standardDesignations`); `aliases` — другие
  обозначения той же строки (ISO 511xx, ISO 15 у роликовых). Обозначения и алиасы уникальны в таблице
  (`x-uniqueKeys` в схеме; JSON Schema это не выражает, проверяет скрипт).
- `values` — только табличные константы. Числа перенесены из исходников без округления.
- Дополнительно у строки: `lengths` (ряд длин типоразмера), `strengthClasses`, `series` (прямобочные
  шлицы: л, с, т), `finePitches` (шаги резьбы). Ряд длин болтов, винтов и шпонок — `lengths` таблицы.
- `massKg` (необязательно) — масса единицы по стандарту, кг. Вносит только человек; тест `fasteners_standard_data` сверяет с ней массу модели (допуск 2 %).

### Значения, которые вычисляет код и которых нет в JSON

| Таблица | Вычисляются |
|---|---|
| Пружины | `D`, `c1`, `F3`, `s31`, `n1`, `t`, `l0`, `l3` из `d`, `D1`, `n` (`springs.cpp`: G = 78500 МПа, τ = 560 МПа) |
| Эвольвентные шлицы | `dp`, `db`, `s`, `da`, `df`, `Da` из `D`, `m`, `z` |
| Установочный винт с конусом | `dt` = 0,1·d |
| Корончатая гайка | `D1` = d − 1,082532·P |
| Сегментная шпонка | `l` = 2·√(h·(D − h)) |

Условная внутренняя геометрия (тела качения, борта, проушины) и плотности остаются в коде: стандарты
их здесь не задают. Ряды длин семейств (шплинты, заклёпки, винты, шлицы) вычислены по правилам кода и
записаны в `lengths` строки. Значения, принятые по другой таблице (ГОСТ 13942 по DIN 471, шплинты
ГОСТ 397 по ISO 1234, 12xx/13xx по сериям 02/03 и т. п.), записаны в каждом файле отдельно, чтобы их
можно было сверить и исправить независимо.

## 3. Формат набора материалов

Заголовок: `format` = `bendcore-material-set`, `formatVersion`, `category`, `materials[]`. Поля марки
повторяют `bendcore-materials` (`material.cpp`): `id`, `name`, `category`, `density_kg_m3`,
`young_modulus_mpa`, `poisson_ratio`, `yield_strength_mpa`, `thermal_conductivity_w_mk`, `color`
(`#RRGGBB`), `source`, `verified`. Отсутствующее свойство — поле не записывается. Диапазоны в схеме
те же, что в `validateMaterial`.

Новые поля: `designation` (обозначение марки для основной надписи и спецификации), `standard`,
`edition`, `version` (версия данных марки), `verifiedBy`, `verifiedAt`, `clause`. Поле `builtIn`
структуры `Material` не хранится: его задаёт способ загрузки.

`designation` заполнено у 12 марок из 21 — только там, где оно целиком следует из `name`. Редакции
(`edition`) не заполнены ни у одной: в `name` их нет.

## 4. Проверки

```
python3 scripts/check_standard_data.py      # схемы и уникальность; ctest standard_data_schema и Jest
ctest -R "standard_data|fasteners_checklist_current"
```

Проверяющий схем есть в двух местах с одним набором ключевых слов: в скрипте и в C++
(`kernel::jsonSchemaViolations`, им проверяются загружаемые файлы). Неизвестное ключевое слово — ошибка.
`scripts/check_standard_data.py` проверяет и таблицы библиотеки (`tests/assembly-fixtures/library_*table.json`,
`*.bclib.json`): схему, совпадение `tableId` с `source` детали и то, что каждый ключ `values` — переменная детали; отказ
на неверном `tableId` проверяет `tests/data/standardData.test.ts`, а `data::loadTable` отвергает такую таблицу
(`test_library_table.cpp`). Чек-лист `docs/qa/STANDARD_TABLES_CHECKLIST.md` печатается из встроенных JSON
(`scripts/gen_standard_checklist.sh`): несверенные строки таблиц и материалов по полям, сверенные только
считаются.

## 5. Сверка и дополнение человеком

1. Открыть действующую редакцию стандарта и файл `data/standards/<tableId>.json`.
2. Сравнить строку. В `verification` записать `verified: true`, `verifiedBy`, `verifiedAt`
   (ГГГГ-ММ-ДД), `clause` (пункт или таблица). Без трёх последних полей схема не примет `true`.
   `verification` таблицы ставится, когда сверены все строки, ряды и редакция.
3. Массу единицы, если стандарт её даёт, внести в `massKg`.
4. Для материала: заполнить `designation`, `standard`, `edition`, сверить свойства, поставить
   `verified` и три поля сверки; при изменении свойств увеличить `version`.
5. Расхождение со стандартом или новый типоразмер — правится сам JSON, `tableVersion` увеличивается.
6. Пересоздать чек-лист, запустить проверки раздела 4.

Без пересборки свой типоразмер или исправление добавляется файлом того же формата (раздел 6).

## 6. Приоритет источников

«Проект → пользователь → встроенные». Таблицы пользователя и проекта имеют ту же схему; строка с тем
же `tableId` и `designation` (материал — с тем же `id`) заменяет строку уровнем ниже целиком, новые
добавляются. Файл с ошибкой схемы не загружается целиком, с отчётом. Таблица с неизвестным `tableId`
отклоняется: новое семейство требует модели в коде.

| Уровень | Где хранится | Как загружается |
|---|---|---|
| встроенный | программа и WASM | при сборке |
| пользователь | `localStorage` браузера (`bendcore.userMaterials`, `bendcore.userStandardTables`) | в каждый новый модуль WASM (`src/ui/app/dataLibrary.ts`) |
| проект | файлы набора проекта D3: `bendcore-materials`, `bendcore-standard-table` (вид `data`, всегда входят в пакет) | при «Собрать» и открытии набора; открытие другого документа их убирает |

В панели «Стандартные изделия» показаны статус сверки строки и семейства и источник строки; там же
загружается таблица пользователя с отчётом схемы и убирается.

## 7. Версия таблицы в сборке

Определение вставленного изделия (стандартные изделия, крепёж, шпонки, подшипники) хранит
`"standard": {table, designation, tableVersion, digest, length?, pitch?, chamfer?, execution?,
strengthClass?}` (формат сборки 33). `digest` — отпечаток значений строки, поэтому изменение видно и без
увеличения `tableVersion`. «Обновить стандартные изделия» (`updateStandardParts`) перестраивает только
изменившиеся: вхождения и сопряжения сохраняются (элементы ищутся по именам), заданное человеком имя не
меняется, операция отменяется одним шагом. Строки, которой больше нет, деталь не теряет — она попадает в
список необновлённых. Изделия, вставленные до формата 33, записи не имеют и не обновляются.

Таблицы труб и фитингов версию в деталях не хранят: трубопровод перестраивается своей командой по
текущим таблицам. Таблицы жгутов (`src/assembly_v2/harness/`) и прочие расчётные константы остаются в коде.

## 8. Требует сверки человеком

- Все 56 таблиц (встроенные `belt-power-gost1284` и `spring-position` пусты — данные вносит человек) и все 21 марка: `verified = false`, значения записаны по памяти.
- `designation` отсутствует: S235 и S355 (нет группы качества, например JR или J2) и 7 пластиков
  (ABS, PA6, POM-H, PC, PMMA, PTFE, PP — в `name` нет марки).
- `standard` отсутствует: 6061-T6, 2024-T3, 7075-T6, Ti-6Al-4V, EN AW-6082 T6, EN AW-5083, пластики.
- `designation` «С245», «Сталь 45», «12Х18Н10Т», «АМг6» — запись кириллицей латинского `name`;
  редакции стандартов и полную форму обозначения подтвердить.
