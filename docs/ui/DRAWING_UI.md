# Редактор чертежа в браузере (`bendcore_drawing_wasm`, `src/ui/drawing/`, `web/drawing/`)

Интерфейс фазы 4 `docs/ROADMAP_GENERAL_CAD.md`: документ чертежа (`docs/drawing/DRAWING_DOCUMENT.md`)
по документу детали или сборки — листы с основной надписью, виды, размеры по выбранным 2D-рёбрам,
шероховатость, допуски формы и расположения, базы, технические требования, позиции, обновление
по модели с отчётом, спецификация, экспорт PDF/DXF/SVG, сохранение и открытие. Вся геометрия —
из ядра: лист на экране — SVG писателя чертежа (`writeSvg`), выбираемые линии — 2D-рёбра видов
(HLR) в координатах листа; JS только отображает их и пересчитывает координаты экрана.

![Редактор чертежа: кронштейн, три вида и изометрия, размер A = 80 после обновления по модели, база А, основная надпись](img/drawing_editor.png)

## Состав

| Файл | Назначение |
|---|---|
| `cmake/wasm_drawing.cmake` | цель `bendcore_drawing_wasm` (подключается из `cmake/wasm_kernel.cmake`), копирование JS API и шрифта, тест `wasm_drawing_document` |
| `src/wasm/drawing_bindings.cpp` | точка входа привязок embind: блок `EMSCRIPTEN_BINDINGS` вызывает `register_<область>()` каждого файла каталога `src/wasm/drawing/` |
| `src/wasm/drawing/*.cpp`, `drawing_internal.hpp` | привязки по областям: `common` (ошибки, шрифт), `enums`, `json_helpers`, `sessions` (сессии чертежа по дескриптору, транзакции, шаги модели), `description` (JSON документа), `creation`, `entry_points` (модель, сохранение), `settings`, `sheets`, `views`, `annotations`, `sections`, `underlay`, `dimensions_edit`, `tables` (таблицы гибов и отверстий, резьба), `history`, `picture`, `specification`, `export`; внутренний заголовок — общие помощники и объявления. Добавить точку входа — функция в файле области и строка в её `register_…()`; JS-контракт (`bendcore_drawing_api.mjs`) не меняется. CMake берёт `src/wasm/drawing/*.cpp` по маске |
| `src/wasm/bendcore_drawing_api.mjs` / `.d.mts` | JS API (`loadDrawingKernel`, `DrawingKernel`, `DrawingHandle`), ошибки — `KernelError` |
| `src/ui/drawing/DrawingEditorApp.tsx` | страница: панели листов, видов, инструментов, аннотаций, модели, обновления, основной надписи; вкладка спецификации; экспорт |
| `src/ui/drawing/tools/*` | инструменты листа: `toolTypes.ts` (интерфейс `ToolDef`, `ToolContext`, параметры `ToolParams`), `registry.ts` (реестр `TOOLS`: одна запись — один инструмент, `TOOL_ICONS` строится из него), `selectTool.tsx`, `dimensionTools.tsx` (размер, цепь, от базы), `markTools.tsx` (шероховатость, допуск формы, база), `annotationTools.tsx` (позиция, резьба), `viewTools.tsx` (выносной элемент, разрез, местный разрез); тест `__tests__/tools.test.tsx` |
| `src/ui/drawing/SheetCanvas.tsx` | лист: SVG ядра, слой 2D-рёбер для выбора, масштаб, панорама, перетаскивание видов |
| `src/ui/drawing/sheetGeometry.ts` | преобразования лист ↔ экран, путь SVG по кривой ядра, точка листа → вид → модель, правила выбора рёбер инструментами, имена файлов |
| `src/ui/drawing/GroupPanels.tsx`, `groupDocuments.ts` | панели групповых документов ГОСТ 2.113: групповой чертёж детали (таблица исполнений, заголовки граф, таблица параметров детали), групповая спецификация сборки (графы по исполнениям) |
| `tests/e2e-drawing/group_documents.spec.ts`, `src/ui/drawing/__tests__/groupDocuments.test.ts` | Playwright и Jest групповых документов |
| `src/ui/drawing/printSheet.ts` | документ печати листа (`@page` = формат листа, SVG в мм, шрифт `@font-face`), печать через скрытый `iframe` |
| `src/ui/drawing/drawingLoader.ts` | загрузка модуля и шрифта (ядру — `setFont`, странице — `FontFace`) |
| `web/drawing/` | `webpack.config.js` (порт 3150, вывод сборки WASM — под `/drawing-wasm/`), `index.html`, `playwright.config.ts` |
| `tests/wasm/drawing_document.test.mjs` | проверка API под node на эталонном кронштейне |
| `tests/wasm/fixtures/bracket.part.json`, `make_bracket_part.mjs` | документ детали «кронштейн» (эталонная деталь 1 `docs/modeling/REFERENCE_PARTS.md`) и его генератор через `bendcore_modeling_wasm` |
| `tests/e2e-drawing/drawing_editor.spec.ts` | сценарий Playwright |
| `tests/e2e-drawing/iso_sheet.spec.ts` | Playwright: третий угол (раскладка видов), оформление ISO 7200 (поля, знак метода в SVG листа, DXF), дополнительный вид со стрелкой, поворот, отмена |
| `tests/e2e-drawing/underlay.spec.ts` | Playwright: подложка DXF — импорт, масштаб в свойствах листа, отмена, удаление, сохранение |
| `src/ui/drawing/__tests__/sheetGeometry.test.ts` | Jest |

## Сборка

```bash
source /root/emsdk/emsdk_env.sh
emcmake cmake -S . -B build-wasm-drawing -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBENDCORE_WITH_OCCT=ON \
  -DBENDCORE_OCCT_DIR=/home/user/bendcore/third_party/occt-install-wasm-checked \
  -DBENDCORE_EIGEN_DIR=/usr/include/eigen3
cmake --build build-wasm-drawing --target bendcore_drawing_wasm
```

Модуль включает `bendcore_drawing_document` и всё, от чего он зависит: документ детали
(дерево операций, эскизы, топологическое именование), документ сборки, построители видов,
аннотации, спецификацию, писатели PDF/DXF/SVG, ядро OCCT. Результат —
`build-wasm-drawing/wasm_drawing/`: `bendcore_drawing.mjs` (клей, `createBendcoreDrawing`),
`bendcore_drawing.wasm` — **21,7 МБ** (`-Oz`, Release; для сравнения `bendcore_modeling.wasm` —
19 627 734 байт ≈ 18,7 МиБ, `bendcore_kernel.wasm` — 12,6 МБ), JS API, `DejaVuSans.ttf` и `DejaVuSans-LICENSE.txt`.
Линковка — как у `bendcore_modeling_wasm` (`INITIAL_MEMORY=128MB`, стек 8 МБ, рост памяти),
без потоков.

## Шрифт

Писатель PDF встраивает TrueType-шрифт, размеры и основная надпись измеряют текст по его
метрикам (`TrueTypeFont`); в нативной сборке шрифт ищется в системе (`findSystemFont`). У модуля
WASM файловой системы нет, поэтому:

1. CMake находит на машине сборки `DejaVuSans.ttf` (`BENDCORE_DRAWING_FONT_FILE`, поиск в
   `/usr/share/fonts/truetype/dejavu` и др.) и копирует его рядом с модулем вместе с текстом
   лицензии (`/usr/share/doc/fonts-dejavu-core/copyright` → `DejaVuSans-LICENSE.txt`). Лицензия
   DejaVu (Bitstream Vera + public domain изменений) разрешает распространение шрифта, в том
   числе вместе с программой, при сохранении текста лицензии; в git шрифт не хранится.
2. Страница загружает файл шрифта по тому же адресу, что и модуль, и передаёт байты ядру:
   `kernel.setFont(bytes, 'DejaVuSans.ttf')` (`TrueTypeFont::fromBytes`; шрифт с запретом
   встраивания отвергается ядром). Тот же буфер регистрируется как `FontFace('DejaVu Sans')`, и
   SVG листа на экране рисуется теми же глифами, что попадут в PDF.
3. Без `setFont` создать чертёж нельзя: `InvalidInput: no font - call setFont() …`. Если шрифт
   не найден при сборке, CMake выдаёт предупреждение, страница показывает ошибку загрузки
   шрифта. Другой шрифт: `-DBENDCORE_DRAWING_FONT_FILE=/путь/LiberationSans-Regular.ttf`
   (SIL OFL 1.1) — тогда SVG будет ссылаться на семейство «DejaVu Sans», а метрики и PDF — на
   выбранный шрифт.

PDF с полностью встроенным DejaVu Sans весит около 0,8 МБ (`EXPORT.md`).

## JS API

```js
import createBendcoreDrawing from './bendcore_drawing.mjs';
import { loadDrawingKernel } from './bendcore_drawing_api.mjs';
const kernel = await loadDrawingKernel(createBendcoreDrawing);
kernel.setFont(fontBytes);
const drawing = kernel.createFromPart(partJson, { properties: { designation: 'РД.10.001', density: 7850 } });
const F = drawing.addView('S1', { kind: 'base', standard: 'front' });
drawing.addView('S1', { kind: 'projected', standard: 'top' });
const pic = drawing.sheetPicture('S1');           // { svg, width, height, views: [{ edges, bounds, anchor, factor, frame }] }
drawing.addDimension('S1', F, [edgeA, edgeB]);    // индексы pic.views[i].edges[k].index
drawing.setVariable('A', 80);                      // перестроение детали; чертёж не меняется
drawing.updateFromModel();                         // { stale: ['S1/D1: 60 → 80'], dangling: [], … }
const pdf = drawing.exportPdf();                   // Uint8Array
drawing.dispose();
```

Через границу WASM передаётся текст JSON; обёртка разбирает его и бросает `KernelError {code,
detail}` с кодом ошибки ядра (`InvalidInput`, `ParseError`, `OperationFailed`, `Unsupported`, …)
или `Disposed`.

| Метод | Что делает |
|---|---|
| `kernel.createFromPart(json, {path, properties, sheet})` | документ детали (`PartDocument::fromJson` + перестроение) → чертёж с одним пустым листом (А3 альбомный по умолчанию) |
| `kernel.createFromAssembly(json, …)` | документ сборки со встроенной геометрией (`AssemblyDocument::fromJson`) + документ спецификации |
| `kernel.load(drawingJson, modelJson)` | открытие сохранённого чертежа с его моделью, отчёт первого обновления |
| `describe()` | ссылка на модель, листы: формат, масштаб, графы основной надписи (заданные и выведенные), виды (определение, масштаб, надпись, габарит), размеры (тип, значение, текст, состояние, причина, `dimensionLine` — первый отрезок размерной линии, `group`/`groupMode`/`groupSpacing` — группа цепочкой или от базы), знаки; `balloons` — все позиции на листе (`id: null` — автоматическая; `view`, `moved` — полка перенесена мышью), `positions` — ручные позиции (`state: ok/dangling`, номер, точка выноски, полка) |
| `sheetPicture(sheet)` | SVG листа (писатель экспорта) и 2D-рёбра видов в мм листа: тип кривой, видимость, класс, индексы ребра/грани модели; привязка вида (`anchor`, `factor`) и его ориентация (`frame`) |
| `addSheet`, `removeSheet`, `setSheet(sheet, {format, multiplier, orientation, scale, title, technicalRequirements, roughnessRemainder, partsList})` | листы ГОСТ 2.301, масштаб ГОСТ 2.302, графы ГОСТ 2.104 |
| `addView(sheet, {kind, standard, parent, side, axonometry, planePoint, sectionKind, markView, detailCenter, detailRadius, scale, position})` | главный вид (по стандартному виду), проекционный (`standard`: сверху/слева/… — сторона по ГОСТ 2.305 и методу проецирования; или `side`), аксонометрия, разрез (в проекционной связи — с `side`), выносной элемент |
| `moveView(sheet, view, x, y)` | центр вида — в точку листа; вид в проекционной связи двигает всю группу (положение главного вида), вид вне связи — только себя, без ограничения ячейкой автокомпоновки (в `position` пишется точка с местом надписи «А–А» `kViewLabelRoom`, так что центр изображения — ровно в (x, y)); перекрытия — предупреждения `warnings` |
| `setView`, `removeView` | масштаб вида вне связи, невидимые линии, положение; удаление вместе с зависимыми видами и аннотациями |
| `addDimension(sheet, view, picks, {offset, tolerance})` | размер по одному или двум выбранным 2D-рёбрам (правила ниже) |
| `setDimension(sheet, id, {offset, tolerance, toleranceDisplay, textOverride, decimals, prefix, suffix, groupLetter})` | изменение размера, поле допуска ISO 286; `groupLetter` — буква размера группового чертежа (пусто — по порядку) |
| `addReferenceDimension(sheet, view, measurement, {id, diameter, offset})` | справочный размер (ГОСТ 2.307 «60*», ISO 129-1 «(60)») по сохранённому измерению модели (`describe().measurements[].id`): элементы измерения сопоставляются с видом ядром (`DrawingDocument::addReferenceDimension`), значение — по виду; `diameter` — диаметр по измерению радиуса; величина не видна на виде в натуральную величину — `KernelError` `Unsupported` с причиной, расхождение с измерением — `OperationFailed`; возвращает id (раздел «Справочный размер из измерения») |
| `addRoughness`, `addTolerance`, `addDatum` | шероховатость ГОСТ 2.309, рамка допуска ГОСТ 2.308, база — на выбранном прямолинейном ребре |
| `setView(sheet, view, {autoBalloons: true})` | позиции ГОСТ 2.109 по спецификации: составная часть — один раз на листе, на первом таком виде, где видна линиями, фигурой сечения или условным изображением подшипника; скрытая — на ближайшем разрезе листа (`movedTo` в отчёте); полки — на одной линии без пересечения выносок, номера по порядку (`docs/drawing/ANNOTATIONS.md`, «Позиции») |
| `setView(sheet, view, {balloonLine})` | линия полок позиций вида: `auto` (справа, иначе слева, сверху, снизу), `right`, `left`, `above`, `below` |
| `setView(sheet, view, {bearings, bearingSymbol})` | подшипники качения в разрезе через ось — условно по ГОСТ 2.420 (по умолчанию `true`); символ `diagonals` (контур с диагоналями) или `rollingElement` (контур с окружностью тела качения) |
| `setView(sheet, view, {fasteners, springs})` | упрощённое изображение крепежа сборки (болты, винты, гайки, шайбы, штифты; ГОСТ 2.315) и пружин сжатия (ГОСТ 2.401) вместо линий модели; по умолчанию `false`; на виде изображаются детали, видимые на нём, в разрезе — с осью в секущей плоскости (не штрихуются); флажки «упрощённое изображение крепежа» и «пружины по ГОСТ 2.401» (`view-fasteners`, `view-springs`) в свойствах вида сборки; формат файла v6 (`docs/drawing/ANNOTATIONS.md`, «Крепёж и пружины») |
| `setView(sheet, view, {hatchMaterial})` | обозначение материала в сечениях вида по ГОСТ 2.306, табл. 1: `metal`, `nonmetal`, `wood`, `glass`, `concrete`, `liquid`, `stone`, `ceramic`, `soil` или `null` — по материалу детали; `describe()` вида — `hatchMaterial` и у разреза `hatchMaterialsShown` (обозначения, выведенные на виде) |
| `setSettings({zones: {enabled, fieldLength}})` | разметка зон на полях листов (ГОСТ 2.104, ISO 5457), длина поля 25…75 мм; после каждого обновления зоны номеров позиций записываются в графу «Зона» спецификации (`specification().sections[].items[].zone`); `describe().zones`; правка, отменяется |
| `setSheet(id, {format, multiplier})` | формат листа: основной `A0`…`A4` и кратность табл. 2 ГОСТ 2.301 (`A4` × 3…9 и т. д.; недопустимая — ошибка «GOST 2.301 has no format»); в оформлении ISO — удлинённый формат ISO 5457 |
| `arrangeBalloons(sheet, view?)` | «Разнести позиции»: ручные позиции листа (или вида) — `arranged`, их полки ставятся вместе с автоматическими позициями вида на одну линию (`DrawingDocument::arrangeBalloons`); результат `{arranged, views: [{view, line, ordered, crossings}]}` |
| `addBalloon(sheet, view, pick, {id, at})` | ручная позиция с линией-выноской: точка выноски — на выбранном ребре детали сборки (середина самого длинного видимого прямого участка или середина дуги), полка — в точке листа `at` (по умолчанию на 12 мм правее и 8 мм выше точки выноски); номер — позиция детали этого ребра в спецификации, пересчитывается при каждом обновлении. Автоматические позиции листа пропускают детали, у которых есть ручная. Для чертежа детали — `InvalidInput` |
| `setBalloon(sheet, id, {at})` | перенос полки (`at: null` — на место по умолчанию); снимает признак `arranged` |
| `setAutoBalloon(sheet, view, definition, {at})` | перенос полки автоматической позиции составной части `definition` на виде `view` (из `describe().balloons`: `view`, `definition`): полка остаётся в точке `at` вне линии полок, выноска — к ближайшей точке части; `at: null` — обратно на линию (`DrawingDocument::setAutoBalloon`, `ViewDef::balloonShelves`, сохраняется в файле); `arrangeBalloons` возвращает все такие полки листа на линию |
| `removeAnnotation(sheet, id)` | удаление размера, знака, ручной позиции или размера резьбы |
| `addLocalSection(sheet, view, {points, spline, depth})` | местный разрез ГОСТ 2.305 на главном или проекционном виде: контур — точки листа (переводятся в координаты вида), ломаная или сплайн, глубина — мм от ближайшей к наблюдателю точки модели; проверка контура (≥ 3 точек, без самопересечений) до правки; `removeLocalSection(sheet, view, index)` |
| `addView(sheet, {kind: 'section', …, stepPoints})` | ступенчатый разрез: `planePoint` и ещё точки плоскостей |
| `addDimensionGroup(sheet, view, picks, {mode, direction, offset, spacing})` | размеры цепочкой (`chain`) или от базы (`baseline`, первое ребро — база) ГОСТ 2.307 по ≥ 2 выбранным рёбрам: точки — вершина прямой или центр окружности/дуги (`chainDimensions`, `baselineDimensions` ядра); направление — по первой прямой (вертикальные прямые — горизонтальные размеры); шаг от базы `spacing` — не меньше 7 мм (ГОСТ 2.307, иначе `InvalidInput`); размеры записываются группой (`DimensionItem::group` = `G<n>`): ассоциативны как группа — при обновлении звенья цепочки и порядок линий от базы перестраиваются по модели (`docs/drawing/ANNOTATIONS.md`, «Группа в документе чертежа»); возвращает id |
| `moveDimension(sheet, id, x, y)` | перенос размерного числа в точку листа (`DrawingDocument::moveDimension` → `annotations::moveDimensionTo`); размер цепочки или от базы переносит всю группу (общая линия цепочки, шаг от базы) |
| `arrangeDimensions(sheet, view)` | автокомпоновка размеров вида по ГОСТ 2.307 (`DrawingDocument::arrangeDimensions`); результат `{arranged, crossings, collisions}` — число переставленных размеров и того, что развести не удалось |
| `addThreadNote(sheet, view, {at, toleranceField, offset, leaderAngle, textShift})`, `setThreadNote(sheet, id, {…})` | размер резьбы ГОСТ 2.311 у резьбы вида, ближайшей к точке `at` (до линий наружного диаметра или дуги 3/4); обозначение «M10×1,25LH-6H» |
| `setSettings({projection, sheetStyle})` | метод проекций документа `firstAngle` / `thirdAngle` (`DrawingDocument::setProjectionMethod`: проекционные виды переходят на противоположную сторону родителя, изображения те же; в оформлении ЕСКД третий угол — предупреждение в `warnings`) и оформление листа `eskd` / `iso7200` (рамка ISO 5457, основная надпись ISO 7200 со знаком метода ISO 5456-2); правка, отменяется; `describe().projection`, `describe().sheetStyle`, `describe().sheets[].isoTitleShown` — поля ISO, как они напечатаны (`projectionSymbol`) |
| `setSheet(sheet, {title: {documentType, documentStatus, revision, issueDate, language, department}})` | поля ISO 7200, которых нет в ГОСТ 2.104; владелец, обозначение, наименование, автор и утвердивший — графы `organization`, `designation`, `name`, `developer`, `approver` |
| `addView(sheet, {kind: 'auxiliary', parent, arrowAngle, rotated})` | дополнительный вид ГОСТ 2.305 (п. 5.4–5.6) по стрелке на виде `parent` (по умолчанию главный): `arrowAngle` — направление стрелки, градусы от оси x вида против часовой стрелки (взгляд — в плоскости вида), или `toward` (модель); `rotated` — повернуть («вверх» родителя — вверх листа); `describe()` вида — `letter`, `rotationDeg`, `arrow {tip, tail, direction, letterPosition}`; `setView(…, {rotated})` — только для дополнительного вида |
| `addUnderlay(sheet, bytes, {id, source, unitMm, layers, tolerance, position, scale})` | подложка DXF листа (`docs/drawing/DXF_IMPORT.md`, «Подложка листа чертежа»): `bytes` — `Uint8Array` файла; без `position` габарит, умноженный на `scale` (по умолчанию 1), — по центру рамки; без `id` — «U1», «U2»…; результат — `{id, counts, skipped, dxfWarnings, underlay}` (`counts` по видам LINE, ARC, CIRCLE, POLYLINE, SPLINE, TEXT; `skipped` — непрочитанные типы, `paper space`, `layer off`, `empty text`); правка, отменяется |
| `setUnderlay(sheet, id, {position, scale, source})`, `removeUnderlay(sheet, id)` | сдвиг и масштаб подложки (мм листа на 1 мм DXF), удаление; `describe().sheets[].underlays` — `{id, source, position, scale, entities, bounds {min, max}}` (габарит на листе) |
| `undo()`, `redo()` | отмена/повтор последней правки чертежа (`dd::DrawingHistory`); `describe().history` — `canUndo`, `canRedo`, названия правок (имя метода API), глубина |
| `setSettings({group: {enabled, mass, material, headers}})` | групповой чертёж детали ГОСТ 2.113 (`docs/drawing/DRAWING_DOCUMENT.md`, «Групповой чертёж»): включение (снимок модели — все исполнения таблицы параметров, `snapshotPartConfigurations`), графы массы и материала, заголовки граф по ключу (`null` или пусто — по умолчанию); для сборки — `Unsupported`; правка, отменяется. `describe().group` — настройки, `configurations` (строк таблицы параметров), `table {designations, baseDesignation, columns [{key, header, defaultHeader}], rows, dimensions [{sheet, id, letter, values, texts}]}` после обновления в групповом режиме; у размеров — `groupLetter` |
| `configurations()`, `setConfigurationCell(row, column, value)` | таблица параметров детали (`columns {kind, target, title}`, `rows {designation, fullDesignation, name, cells}`, `active`); ячейка меняет модель (как `setVariable`): все исполнения проверяются (`checkConfigurations`), неисправимое исполнение — `OperationFailed`, таблица восстанавливается; возвращает `checkModel` и новую таблицу; чертёж обновляет `updateFromModel()` |
| `setSettings({groupSpecification: {enabled, layout, columnHeaders}})` | групповая спецификация ГОСТ 2.113 сборки (`docs/drawing/SPECIFICATION.md`): `layout` — `columns` (графы количества по исполнениям) или `variableData`; заголовки граф исполнений (пусто — по умолчанию); `specification().group` — `{designation, layout, configurations, columnHeaders, sections [{items [{position, designation, name, quantities, constant, note}]}]}`; `exportPdf` — листы групповой спецификации. Исполнения компонентов берутся из определений файла сборки (у модуля нет файлов деталей): исполнение детали, ни разу не включённое в сборке, — ошибка «part resolver is empty» |
| `variables()`, `setVariable(name, expr)` | параметры детали; изменение перестраивает деталь и возвращает, что изменится в чертеже (`checkModel`); значение, при котором деталь не строится, отвергается (`OperationFailed`), параметр восстанавливается |
| `setModelProperties({designation, name, material, density})` | свойства детали для основной надписи и массы; материал библиотеки (id или наименование) без плотности — масса по плотности библиотеки |
| `materials()` | библиотека материалов ядра (`kernel::builtInMaterials`): список для формы «Свойства детали» (`model-material-library`) и графы «Материал» основной надписи (`title-material-library`) |
| `setSettings({specificationMassInNote})` | масса деталей в графе «Примечание» спецификации сборки (ГОСТ 2.106, `docs/drawing/SPECIFICATION.md`, п. 7); хранится в файле чертежа, `describe().specificationMassInNote`; у чертежа детали — `Unsupported`; правка, отменяется |
| `checkModel()` / `updateFromModel()` | проверка без обновления / обновление: ревизия, виды пересчитаны и из кэша, изменённые (`stale`) и висячие (`dangling`) размеры и знаки, позиции |
| `specification()` | спецификация ГОСТ 2.106 сборки (для детали — `Unsupported`); у строки — `mass` (кг, масса единицы по материалу детали, `null` — плотность неизвестна) |
| `exportPdf({specification})`, `exportSheet(sheet, 'pdf' \| 'dxf' \| 'svg')` | многостраничный PDF (листы чертежа и спецификации), лист в PDF/DXF/SVG |
| `save()`, `saveModel()` | JSON чертежа (`bendcore-drawing`, версия 2) и модели с текущими параметрами |

**Правка — транзакция.** Каждая правка чертежа копирует определения листов, применяет правку и
обновляет документ по снимку модели, который чертёж показывает сейчас (виды — из кэша). Если
правка или обновление не удались (вид не помещается, секущая плоскость не даёт следа, допуск
расположения без базы, ребро не изображено), определения восстанавливаются, ошибка уходит в JS.
Изменение модели чертёж не трогает: новый снимок берёт только `updateFromModel()`.
Успешная правка (и `setModelProperties`) записывается в историю отмены под именем метода; отказ
не записывается. `undo`/`redo` восстанавливают определения и обновляют чертёж по показанному
снимку; если обновление не удалось, шаг откатывается.

**Отмена и модель.** Изменение параметров модели и обновление по модели — шаги той же истории
(`src/wasm/drawing/sessions.cpp`, `ModelStep` — `drawing_internal.hpp`): `setVariable` и `setConfigurationCell` пишут
документ детали (JSON) до и после, `updateFromModel` — снимок модели, который показывал
чертёж, до и после (шаг пишется, только если модель изменилась; обновление без изменений шагом
не является). Запись истории — обычная (`DrawingEditState`, чертёж не меняется), метка —
`<метод>@<номер>`, в `describe().history` и в ответе `undo`/`redo` номер отрезается. Отмена
`updateFromModel` возвращает чертёж и показываемый снимок: чертёж такой, как до обновления, модель
осталась изменённой (индикатор «Модель изменилась»); следующая отмена `setVariable` возвращает
параметр. Повтор идёт в том же порядке; новая правка очищает повтор. Отвергнутая правка
параметра (деталь не перестраивается) шагом не становится. Не входят: смена настроек
спецификации (разборные подсборки), «Заменить модель…» (начинает историю заново). История живёт в
сессии модуля, но записывается в файл чертежа (`docs/ui/APP_SHELL.md`, «История отмены в файле»)
и после «Прервать»/сбоя восстанавливается повтором журнала («Восстановление после прерывания и
сбоя»): журнал переигрывает те же `setVariable`/`updateFromModel`, поэтому шаги модели
восстанавливаются вместе с остальными; если повтор не сошёлся — история начинается заново.
Тесты: node `tests/wasm/drawing_document.test.mjs` («undo and redo with the model»: ширина
главного вида 60 → 80 → 60 по введённым значениям A, текст модели после отмены совпадает с
исходным побайтно), Playwright `tests/e2e-drawing/undo_model.spec.ts` (в том числе после
сохранения и открытия файла).

**Размер по рёбрам** (`addDimension`, решение в ядре, `src/wasm/drawing/annotations.cpp`):

| Выбор | Размер |
|---|---|
| окружность | диаметр (`⌀`) по ребру |
| дуга | радиус (`R`) |
| два очерка одного цилиндра | диаметр по грани (вид сбоку) |
| две непараллельные прямые | угол |
| две вертикальные (на листе) прямые, прямая и окружность, две окружности по горизонтали | горизонтальный (расстояние по x листа: точки — вершина ребра или центр окружности) |
| две горизонтальные прямые и т. п. | вертикальный |
| параллельные наклонные прямые | ошибка `InvalidInput` (расстояние между наклонными прямыми не ставится) |

Размерная линия ставится снаружи вида: горизонтальный — над видом, если точки в его верхней
половине, иначе под ним; вертикальный — слева или справа. Значение размера — из геометрии вида
(`evaluateDimension`), не из параметров модели; ссылки — устойчивые имена элементов модели.

## Размеры уровня 2 (формат чертежа v5)

Лента, вкладка «Размеры», группа «Фаски, дуги, координаты» (инструменты реестра `tools/level2Tools.tsx`,
число рёбер для выбора задаёт `LEVEL2_PICKS` в `sheetGeometry.ts`; выбор только на одном виде):

| Инструмент (`tool-<id>`) | Рёбра | Результат (стандарт — `docs/drawing/ANNOTATIONS.md`) |
|---|---|---|
| `chamfer` «Фаска» | 2: линия фаски и смежное ребро (или очерк конуса и цилиндра) | «c×α°», выноска (ГОСТ 2.307, п. 4.4.3) |
| `arcLength` «Длина дуги» | 1 дуга | «∩L» (ГОСТ 2.307, п. 4.2) |
| `circleDistance` «Между окружностями» | 2 окружности/дуги/очерка; параметр «Режим»: между центрами, кратчайшее, наибольшее | линейный размер |
| `ordinate` «Координатный» | 2: начало отсчёта и точка; параметр «Ось» X или Y вида | размер от начала (ГОСТ 2.307, п. 4.14, ISO 129-1) |
| `taper` «Конусность» | 1 очерк конической грани | «1:n» со знаком конусности (ГОСТ 2.307, п. 4.4.4) |
| `slope` «Уклон» | 2 прямые | «1:n» со знаком уклона |

Один выбранный ребро для `arcLength` и `taper` сразу создаёт размер; для остальных — после второго.
Инструмент «Размер» получил флажок «Половинный размер» и список «Знак» (нет, Сфера, □, s, глубина):
значение половинного размера — удвоенное расстояние до оси, одна стрелка. В списке размеров листа
для каждого размера доступны знак; для линейных — половинный, стрелки (авто/внутри/снаружи) и место
числа (авто/над линией/на продолжении/на полке); для `circleDistance` — режим. Всё это — вызовы
`addDimension(…, { kind, mode, ordinateY, half, notation, arrows, textPlacement })` и `setDimension`
(`src/wasm/bendcore_drawing_api.d.mts`). На виде развёртки размеры этих типов не ставятся: ядро
отвечает ошибкой (RU/EN-тексты в `kernel.msg.b1l2*`), размер развёртки — в надписи и таблице гибов.

**Осевые линии и штриховка области (формат v8).** Группа «Осевые и штриховка» вкладки «Обозначения»: «Центровая метка»
(`tool-centerMark`: окружность или дуга), «Осевая линия» (`tool-centerAxis`: способ «между рёбрами»/«через точки» — два ребра,
«свободная» — два щелчка на виде), «Осевая окружность» (`tool-centerPitch`: три и более окружностей, кнопка или Enter),
«Скрыть осевую» (`tool-centerHide`: щелчок у автоматической метки или оси; кнопка «Вернуть осевые вида»), «Штриховка области»
(`tool-areaHatch`: щелчок внутри замкнутой области, либо свободный контур — вершины и Enter; угол, шаг, обозначение материала).
Панель листа перечисляет элементы (`center-item-<id>`, `area-hatch-<id>`) с кнопкой удаления; концы свободной оси и вершины
свободного контура — ручки (`handle-centerEnd-<id>-<i>`, `handle-hatchVertex-<id>-<i>`) в режиме «Выбор». Файлы: `tools/center.tsx`,
`tools/areaHatch.tsx`, `tools/registry.ts`, `tools/toolTypes.ts`, `sheetGeometry.ts` (`CENTER_PICKS`, `CENTER_RANGE`),
`drawingRibbon.ts`, значки `center-*`/`area-hatch` в `icons/cad.ts`, тексты `drawing.tool.center*`/`drawing.help.*`/`drawing.center.*`/
`drawing.hatch.*` и `ribbon.tip.tool.*`, сообщения ядра `kernel.msg.w21c*`.

### Штриховка разреза (формат v9)

Инструмент «Штриховка разреза» (`tool-sectionHatch`, вкладка «Обозначения», группа «Осевые и штриховка») задаёт угол,
шаг (1…10 мм), сдвиг (мм листа) и обозначение материала фигуры вида-разреза или сечения; пустое поле — автоматическое
значение. Цель: «фигуре под щелчком» (затравка привязана к элементу модели, элемент следует за моделью) или «всем
фигурам вида»; флажок «Не штриховать» оставляет контур без штриховки. Инструмент работает на виде с фигурой разреза: разрез,
сечение, половина разреза, местный разрез, вырез четверти (W2-4). Щелчок по другому виду сообщает причину и ничего
не меняет. Выключение половины разреза или выреза и удаление последнего местного разреза убирает штриховку вида той же
операцией. У половинного размера флажок «Знак ⌀ (диаметр)» (`dimension-diameter-sign-<id>`) задаёт префикс «⌀». Поля панели: `section-hatch-target|angle|spacing|shift|material|off`. Панель листа перечисляет элементы
(`section-hatch-<id>`, `data-state`, `data-regions`) с кнопкой удаления; у вида-разреза флажок «Зачернять узкие
сечения» (`view-blacken`) ставит порог 2 мм (`setView(..., {blackenBelow})`). В списке обозначений материала вида и
элементов — новые `stone`, `ceramic`, `soil` (`HATCH_MATERIALS`).
JS-интерфейс: `addSectionHatch(sheet, view, spec)`, `setSectionHatch(sheet, id, changes)` (удаление —
`removeAnnotation`), `describe().sheets[].sectionHatches[]` (`state`, `regions`), `describe().sheets[].views[].blackenBelow`,
`shift` у `areaHatches[]`. Ядро — `src/wasm/drawing/section_hatches.cpp`. Файлы интерфейса: `tools/sectionHatch.tsx`,
`tools/registry.ts`, `tools/toolTypes.ts`, `sheetGeometry.ts`, `SheetCanvas.tsx`, `drawingRibbon.ts`, `DrawingEditorApp.tsx`,
значок `section-hatch`, тексты `drawing.sectionHatch.*`, `drawing.help.sectionHatch.*`, `drawing.hatchMaterial.stone|ceramic|soil`,
`drawing.blackenBelow*`, `ribbon.tip.tool.sectionHatch`, сообщения ядра `kernel.msg.a1s*`. Проверки: Jest `tools.test.tsx`,
`sheetFormats.test.ts`, `icons.test.ts`, узловой `tests/wasm/drawing_sections.test.mjs`, Playwright
`tests/e2e-drawing/sections_level2.spec.ts`.

**Свободная геометрия листа (W2-2, формат `kFmtSheetShapes`; `docs/drawing/SHEET_GEOMETRY.md`).** JS-интерфейс: `addSheetShape(sheet, {id?, kind:
'line' | 'circle' | 'arc' | 'polyline', view?, points, closed?, lineType?, layer?})` (точка — `{at: [x, y]}` в мм листа или `{edge, end: 'start' | 'end' | 'center',
offset?}` с привязкой к модели, нужен `view`), `setSheetShape(sheet, id, {lineType?, layer?, closed?, point?: {index, at}})` (переносится только свободная точка),
удаление — `removeAnnotation`, `describe().sheets[].sheetShapes[]` (`state`, разрешённые `points` в мм листа, `anchored[]`). Ядро — `src/wasm/drawing/sheet_shapes.cpp`;
проверка — `tests/wasm/drawing_sheet_shapes.test.mjs`. Сообщения ядра — `kernel.msg.w22s*`.

**Таблицы, обозначения отверстий, общие допуски, координатные размеры от начала.** Группа «Таблицы» ленты: «Таблица
отверстий» (весь вид), «Таблица отверстий по грани» (`tool-holeTable`: первое ребро — грань входа, второе
необязательное — база координат; кнопка или Enter), «Таблица координат» (`tool-coordinateTable`: первое ребро — начало,
остальные — точки), «Упрощённое обозначение отверстий» (`add-hole-notes`, выбранный вид) и `tool-holeNotes` (ребро
грани входа). Группа «Фаски, дуги, координаты»: «Координатные от начала» (`tool-ordinateGroup`, ось X или Y). Панель листа:
список «Общие допуски ГОСТ 30893.1» (`general-tolerances`: нет, f, m, c, v) — строка в технических требованиях.
Вызовы: `addCoordinateTable`, `addHoleNotes`, `addHoleTable({faceEdge, originEdge})`,
`addDimensionGroup({mode: 'ordinate', axis})`, `setSheet({generalTolerances})`. Элементы видны в списке аннотаций
(`coordinate-table-<id>`, `hole-notes-<id>`).

Файл чертежа: версия формата 5 записывается всегда; поля `half`, `circleMode`, `arrows`,
`textPlacement`, `ordinateY`, `notation` — только если заданы. Читатель старше v5 отвечает
«needs format version 5» на типы и поля уровня 2. В таблице исполнений групповых чертежей новые
типы показываются десятичным значением (углы — в градусах/минутах только для `angle`).

## Файл чертежа

Один файл `<имя>.bcdrw.json` (`src/ui/drawing/drawingFile.ts`) — и на стартовой странице
оболочки, и в редакторе чертежа:

```json
{
 "format": "bendcore-drawing-file", "version": 1,
 "modelName": "кронштейн.bcpart.json",
 "drawing": "<JSON bendcore-drawing — DrawingHandle.save()>",
 "model": "<JSON bendcore-part или bendcore-assembly — DrawingHandle.saveModel()>",
 "specification": { "dissolvedAssemblies": ["УВ.02.000"],
                    "groupSpecification": { "enabled": true, "layout": "columns", "columnHeaders": [] } }
}
```

`specification.groupSpecification` — настройки групповой спецификации ГОСТ 2.113
(`setSettings({groupSpecification})`), пишутся, если отличаются от умолчания
(`storedGroupSpecification`); применяются после `load` вместе со списком разборных подсборок.
Групповой чертёж детали хранится в самом документе чертежа (`settings.group`).

`specification` — необязательное поле (пишется только при непустом списке): настройки
документа спецификации сессии, которых нет в документе чертежа, — разборные подсборки
(`setSettings({dissolvedAssemblies})`). Документ спецификации сессии модулем не сохраняется
(`save()` пишет только чертёж), поэтому редактор кладёт список рядом и применяет его снова
после `DrawingKernel.load` — при открытии файла, после «Прервать» (снимок) и после «Заменить
модель…». Признак «изменён» сравнивает документ чертежа вместе с этим списком. Шрифт текста
хранится в самом документе чертежа (`settings.textFont`). Неверный тип поля — ошибка
`invalid` с причиной.

**Почему модель встроена, а не задана относительной ссылкой.** Страница в браузере не может
открыть файл по пути — только файлы, которые выбрал пользователь; черновики, последние файлы и
передача «деталь → чертёж» между вкладками хранят по одному тексту на документ; чертёж должен
открываться ровно на той модели, по которой рассчитаны виды и ссылки размеров (`load` сверяет
хэш модели и сообщает изменения). Ссылка на файл модели потребовала бы при каждом открытии
выбирать два файла и не давала бы гарантии, что выбран нужный. Цена — копия модели в файле
чертежа: изменения, сделанные в файле детали после создания чертежа, чертёж не видит сам.
Для этого есть «Заменить модель…»: чертёж загружается на выбранный более новый файл модели
(`DrawingKernel.load`), отчёт показывает изменённые и висячие размеры; при сохранении в файл
попадает новая модель. Оба документа хранятся строками JSON, а не вложенными объектами, чтобы
ядро получало их байт в байт (числа не проходят через double JavaScript). Нативный формат ядра
(`bendcore-drawing` с `model.path` относительно каталога, `fileModelLoader`) не изменился — это
формат документа чертежа внутри файла и в нативных инструментах.

**Миграция.** Прежний редактор сохранял два файла `*.drawing.json` (`bendcore-drawing`) и
`*.part.json` / `*.assembly.json`. Пара, выбранная вместе («Открыть чертёж…» или «Открыть
файл…» на стартовой странице), открывается как один чертёж с именем `<имя>.bcdrw.json`;
сохранение пишет новый формат. Чертёж прежнего формата без модели — понятная ошибка
(«выберите оба файла»). Черновики и последние файлы прежней оболочки (`{ text: чертёж, model }`)
переводятся при восстановлении (`migrateDrawingDocument`). Файл новой версии формата или с
полями неверного типа — ошибка с причиной.

## Групповые документы (ГОСТ 2.113)

`src/ui/drawing/GroupPanels.tsx` (элементы), `groupDocuments.ts` (строки и изменения настроек).

- **Групповой чертёж детали** — блок «Групповой чертёж (ГОСТ 2.113)» в правой панели (только
  деталь): флажок `group-enabled` (`setSettings({group: {enabled}})`; недоступен, если в таблице
  параметров меньше двух исполнений — подсказка «У детали нет таблицы параметров»), флажки граф
  массы и материала (`group-mass`, `group-material`), строка «Буквенные размеры: A — S1/D1, …»
  (`group-letters`), таблица исполнений (`group-table`; ячейки `group-cell-<строка>-<ключ>`),
  заголовок каждой графы — поле (`group-header-<ключ>`; Enter или уход с поля →
  `setSettings({group: {headers: {ключ: текст}}})`, пусто или текст по умолчанию — сброс,
  `headerChange`). Ниже — таблица параметров детали (`configuration-table`, ячейки
  `configuration-cell-<строка>-<столбец>` → `setConfigurationCell`; чертёж меняется после
  «Обновить по модели», состояние «Модель изменилась» — изменилось любое исполнение). В списке
  аннотаций у размеров в групповом режиме — поле буквы (`dimension-letter-<id>`, `groupLetter`).
  На листе — буквы у различающихся размеров и таблица над основной надписью (SVG ядра).
- **Групповая спецификация сборки** — блок «Групповая спецификация (ГОСТ 2.113)» на вкладке
  «Спецификация»: флажок `group-spec-enabled`, список «Переменные данные» (`group-spec-layout`:
  графы количества по исполнениям / раздел «Переменные данные для исполнений»), таблица
  (`group-spec-table`): позиция, обозначение, наименование, количество по исполнениям
  (`group-spec-qty-<поз.>-<исполнение>`, «–» — нет в исполнении; строка с атрибутом
  `data-constant`), примечание; заголовки граф исполнений — поля `group-spec-header-<i>`
  (`columnHeadersAfter`). Основная таблица вкладки показывает спецификацию активного исполнения
  с номерами групповой (позиции на листе). Настройки групповой спецификации — в документе
  спецификации сессии: файл чертежа хранит их рядом с документами
  (`specification.groupSpecification`, раздел «Файл чертежа»), редактор применяет их после
  открытия.

**Playwright** (`group_documents.spec.ts`): кронштейн с таблицей параметров (РД.10.001 A = 60,
-01 A = 80, -02 без отверстия): размеры A и B щелчками по рёбрам, групповой режим — A → «A»,
B — «50», таблица 60/80/60, «нет» у -02, обозначение -01, текст «РД.10.001-02» в SVG листа;
заголовок «Отверстие» — в SVG; ячейка -01 = 90 → «Модель изменилась» → обновление → 90 в
таблице и на листе; выключение — снова 60. Сборка (модуль сборки в node: корпус, две планки,
брусок с исполнениями; «-01» исключает планку и берёт брусок -01): групповая спецификация —
количества 1/–, –/1, 1/1, 2/1 по позициям, постоянная строка; заголовок «Обл.»; способ
«Переменные данные» — корпус позиция 1; сохранение — `specification.groupSpecification` в
файле, повторное открытие — флажок и заголовок на месте.

## Шрифт текста и разборные подсборки

Настройки документа, которые ядро применяет вызовом `setSettings`
(`src/ui/drawing/documentSettings.ts` — строки интерфейса, `DrawingEditorApp.tsx` — элементы):

- **«Шрифт текста»** в панели листа (`data-testid="text-font"`): «ГОСТ 2.304, тип Б»
  (`gost2304`, однолинейный шрифт ядра, по умолчанию) или «DejaVu Sans» (`truetype`, шрифт,
  переданный `setFont`). Значение списка — `describe().textFont`; выбор вызывает
  `setSettings({textFont})`, ядро пересчитывает листы, спецификация сессии следует шрифту
  чертежа. Это правка чертежа: Ctrl+Z возвращает прежний шрифт. В SVG листа текст шрифта ГОСТ —
  `<path data-linetype="gost2304">` (и прозрачный `<text>` для поиска), TrueType — видимый
  `<text>` (`docs/drawing/EXPORT.md`).
- **Блок «Подсборки»** на вкладке «Спецификация» (для сборки): по строке на каждую запись
  раздела «Сборочные единицы» и на каждый уже разобранный ключ (`subassemblyRows`), флажок
  «разборная» (`data-testid="dissolve-<ключ>"`). Ключ — как у ядра (`componentKey`
  `specification_document.cpp`): обозначение, иначе наименование. Щелчок вызывает
  `setSettings({dissolvedAssemblies})` с новым списком (`toggleDissolved`: отсортирован, без
  повторов); ядро перестраивает спецификацию (ГОСТ 2.106: детали подсборки вместо неё, номера
  сквозные) и автоматические позиции листов. Разобранная подсборка исчезает из таблицы, но
  остаётся в блоке без номера, чтобы флажок можно было снять. Флажок управляемый: показывает
  `describe().dissolvedAssemblies` после вызова.

Отмена (`undo`) восстанавливает состояние правки документа чертежа, куда список разборных
подсборок не входит (он в документе спецификации), поэтому Ctrl+Z после флажка «разборная» его
не снимает — ограничение ядра, записано в разделе «Ограничения».

## Интерфейс

- **Лента** (`src/ui/drawing/drawingRibbon.ts`, устройство — `docs/ui/APP_SHELL.md`, «Лента»).
  Быстрый доступ: «Открыть модель…» (JSON детали или сборки), «Открыть чертёж…» (файл
  `.bcdrw.json` или пара прежнего формата), «Сохранить» (один файл `.bcdrw.json`; имя — по
  обозначению из основной надписи латиницей, иначе по имени модели), Отменить, Повторить,
  инструмент «Выбор». Вкладки:

  | Вкладка | Группы и команды |
  |---|---|
  | Виды | «Главный вид»: направление и **Главный вид** (недоступен, когда главный вид есть); «Проекционные виды»: виды сверху, слева, справа, снизу, сзади, изометрия, диметрия (недоступны до главного вида); «Дополнительный вид»: стрелка, «повернуто», **Дополнительный вид**; «Листовой металл»: **Развёртка**, **Таблица гибов**, **Таблица отверстий**; «Модель»: **Обновить по модели**, «Заменить модель…»; «Подложка»: **Подложка DXF** (файл `.dxf`); «Вид»: **Вписать** |
  | Разрезы | «Разрезы и сечения»: **Разрез**, **Местный разрез**; «Выносные элементы»: **Выносной элемент** |
  | Размеры | «Линейные размеры»: **Размер**, **Цепочка**, **От базы**, **Размер резьбы**; «Компоновка»: **Автокомпоновка размеров** выбранного вида (доступна, когда у вида есть размеры); «Справочные»: **Справочный размер из измерения** (открывает и закрывает панель измерений модели) |
  | Обозначения | «Поверхности и базы»: **Шероховатость** (знак ГОСТ 2.309), **Допуск формы**, **База**; «Позиции»: **Позиция** (только для сборки, иначе затенена с причиной) |
  | Спецификация | «Документ»: **Показать спецификацию**, **Показать лист**; «Позиции»: **Разнести позиции** (сборка с позициями на листе) |
  | Вывод | «Экспорт»: **PDF** (все листы), **DXF**, **SVG** (текущий лист), **PDF листа**; «Печать»: **Печать** |

  Команды видов, «Обновить по модели», «Автокомпоновка размеров» и «Разнести позиции» перенесены
  с левой и правой панелей на ленту с прежними `data-testid`; в панелях остались список видов,
  свойства выбранного вида, отчёт обновления и параметры инструмента.
  ![Автокомпоновка размеров с ленты](img/commands/ribbon/5_arrange_dimensions.png)
- **Справочный размер из измерения** (`reference-dimension`, вкладка «Размеры»,
  `src/ui/drawing/ReferencePanel.tsx`): панель «Справочные размеры из измерений модели»
  (`reference-panel`) над списком аннотаций — список «Вид» (`reference-view`: выбранный вид, иначе
  первый) и сохранённые измерения модели чертежа (`describe().measurements`: измерения, сохранённые
  на странице детали или сборки, `docs/ui/KERNEL_VIEWPORT.md`, «Сохранённые сечения и измерения»):
  строка `measurement-<id>` — подпись, вид измерения, значение (мм с 3 знаками, градусы, мм²; у
  радиуса и диаметр), у радиуса флажок «⌀ диаметр» (`reference-diameter-<id>`), кнопка
  **Поставить** (`reference-add-<id>`) — `addReferenceDimension`, один шаг отмены. Висячее
  измерение или элемент, не найденный в модели чертежа, — кнопка недоступна, причина в строке.
  Если величина не изображается на виде в натуральную величину (площадь, расстояние или ребро
  вдоль взгляда, грань угла не перпендикулярна плоскости вида, окружность сбоку), ядро отказывает,
  причина показывается в строке измерения на языке интерфейса (`reference-error-<id>`, шаблоны
  `refDim*` в `src/ui/app/kernelMessages.ts`), чертёж не меняется. Поставленный размер — в
  списке аннотаций с пометкой «справочный из измерения <id>» (`data-reference`,
  `data-measurement`), без поля допуска; надпись «60*» (ЕСКД) или «(60)» (ISO 7200); на листе ЕСКД в
  технические требования добавляется «* Размеры для справок.». Алгоритм и ограничения —
  `docs/drawing/ANNOTATIONS.md`, «Справочные размеры из измерений модели».
- **Позиции** (ГОСТ 2.109): у выбранного вида сборки — флажок «позиции по спецификации»
  (`setView(…, {autoBalloons})`); инструмент «Позиция» — щелчок по линии детали (точка
  выноски), затем щелчок на листе — место полки (`addBalloon`). Ручные позиции — в списке
  аннотаций с номером («позиция 2»), кнопками «полку — на место по умолчанию» и «удалить»;
  висячая позиция (ребро не видно, деталь подавлена) отмечается. Номера синхронизированы со
  спецификацией: вкладка «Спецификация» показывает у каждой позиции, сколько раз она есть на
  листе, и список позиций без номера на листе. Кнопка **«Разнести позиции»**
  (`arrange-balloons`, под списком аннотаций, если на листе сборки есть позиции) —
  `arrangeBalloons(sheet)`: полки ручных позиций встают на линию автоматических позиций своего
  вида, выноски не пересекаются, номера по порядку; если порядок пришлось нарушить, чтобы выноски
  не пересеклись, в строке состояния — «вид V1: номера не по порядку — иначе пересеклись бы
  выноски». Перенос полки мышью снимает разнесение у этой позиции. Полки автоматических позиций
  тоже перетаскиваются (маркер `handle-autoBalloon-<вид>-<определение>`, `setAutoBalloon`):
  полка остаётся в новом месте, сохраняется в файле, «Разнести позиции» возвращает её на линию.
  Полки не налезают на размеры листа — линия полок обходит размерные и выносные линии и числа
  (`docs/drawing/ANNOTATIONS.md`, «Препятствия»). Список «полки позиций»
  (`view-balloon-line`) в свойствах вида сборки — сторона линии полок. Отменяется Ctrl+Z.
- **Оформление листа и метод проекций**: в панели листа — списки «Оформление листа»
  (`sheet-style`: «ЕСКД (ГОСТ 2.104)» / «ISO 7200») и «Метод проекций» (`projection-method`:
  «первый угол (E)» / «третий угол (A)») — `setSettings`; смена метода переносит проекционные виды
  на другую сторону главного (вид сверху — над главным при третьем угле), строка состояния
  показывает предупреждение ЕСКД. При оформлении ISO форма основной надписи в правой панели —
  поля ISO 7200 (`title-block-iso`, поля `title-iso-<графа>`: владелец, обозначение, наименование,
  тип документа, статус, ревизия, дата выпуска, язык, автор, утвердил, отдел; подсказки —
  значения, выведенные из модели).
- **Дополнительный вид**: под кнопками видов — поле «Стрелка, °» (`aux-angle`, по умолчанию −45),
  флажок «повернуто» (`aux-rotated`) и кнопка «Дополнительный вид» (`add-auxiliary`): вид по
  стрелке на выбранном виде (главном, проекционном, разрезе или дополнительном; иначе — на
  главном). На листе — стрелка с буквой у родительского вида и буква над видом; в списке видов
  повернутый вид подписан «А (повернуто)»; в свойствах вида — флажок «повернуто»
  (`view-rotated`). Отменяется Ctrl+Z.
- **Отмена/повтор**: кнопки «Отменить»/«Повторить» (подсказка — название правки) и Ctrl+Z,
  Ctrl+Y / Ctrl+Shift+Z (`useHotkeys`; в полях ввода клавиши не перехватываются).
- **Печать**: «Печать» — SVG текущего листа (`exportSheet(…, 'svg')`) в документе печати
  `printDocument`: `@page { size: W mm H mm; margin: 0 }` по формату листа, корневой `<svg>` W×H
  мм (1 единица = 1 мм), шрифт DejaVu Sans подключён `@font-face` по адресу модуля; печать —
  `print()` скрытого `iframe`. В диалоге печати нужен масштаб «100 %/фактический размер» —
  размер страницы задаёт документ. «PDF листа» — текущий лист в PDF 1:1 (MediaBox = формат).
  Тестовый хук `window.bendcoreDrawingPrintHook(html)` получает документ вместо диалога.
- **Местный разрез**: инструмент «Местный разрез» — щелчки по точкам границы на виде (контур
  показывается поверх листа), замыкание — щелчок у первой точки, «Готово» или Enter; поля
  «Глубина, мм» и «Сплайн». Разрезы вида — в его свойствах с кнопкой удаления.
- **Ступенчатый разрез**: в инструменте «Разрез» «Плоскости: ступенчатый разрез» — щелчки по
  точкам плоскостей на виде, затем «Создать разрез» (или Enter).
- **Цепочка / От базы**: щелчки по рёбрам одного вида (прямые — их вершина, окружности — центр),
  затем «Проставить» (`group-create`) или Enter; поля отступа и шага (от базы, `group-spacing`,
  не меньше 7 мм по ГОСТ 2.307 — при меньшем кнопка недоступна). В списке аннотаций у размеров
  группы — «(цепочка G1)» / «(от базы G2)» (`data-group`); перетаскивание числа любого из них
  переносит всю группу.
- **Размер резьбы**: инструмент «Размер резьбы» — щелчок у изображения резьбы; поле допуска
  («6H») в панели; в списке аннотаций — обозначение и поле допуска (Enter или уход с поля).
- **Перетаскивание**: в режиме «Выбор» у размерных чисел и полок ручных позиций — маркеры;
  перетаскивание маркера и отпускание вызывает `moveDimension` / `setBalloon`.
- **Разрез «вне связи»**: плоскость — через точку щелчка перпендикулярно виду и его оси x (след
  на виде вертикальный), разрез виден как вид слева от него (`freeSectionFrame`); раньше такой
  разрез получал ориентацию вида спереди, был параллелен виду и не обозначался.
- Перетаскивание вида отменяет выделение текста браузером (`preventDefault`): второе
  перетаскивание, начатое на тексте, выделенном первым, превращалось в перетаскивание браузера,
  и вид не двигался.
- **Свободное размещение видов**: вид вне проекционной связи (разрез и сечение «вне связи»,
  выносной элемент, аксонометрия) перетаскивается в любое место листа — центр изображения встаёт в
  точку отпускания, масштаб («Масштаб вида») не уменьшается до ячейки колонки; перекрытие с
  другим видом, основной надписью, выход за рамку — предупреждение в строке состояния
  («views 'V1' and 'V3' overlap»), не ошибка. «Автоматическое положение» возвращает вид в колонку.
- **Автокомпоновка размеров**: кнопка «Автокомпоновка размеров» (`view-arrange-dimensions`) в
  свойствах вида, у которого есть размеры, — `arrangeDimensions`; если что-то не разведено, в строке
  состояния — «не разведено автоматически: N». Отменяется Ctrl+Z.
- **Размеры на сечении**: линии фигуры сечения (класс `SectionCut`, ссылка на грань) выбираются
  инструментом «Размер» как рёбра: точка привязки — `Section` (середина линии или дуги), окружность
  или дуга сечения — диаметр/радиус грани (`docs/drawing/ANNOTATIONS.md`).
- **Лист**: SVG ядра на белом листе, над ним прозрачный слой рёбер видов. Колесо — масштаб вокруг
  курсора (0,2…60 пикс/мм), средняя кнопка или перетаскивание свободного места листа в режиме
  выбора — панорама. В режиме выбора щелчок по виду выбирает его (рамка), перетаскивание
  перемещает: во время перетаскивания показывается контур вида (всей проекционной группы, если
  вид в связи), при отпускании вызывается `moveView`.
- **Инструменты рёбер**: размер — два щелчка по рёбрам одного вида создают размер; одна
  окружность/дуга — кнопка «Размер» или Enter; щелчок по выбранному ребру снимает выбор, Esc —
  отмена. Шероховатость, допуск, база — один щелчок по прямолинейному ребру; параметры знака —
  в панели «Инструмент» (метод и параметр шероховатости; характеристика ГОСТ 2.308, значение,
  базы; буква базы).
- **Разрез**: щелчок по виду задаёт точку секущей плоскости (точка вида → точка модели
  `x·right + y·up`), положение разреза — сторона от вида (проекционная связь) или вне связи.
  **Выносной элемент**: щелчок — центр окружности, радиус — в панели.
- **Формат листа** (`sheet-format`): полный список ГОСТ 2.301 — основные А0…А4 (табл. 1) и за
  каждым его дополнительные кратные форматы табл. 2 (А0×2, А0×3, А1×3, А1×4, А2×3…×5, А3×3…×7,
  А4×3…×9) с размерами («А4×3 (297×630)»); 24 пункта (`SHEET_FORMATS`, `documentSettings.ts`).
  Выбор — `setSheet(id, {format, multiplier})`; в оформлении ISO 7200 тот же пункт даёт
  удлинённый формат ISO 5457 тех же размеров (`describe().sheets[i].name` — «ISO A4x3»). Рамка и
  основная надпись строятся ядром по размерам листа (`DRAWING_MODEL.md`).
- **Зоны и штриховка по материалу**: флажок «Зоны на полях» (`sheet-zones`) —
  `setSettings({zones: {enabled}})`, длина зоны 25 / 50 / 75 мм (`sheet-zone-length`,
  `{fieldLength}`); разметка рисуется ядром на полях всех листов, графа «Зона» вкладки
  «Спецификация» заполняется по положению номеров позиций (`SPECIFICATION.md`, «Графа «Зона»»).
  У разреза и вида с местным разрезом — список «Штриховка (ГОСТ 2.306)»
  (`view-hatch-material`): «По детали: …» (обозначения, которые ядро вывело по материалам деталей,
  `hatchMaterialsShown`) или вручную — металл, неметалл (пластмасса, резина), древесина, стекло,
  бетон, жидкость (`setView(…, {hatchMaterial})`, `null` — по детали). Материал детали — из
  свойств документа детали (панель «Свойства документа»), у сборки — материал каждой детали.
- **Левая панель**: листы (вкладки, добавление, формат, ориентация, масштаб), виды (кнопки
  главного, проекционных видов сверху/слева/справа/снизу/сзади, изометрии и диметрии; список;
  свойства выбранного вида — масштаб вне связи, невидимые линии, автоматическое положение,
  удаление), аннотации (список размеров со значением и полем допуска, знаки, удаление),
  технические требования, знак «остальное»; «Подложки DXF» (если есть) — у каждой подложки
  имя файла, число примитивов, поля X, Y (точка листа начала координат DXF, мм) и «Масштаб»
  (Enter или уход с поля — правка `setUnderlay`), удаление.
- **Правая панель**: параметры модели (изменение — Enter или уход с поля), свойства детали;
  «Обновление по модели» — состояние («Модель изменилась: видов к пересчёту …» или «Чертёж
  соответствует модели»), кнопка «Обновить по модели», отчёт: ревизия, виды пересчитанные и из
  кэша, изменённые размеры («S1/D1: 60 → 80»), висячие размеры и знаки с причиной; основная
  надпись — графы 1–4, 9 и подписи (пустые графы 1, 2, 3, 5 заполняются из модели — подсказка
  в поле). **Материал из библиотеки**: в форме «Свойства детали» — список библиотеки ядра
  (`model-material-library`; выбор подставляет наименование и плотность, «Применить» —
  `model-apply` → `setModelProperties`; графа «Материал» и масса основной надписи — по ним); у
  графы «Материал» основной надписи — такой же список (`title-material-library`): выбор
  подставляет наименование в графу (ручная правка надписи, масса не меняется). Поля текста
  остаются ручной правкой; список показывает «как введено», если текст не из библиотеки.
- **Вкладка «Спецификация»**: таблица ГОСТ 2.106 сборки по разделам с колонкой «на листе»
  (число позиций с этим номером на текущем листе) и сводкой «На листе позиций: N · позиций в
  спецификации: M», «Без позиции на листе: …»; для детали — причина, почему спецификации нет;
  для сборки — флажок перечня составных частей на листе. Колонка «Масса, кг» (`spec-mass-<поз.>`,
  `data-value` — масса в кг) — масса единицы составной части по материалу её детали; флажок
  «Масса в графе «Примечание»» (`spec-mass-in-note`) — `setSettings({specificationMassInNote})`.
- Строки интерфейса — словарь `src/ui/app/messages/drawing.ts` (RU/EN, `docs/ui/APP_SHELL.md`,
  «Локализация»).
- **Строка состояния**: результат последнего действия; ошибка ядра — с кодом (`role="alert"`).
- `window.bendcoreDrawingEditor` — состояние страницы для тестов (описание документа, отчёт,
  выбор).

### Рёбра в продольном разрезе (формат v9, A1b)

У выбранного вида-разреза флажок «Рёбра в продольном разрезе не штрихуются» (`view-ribs-unhatched`, `setView(..., {ribsUnhatched})`):
фигура ребра жёсткости (операция «Ребро»), рассечённого вдоль, остаётся без штриховки, контур на месте; в поперечном разрезе
штрихуется всё. Новый вид-разрез, созданный инструментом «Разрез» (простой и ступенчатый), получает флажок включённым
(`ribsUnhatched: true` в `addView`); у файлов и видов, созданных иначе, флаг выключен. `describe().sheets[].views[]` —
`ribsUnhatched`, `ribFaces` (число граней, выбранных вручную), у разреза `sectionAreaMm2` и `hatchedAreaMm2` (мм² модели).
`setRibFaces(sheet, view, faces)` — боковые грани тонких стенок вне операции «Ребро» по индексам граней модели (только API,
выбор грани мышью не сделан; пустой список очищает). Тексты: `drawing.ribsUnhatched*`, `drawing.done.ribsUnhatchedOn|Off`,
сообщения ядра `kernel.msg.a1s14…a1s22`. Проверки: Jest `tools.test.tsx`, узловой `tests/wasm/drawing_sections.test.mjs`
(«ribs and thin walls»), Playwright `tests/e2e-drawing/sections_level2.spec.ts`, фикстура `tests/wasm/fixtures/ribbed_bracket.part.json`
(`make_ribbed_bracket_part.mjs`).

### Ломаный разрез и плоскость под углом (формат v9, A1c)

Инструмент «Разрез», поле «Плоскости»: «ломаный разрез» (щелчки вершин на виде, не меньше трёх, затем «Создать разрез» — `section-create` — или
Enter) и «плоскость под углом» (два щелчка, второй создаёт разрез). Флажок «обратить направление взгляда» (`section-flip`) в настройках
инструмента и на панели выбранного вида (`view-section-flip`, `setView(..., {sectionFlip})`); путь меняется `setView(..., {sectionPath})`.
В этих режимах список сторон проекционной связи скрыт: вид стоит вне связи. Флажок рёбер на панели такого вида не показывается.
Рёбра и условные изображения сборок для пути не выполняются — предупреждение в отчёте обновления. Тексты: `drawing.sectionBroken`,
`drawing.sectionAngled`, `drawing.sectionBrokenHint`, `drawing.sectionAngledHint`, `drawing.sectionFlip*`, `drawing.done.broken|angled|sectionFlip`;
сообщения ядра `kernel.msg.a1s23…a1s32`. Проверки: Jest `tools.test.tsx`, узловой `tests/wasm/drawing_sections.test.mjs` («broken section»),
Playwright `tests/e2e-drawing/sections_level2.spec.ts`.

### Половина вида и половина разреза (формат v9, A1e)

Панель выбранного основного или проекционного вида без местных разрезов: флажок `view-half-section` (`setView(..., {halfSection: {point}})`
или `{halfSection: null}`; точка — середина изображения вида в плоскости через начало координат модели, как у инструментов разреза),
выбор оси `view-half-axis` (`vertical`/`horizontal`) и флажок `view-half-flip` (сторона разреза). Отдельного инструмента на ленте нет.
Тексты: `drawing.halfSection*`, `drawing.halfAxis*`, `drawing.halfFlip*`, `drawing.done.halfSection|halfSectionOff`; сообщения ядра
`kernel.msg.a1s35`…`a1s38`. Проверки: узловой `tests/wasm/drawing_sections.test.mjs` («half view and half section»), Playwright
`tests/e2e-drawing/sections_level2.spec.ts` («half view and half section»).

### Местный разрез на разрезе и аксонометрии, граница с изломами, вырез четверти (формат v9, A1f)

Инструмент «Местный разрез» работает и на виде-разрезе одной плоскостью, и на аксонометрии; выбор `local-break` («волнистая» / «с изломами») передаётся
как `breakStyle` в `addLocalSection`; в панели вида строка местного разреза помечена «с изломами». Инструмент «Вырез четверти» (`tool-cutaway`, значок
`view-cutaway`, группа «Разрезы»): параметры `cutaway-axis` (ось ребра выреза X/Y/Z) и `cutaway-flip`; щелчок по основному, проекционному или
аксонометрическому виду вызывает `setView(..., {cutaway: {point, a, b}})` (`cutawayFor` в `sheetGeometry.ts`); строка `cutaway-<id>` в панели вида с
кнопкой удаления. Тексты: `drawing.tool.cutaway`, `drawing.localBreak*`, `drawing.cutaway*`, `drawing.done.cutaway|cutawayRemoved`, `drawing.help.cutaway`,
`ribbon.tip.tool.cutaway`; сообщения ядра `kernel.msg.a1s39`…`a1s46`. Проверки: `src/ui/drawing/__tests__/tools.test.tsx`, узловой
`tests/wasm/drawing_sections.test.mjs`, Playwright `tests/e2e-drawing/sections_level2.spec.ts` («local section with a zigzag boundary…»).

### Вынесенное, наложенное и повёрнутое сечение (формат v9, A1d)

Инструмент «Разрез»: поле «Изображение» (`section-figure`: «разрез», «сечение вынесенное», «сечение наложенное») и «Поворот, °»
(`section-angle`) для сечений; поле «Сторона» относится к разрезу и вынесенному сечению без поворота. Наложенное и повёрнутое
создаются вне проекционной связи (`freeSectionFrame`, без `side`). Панель выбранного вида-сечения (`sectionKind: 'slice'`): флажок
`view-section-overlay` и поле `view-section-rotation` (`setView(..., {sectionOverlay})`, `{sectionRotation}`). Тексты:
`drawing.sectionFigure*`, `drawing.sectionAngle*`, `drawing.sectionOverlay*`, `drawing.sectionRotation`,
`drawing.done.slice|overlay|sectionOverlay|sectionRotation`; сообщения ядра `kernel.msg.a1s33`, `a1s34`. Проверки: Jest `tools.test.tsx`
(«the figure of the tool»), узловой `tests/wasm/drawing_sections.test.mjs` («extracted, overlaid and turned sections»), Playwright
`tests/e2e-drawing/sections_level2.spec.ts`.

### Подложка DXF

«Виды → Подложка → Подложка DXF» открывает файл `.dxf`; ядро разбирает его
(`bendcore_dxf`, docs/drawing/DXF_IMPORT.md) и кладёт геометрию пространства модели с видимых
слоёв на текущий лист тонкими линиями на слой `UNDERLAY` (серый, ACI 8): масштаб 1, габарит —
по центру рамки. Строка состояния: «Подложка plate.dxf добавлена (взято: CIRCLE × 1, LINE × 5,
TEXT × 1; не взято: layer off × 1, paper space × 1)» и предупреждения DXF (нет единиц — приняты
миллиметры). Подложка лежит под видами, выводится в PDF, DXF, SVG и на печать, сохраняется в
файле чертежа; сдвиг и масштаб — в левой панели («Подложки DXF»), удаление — «×»; всё — правки с
отменой. Подложка не участвует в компоновке видов и не мешает полкам позиций.

**Playwright** (`underlay.spec.ts`): кронштейн, главный вид, подложка `tests/dxf/sketch/plate_inch.dxf`
(ezdxf, дюймы): в строке состояния взятые и пропущенные примитивы, в описании — `U1`, 7
примитивов, масштаб 1; в SVG листа ядра у слоя `layer-UNDERLAY` окружность r = 6,35 (0,25 дюйма);
масштаб «0,5» в поле — r = 3,175; сохранённый файл содержит подложку; «Отменить» — снова 6,35;
«×» — слоя нет.

## Инструменты листа (реестр)

Страница `DrawingEditorApp.tsx` хранит состояние (параметры всех инструментов `ToolParams`, выбранные
рёбра `PickState`, контур `Outline`) и передаёт его активному инструменту как `ToolContext`
(`t`, лист, картинка листа, параметры и `setParams`, выборы, контур, строка состояния, `run` —
транзакция чертежа). Инструмент — запись `ToolDef` реестра `TOOLS` (`tools/registry.ts`):

| Поле | Назначение |
|---|---|
| `id`, `icon` | имя инструмента (`Tool` в `sheetGeometry.ts`) и значок ленты; `TOOL_ICONS` строится из реестра |
| `options(ctx)` | панель «Инструмент»: подсказка и параметры (тексты RU и EN через `t`) |
| `createFromPicks(ctx, picks)` | выбранные рёбра образуют полный ввод: вызов ядра (размер, цепь, шероховатость, допуск, база) |
| `onSheetClick(ctx, p, view)` | щелчок по листу: позиция, резьба, выносной элемент, разрез, местный разрез |
| `finishOutline`, `usesOutline` | контур, нарисованный на листе (местный и ступенчатый разрезы); холст показывает контур, если `usesOutline` |
| `onEnter(ctx)` | клавиша Enter: инструмент сам проверяет, что ввод полон |

Страница не знает отдельных инструментов: щелчок по ребру, по листу и клавиши вызывают методы
активной записи, панель — `TOOLS[tool].options(ctx)`. Поведение (вызовы ядра, подписи в строке
состояния, `data-testid` панелей) не менялось; Playwright-тесты `tests/e2e-drawing/` проходят без правок.

**Как добавить инструмент:** (1) имя в тип `Tool` (`sheetGeometry.ts`); (2) `ToolDef` в файле каталога
`tools/` (новый файл или существующий по смыслу) и строка в `TOOLS`; (3) кнопка в `drawingRibbon.ts`
(`tool('имя')` в нужной группе) и ключи `drawing.tool.<имя>`, `ribbon.tip.tool.<имя>`, `drawing.help.<имя>`
в `messages/` (RU и EN); (4) если инструменту нужны параметры — поля в `ToolParams` и `defaultToolParams`;
(5) тест в `__tests__/tools.test.tsx`. Код страницы не меняется.

### Разрыв и обрезка вида (W2-3, формат `kFmtBrokenViews`)

Вкладка «Разрезы», группа выносных элементов: «Разрыв вида» (`tool-viewBreak`) и «Обрезка вида» (`tool-viewCrop`).

- Разрыв: два щелчка на одном виде задают обе линии; направление — по большему из расстояний между щелчками. Панель: линии обрыва
  (`break-style`, по умолчанию волнистые) и зазор (`break-gap`, пусто — 5 мм). Один ввод — один шаг отмены.
- Обрезка: вершины контура щелчками; замыкание щелчком в первую точку, клавишей Enter или кнопкой `crop-done`.
- Панель вида (режим «Выбор»): строка `view-break-<вид>-<номер>` с полями `from`, `to`, `gap` (применяются по Enter или уходу из поля),
  списком стиля и удалением; строка `view-crop-<вид>` с удалением обрезки.

### Геометрия листа (W2-2, формат v10)

Вкладка «Обозначения», группа «Геометрия листа»: «Отрезок» (`tool-shapeLine`), «Окружность» (`tool-shapeCircle`), «Дуга» (`tool-shapeArc`),
«Контур» (`tool-shapePolyline`). Описание фигур и правил ядра — `docs/drawing/SHEET_GEOMETRY.md`.

- Ввод: отрезок — два щелчка; окружность — центр и точка, либо радиус в поле `shape-radius` (мм листа) и один щелчок в центр; дуга — три щелчка
  (центр, начало, точка на луче конца; дуга идёт против часовой стрелки); контур — вершины щелчками, Enter или кнопка `shape-create` завершают
  разомкнутый контур (нужно не менее двух точек, иначе подсказка без вызова ядра), щелчок в первую точку при трёх и более вершинах замыкает.
  Один ввод — один вызов `addSheetShape`, то есть один шаг отмены. Панель: тип линии (`shape-line-type`), слой (`shape-layer`, пусто — `GEOMETRY`),
  флажок «Привязка к чертежу» (`shape-snap`), «Отменить набор» (`shape-cancel`).
- Привязка (`snapPoint` в `sheetGeometry.ts`, радиус захвата 8 px экрана): в порядке приоритета — концы отрезков и ломаных и центры окружностей и
  дуг видимых рёбер; затем квадранты окружностей; затем середины отрезков. Точка у ребра модели (`edgeIndex` не пуст) получает привязку
  `{edge, end}` и следует за моделью; квадранты и середины — свободные точки. Привязанные и свободные точки одной фигуры допустимы; если
  привязаны точки разных видов, привязка берётся только для первого найденного вида, остальные точки остаются свободными. Маркер привязки —
  `data-testid="snap-marker"` (`data-associative="1"` у привязки к модели); набираемый контур показывается с резиновой линией (`shape-rubber`).
- Правка: в режиме «Выбор» свободные точки имеют ручки `handle-shapePoint-<id>-<индекс>` и переносятся мышью (`setSheetShape`, «Точка фигуры
  перенесена»); у привязанной точки ручки нет. Список листа: строка `sheet-shape-<id>` (`data-kind`, `data-state`, `data-points`) с кнопкой удаления;
  потерянная привязка помечается «привязка к модели потеряна».
- Проверки: `tests/e2e-drawing/sheet_shapes.spec.ts`, `src/ui/drawing/__tests__/tools.test.tsx`, `sheetGeometry.test.ts` (привязка).

## Изменения модулей чертежа (C++)

Нужны были для интерфейса и сделаны минимально, с тестами:

- `DrawingDocument`: допуски формы и расположения (`ToleranceItem`) и базы (`DatumItem`) на
  линиях видов — раньше в документе их не было (только функции построения знаков).
  Положение — как у шероховатости: самый длинный видимый прямолинейный участок изображения
  ребра, сторона — наружу от центра габарита вида; рамка допуска — горизонтально в 12 мм от
  линии, соединительная линия со стрелкой; база — треугольник на линии. Ссылки переразрешаются
  при обновлении, не найденный элемент — висячий знак в отчёте. Формат файла — массивы
  `tolerances`, `datums` в листе (необязательные: прежние файлы версии 2 читаются). Тест
  `DrawingDocumentIo.EmptySheetTolerancesAndDatums`.
- Лист без видов допустим (рамка и основная надпись, масштаб графы 6 — заданный или 1:1):
  новый чертёж до первого вида.
- `views::ViewCache` в WebAssembly без потоков (`__EMSCRIPTEN__` без `__EMSCRIPTEN_PTHREADS__`)
  не создаёт рабочих потоков и считает вид в вызывающем потоке; кэш и статистика те же
  (нативная сборка не изменилась).
- `DrawingDocument` (фаза 5): ручные позиции `BalloonItem {id, view, edge, at?}` в листе
  (`SheetDef::balloons`, массив `balloons` листа в файле — необязательный, прежние файлы
  версии 2 читаются; версия формата не менялась). При обновлении ссылка на ребро
  переразрешается, точка выноски — `pickPoint` видимого изображения ребра (как у
  автоматических позиций), владелец ребра — `ModelSnapshot::edgeOwner`, номер —
  `Specification::positionOf`; результат — `ComputedSheet::manualBalloons` (nullopt — висячая,
  причина в `UpdateReport::dangling`), рисуется `balloonGeometry`. Автоматические позиции листа
  пропускают определения с ручной позицией. Позиции на чертеже детали — `InvalidInput`.
  Тест `DrawingDocumentAssembly.ManualPositionFollowsTheSpecification`; биндинги `addBalloon`,
  `setBalloon`, `describe().sheets[].positions`.

## Размеры модели: панель «Размеры модели» (W2-5)

Команда «Размеры модели» (вкладка «Размеры», группа «Справочные»; инструмент `modelItems`, `tools/modelItems.tsx`,
панель `ModelItemsPanel.tsx`) показывает элементы модели (`modelItems()`, `docs/drawing/ANNOTATIONS.md`, «Элементы модели на
чертеже»): размеры эскизов и параметры операций с геометрией, переменные детали и прочие параметры.

- Выбор вида (`model-items-view`); кнопка у элемента «Поставить» (`model-item-place-<id>`) и «Поставить все»
  (`model-items-place-all`) вызывают `transferModelItems`; щелчок по виду на листе с активным инструментом ставит элементы,
  которые этот вид показывает в истинную величину. Не поставленное перечисляется с причиной.
- Значение элемента правится в поле (`model-item-value-<id>`) и применяется кнопкой (`model-item-apply-<id>`): меняется деталь,
  пересобирается модель, чертёж обновляется; Ctrl+Z возвращает деталь и чертёж одним шагом. Формула из переменных не
  редактируется здесь: сообщение называет переменные.
- «Образмерить вид» (`auto-dimension`): флажки габаритов, диаметров отверстий, записи «N отв. ⌀d» и выбор положений (нет /
  ординатные / таблица); пропущенное перечисляется (`auto-skipped`).
- «Проверить полноту» (`completeness-check`): список операций без размера (`completeness-missing`) с кнопкой «размер не нужен»
  (`completeness-ignore-<операция>`), что не проверяется (`completeness-not-checked`).

Файлы интерфейса: `src/ui/drawing/tools/modelItems.tsx`, `tools/registry.ts`, `tools/toolTypes.ts`, `sheetGeometry.ts`
(`Tool`), `ModelItemsPanel.tsx`, `DrawingEditorApp.tsx`, `drawingRibbon.ts`, `src/ui/icons/cad.ts` (значок `model-items`),
`src/ui/app/messages/drawing.ts`, `ribbon.ts`, `kernel.ts` (RU и EN), `kernelMessages.ts`. Тесты: `__tests__/modelItemsPanel.test.tsx`,
`__tests__/tools.test.tsx`, `tests/e2e-drawing/model_items.spec.ts`, `tests/wasm/drawing_model_items.test.mjs`.
JS API: `modelItems`, `transferModelItems`, `setModelItemValue`, `autoDimension`, `completenessReport`, `setCompletenessIgnored`;
`describe()` несёт `modelItems`, `sheets[].dimensions[].source`, `sheets[].completenessIgnored`.

## Как тестировать

```bash
npm ci --ignore-scripts
ctest --test-dir build-wasm-drawing -R wasm_drawing_document --output-on-failure
npm run test:drawing-wasm -- --module build-wasm-drawing/wasm_drawing
npx jest src/ui/drawing
PLAYWRIGHT_CHROMIUM_EXECUTABLE=/opt/pw-browsers/chromium-1243/chrome-linux64/chrome \
  npm run test:e2e:drawing -- --trace off
# снимок для документации:
BENDCORE_DOC_SCREENSHOT=$PWD/docs/ui/img/drawing_editor.png npm run test:e2e:drawing -- --trace off
# страница: BENDCORE_DRAWING_WASM_DIR=build-wasm-drawing/wasm_drawing npm run dev:drawing  → http://127.0.0.1:3150/
# документ детали для тестов заново (тот же объём, проверка формулой):
node tests/wasm/fixtures/make_bracket_part.mjs --module build-wasm-drawing/wasm_modeling
# брусок с сохранёнными измерениями (справочные размеры):
node tests/wasm/fixtures/make_measured_block_part.mjs --module build-wasm-all/wasm_modeling
```

**Node** (`drawing_document.test.mjs`, кронштейн A = 60, B = 50, T = 8, Wd = 30, r = 4, d = 8):
шрифт обязателен и проверяется; пустой лист А3 (420×297, текст основной надписи в SVG); виды
спереди, сверху, слева (метод первого угла: сверху — под главным, слева — справа от него) и
изометрия — размеры габаритов видов = A×B, глубина Wd, проекционная связь (совпадение
границ), виды внутри рамки; размеры по рёбрам, выбранным по геометрии 2D-рёбер: A = 60
(горизонтальный, над видом), B = 50, ⌀8 (с полем H7 — «⌀8H7»), R4 по дуге скругления, 90°;
шероховатость, база, параллельность к базе, плоскостность, технические требования, подписи;
допуск без нужной базы и знак на окружности отвергаются без изменения чертежа; A = 80, d = 10 →
`checkModel` сообщает об изменении, до обновления значения прежние, обновление: ревизия 2,
4 вида пересчитаны, «S1/D1: 60 → 80», «8 → 10», B не изменился, «⌀10H7»; повторное обновление
— 0 расчётов, 4 из кэша; перемещение проекционного вида двигает группу (центры всех трёх видов
на тот же вектор), изометрия — отдельно в заданную точку; разрез «А–А» и выносной элемент «Б
(…)» (габарит = окружность × масштаб); экспорт: PDF начинается с `%PDF-`, заканчивается `%%EOF`,
`pdfinfo` — 1 страница A3, `pdftotext` — обозначение, наименование, материал, фамилия, 80,
технические требования; DXF — пары групп, `0 EOF`, AC1015, `$LIMMAX` = 420, 297,
`$INSUNITS` = 4, тексты размеров и знаков; при `BENDCORE_PYTHON_EZDXF` — `ezdxf` (`audit` без
ошибок); SVG — `viewBox` листа; сохранение → загрузка — тот же JSON, модель с A = 80; тот же
чертёж с исходной моделью (A = 60) — «80 → 60»; деталь, которая не строится (d = 0), —
отказ с восстановлением параметра; ошибки аргументов, неизвестные листы и виды, масштаб вне
ряда, А4×2, повторный главный вид, удалённый дескриптор.

**Справочные размеры** — node (`drawing_document.test.mjs`, блок «reference dimension from a saved
measurement»; брусок `measured_block.part.json` 60 × 40 × 20 с пятью измерениями): ширина 60* и
высота 20* на главном виде, угол 90°*, глубина 40* на виде сверху, размерная линия = значение ×
масштаб листа, отказы `Unsupported` (глубина вдоль взгляда, площадь), тексты DXF и SVG, PDF, ISO —
«(60)», отмена, сохранение и загрузка. Jest `referencePanel.test.ts` — выбор вида, значения,
причины отказа RU/EN. Playwright `reference_dimensions.spec.ts` — команда ленты и панель: 60* и 90°*
на V1 (линия 60·M), отказы с причиной без изменения чертежа, 40* на V2, DXF «60*» и пункт
требований, Ctrl+Z.

**Jest** (`sheetGeometry.test.ts`): вписывание листа, обратимость лист ↔ экран, масштаб вокруг
курсора и его пределы, пути SVG (концы дуг по углам, флаг большой дуги), точка листа → вида →
модели, вид под точкой, правила выбора рёбер инструментами, имена файлов.

**Playwright** (`drawing_editor.spec.ts`): пользователь открывает `bracket.part.json`, добавляет
главный вид, виды сверху и слева и изометрию; в инструменте «Размер» щёлкает по крайним
вертикальным рёбрам главного вида (экранные точки — середины элементов слоя рёбер) — размер
D1 = 60, текст «60» на листе ядра; ставит базу щелчком по нижней линии; заполняет обозначение,
наименование, материал, разработчика — тексты на листе; перетаскивает изометрию на 40×20 пикс —
вид сдвинут на 40/zoom и −20/zoom мм, главный вид на месте; меняет A на 80 — «Модель
изменилась», размер прежний; «Обновить по модели» — в отчёте «S1/D1: 60 → 80», висячих нет,
размер 80, на листе «80»; снимок экрана; экспорт PDF — скачанный файл начинается с `%PDF-`,
`pdfinfo`: 1 страница A3, `pdftotext`: «80», «РД.10.001», «Иванов»; экспорт DXF скачивается.

**Playwright** (`assembly_balloons.spec.ts`): узел вала (втулка `block.json`, вал `shaft.json`,
в двух отверстиях Ø11 болт ГОСТ 7798 M10×40, шайбы ГОСТ 11371, гайка ГОСТ 5915) собирается в
тесте модулем сборки (`tests/assembly-fixtures/shaft_unit.mjs`: соосность и совпадение, крепёж
`insertFasteners`) и открывается в редакторе. Спецификация: 5 позиций, на листе ни одной;
флажок «позиции по спецификации» — по одной выноске на каждую позицию 1…5; инструмент
«Позиция»: щелчок по верхней линии вала, щелчок справа от вида — ручная позиция P1 с номером 2
(позиция вала), полка в точке щелчка, автоматическая позиция вала исчезла, номеров по-прежнему
5, на листе ядра текст «2»; «Разнести позиции» — у P1 `arranged`, все 5 полок на одной вертикали
справа от вида, выноски попарно не пересекаются, номера сверху вниз (или сообщение «не по
порядку»); «полки позиций: слева» — все полки левее вида, затем снова «автоматически»; вкладка «Спецификация» — у каждой позиции «на листе» 1, позиций
без номера нет; «Сохранить» — один `.bcdrw.json` (`bendcore-drawing-file`, модель
`bendcore-assembly`, в чертеже позиция P1); открыт другой документ, затем этот файл — P1 с
номером 2; удаление P1 возвращает автоматическую позицию вала.

**node** (`tests/wasm/drawing_document.test.mjs`, «positions»): тот же узел; спецификация
сверяется с построением (позиции 1–5, количества 1, 1, 2, 2, 4); автоматические номера —
{1…5}; ручная позиция на верхней линии вала — номер 2, совпадает с автоматическим номером этой
детали, точка выноски на линии, полка в заданной точке; `setBalloon` переносит полку и
возвращает её на место по умолчанию (+12, +8 мм); сохранение и `load` сохраняют позицию;
силуэт и неизвестный индекс — `InvalidInput`; удаление возвращает автоматическую позицию;
на чертеже детали `addBalloon` — `InvalidInput`. Нативный тест
`DrawingDocumentAssembly.ManualPositionFollowsTheSpecification` — то же на уровне
`DrawingDocument` и висячая позиция после подавления вала.

**node** («local section, undo/redo, chain and baseline, drag», «thread dimension»): местный
разрез 14×6 вокруг отверстия Ø8 кронштейна глубиной 15 (плоскость через ось) — стенки
отверстия x = 36, 44 из штриховых становятся видимыми на 6 мм, контур в координатах вида, в DXF —
слой HATCH; `undo` — JSON чертежа как до правки, `redo` — как после, три отмены до пустого листа,
отказ «нечего отменять», отвергнутая правка (глубина 0, самопересечение) не записывается, новая
правка очищает повтор; цепочка по рёбрам x = 0, T, A — 8 и 52 на одной линии, от базы — 8 и 60
с шагом 8, шаг 5 — `InvalidInput`; `moveDimension` — число в точке указателя, значение то же,
второе звено цепочки на той же линии (одна группа), `undo` возвращает;
деталь `threaded_block.part.json` (`make_threaded_block_part.mjs`, объём против формулы) —
`addThreadNote` у резьбы → «M10×1,25LH-6H» в описании и в SVG, `setThreadNote` 7H, неверный
класс, отмена, удаление, аксонометрия без резьбы — отказ.

**Playwright** (`dimension_groups.spec.ts`): кронштейн, вид спереди — «Цепочка» по трём
вертикальным рёбрам: 8 и 52, одна группа, одна размерная линия, пометка «цепочка G1» в списке;
перетаскивание числа 52 на 20 пикс от вида — обе размерные линии сдвинуты на 20/zoom мм и
остаются одной линией; «От базы»: шаг 5 — «Проставить» недоступна, 7 — 8 и 60, меньший ближе к
контуру, линии через 7 мм; T = 20 в переменных и «Обновить по модели» — цепочка 20 + 40 на
прежней линии, от базы 20 и 60 с шагом 7, висячих нет; сохранённый файл — группы с режимом и
шагом. `assembly_balloons.spec.ts` дополнительно: перетаскивание маркера полки автоматической
позиции 1 на (40, −30) пикс — полка сдвинута на (40, 30)/zoom мм, `moved`, остальные полки на
своей вертикали; Ctrl+Z — на линии, Ctrl+Y — снова перенесена; в файле `balloonShelves` вида; после
открытия файла полка на месте; «Разнести позиции» возвращает её на линию.

**Playwright** (`drawing_tools.spec.ts`): кронштейн — четыре щелчка инструмента «Местный
разрез» (глубина 15) и «Готово»: разрез в описании, видимые линии стенок отверстия; Ctrl+Z —
разреза нет, Ctrl+Y — есть; «Цепочка» и «От базы» по трём вертикальным рёбрам — 8, 52 и 8, 60;
перетаскивание маркера размера 60 на (30, −20) пикс — число сдвинуто на (30, 20)/zoom мм;
«Печать» (хук) — документ с `@page { size: 420mm 297mm }` и SVG 420×297 мм, Chromium печатает
его в PDF (`page.pdf`, `preferCSSPageSize`) — `pdfinfo`: 1 страница 1190,55 × 841,89 пт (±1 пт);
«PDF листа» — 1 страница A3; деталь с резьбой — «Размер резьбы» щелчком у резьбы с полем 6H →
«M10×1,25LH-6H» в списке и на листе, 7H в списке → «…-7H».

**Playwright** (`free_layout.spec.ts`): кронштейн — главный вид и вид сверху, разрез вне связи
щелчком по стенке главного вида (сечение перпендикулярно виду, `freeSectionFrame`); «Масштаб
вида» 5:1 — масштаб остаётся 5:1, ширина = ширина при прежнем масштабе × 5 / прежний, в строке
состояния — «does not fit its cell»; 4:1 и перетаскивание в свободный правый верхний угол листа —
центр изображения в точке отпускания (±0,5 мм), 4:1, без предупреждений; второе перетаскивание
левым краем на главный вид — «views 'V1' and 'V3' overlap», ошибки нет; размеры A = 60 и B = 50 по крайним
рёбрам главного вида, «Автокомпоновка размеров» — значения те же, числа вне изображения больше
чем на 4 мм, повторное нажатие не меняет `offset`.

**Jest** (`printSheet.test.ts`): `@page` и размеры SVG = формат (А3, А4, дробные), один
`width`/`height` у корня, `viewBox` сохранён, `@font-face`, экранирование заголовка; контур
местного разреза (двойной щелчок, замыкание у первой точки, путь SVG); выбор рёбер цепочки.

**Jest** (`drawingFile.test.ts`): упаковка и распаковка байт в байт (в том числе число 2^63+1),
ошибки формата, пара прежнего формата, имена файлов, миграция черновиков; поле `specification`
с разборными подсборками (пустой список не пишется, неверный тип — ошибка).

**Jest** (`sheetFormats.test.ts`): список форматов — 5 основных и 19 кратных с размерами по
табл. 1 и 2 ГОСТ 2.301 (переписаны из стандарта), порядок «основной, его кратные», значение ↔
формат и кратность, «A4x2» нет; обозначения материалов и их подписи RU/EN.

**Playwright** (`formats_zones_hatch.spec.ts`): кронштейн — 24 пункта формата, «А4×3 (297×630)»,
выбор А4×3: лист 630×297, вид внутри рамки, SVG ядра шириной 630 мм; ISO 7200 — «ISO A4x3»;
книжная А1×4 — 841×2378. Узел вала с втулкой из полиамида (свойство материала в файле сборки):
позиции главного вида, «Зоны на полях» — у всех 5 позиций графа «Зона» вида «буква + цифра»,
у позиции 1 — зона её полки по границам, рассчитанным вручную (А3: 8 колонок, 6 строк); длина
зоны 25 мм; разрез через отверстие — `hatchMaterialsShown` = неметалл, в списке «По детали:
неметалл…»; «стекло» вручную, затем снова «По детали».

**Jest** (`documentSettings.test.ts`): шрифты ядра и их подписи RU/EN; строки блока
«Подсборки» по таблице спецификации (только «Сборочные единицы», ключ — обозначение, иначе
наименование), разобранная подсборка остаётся в списке; следующий список `toggleDissolved`.

**Jest** (`groupDocuments.test.ts`): изменение заголовка графы (новый текст, сброс к
умолчанию, без изменения), сводка букв, заголовки граф групповой спецификации, строки таблицы
(«–» у отсутствующих, пусто у документации); `drawingFile.test.ts` — `groupSpecification` в
файле и проверка типов.

**Node** (`drawing_document.test.mjs`, «group drawing (GOST 2.113)»): кронштейн с исполнениями —
буквы только у A и d, B — «50», значения таблицы 60/80/60 и 8/10/–, «есть/есть/нет»,
обозначения исполнений, основная надпись; заголовок графы; `setConfigurationCell(1, 0, 90)` →
`modelChanged`, обновление → 90; DXF листа — тексты таблицы; сохранение и загрузка; выключение
и отмена; ошибка строки.

**Playwright** (`document_settings.spec.ts`): узел вала с подсборкой «Вал в сборе» (втулка +
вал, `tests/assembly-fixtures/nested_unit.mjs` — узел `shaft_unit.mjs`, решённый модулем
сборки, втулка и вал перенесены во внутреннюю подсборку на свои места). Главный вид: по
умолчанию в SVG листа больше 10 путей `data-linetype="gost2304"`; «DejaVu Sans» — ни одного,
текст основной надписи «Узел вала» виден как `<text>`; Ctrl+Z — снова ГОСТ. «Позиции по
спецификации» — 4 выноски (подсборка — позиция 1); «разборная» — 5 позиций (втулка 1, вал 2),
раздела «Сборочные единицы» нет, 5 выносок, у каждой позиции одна на листе; снятие флажка —
снова 4. Флажок и DejaVu Sans → «Сохранить»: в файле `settings.textFont = truetype` и
`specification.dissolvedAssemblies`; файл открыт заново после перезагрузки страницы — шрифт,
флажок, 5 позиций и 5 выносок на месте.

## Выполнение в Web Worker (фаза 5)

Страница вызывает модуль не напрямую, а через воркер (`docs/ui/APP_SHELL.md`): загрузчик
возвращает `WasmClient`, методы API на странице асинхронны (`Promise`), ошибки — тот же
`KernelError`. Долгие вызовы показывают индикатор с кнопкой «Прервать»; после отмены или сбоя
модуля документ восстанавливается в новом воркере по журналу правок с историей отмены или из
снимка последнего завершённого изменения (`docs/ui/APP_SHELL.md`, «Восстановление после
прерывания и сбоя»). Тестовый хук страницы получил
`idle()` — сквозные тесты читают состояние после него. Синхронный API `src/wasm/*_api.mjs`
не изменился и используется в node-тестах и внутри воркера.

## Ограничения

- Модуль большой (21,7 МБ wasm): содержит моделирование детали, сборку и OCCT целиком;
  отдельная загрузка модели и чертежа в разные модули потребовала бы передачи форм между ними.
- Расчёт видов в WASM — в одном потоке (без `pthread`, т. е. без требований COOP/COEP к
  серверу): добавление вида кронштейна — десятки миллисекунд, первое открытие детали — около
  0,5 с; на время HLR тяжёлой модели редактор занят (страница не блокируется: модуль работает в
  Web Worker, есть «Прервать»).
- Перемещение вида в проекционной связи двигает всю группу (связь сохраняется построением);
  зазор между видами группы задаётся настройкой документа `viewGap`, а не перетаскиванием.
- Автокомпоновка размеров — для одного вида; размеры соседних видов, позиции и знаки не
  учитываются (полки позиций сами обходят размеры при обновлении; обозначения разрезов и знаки
  шероховатости для полок препятствиями не считаются).
- Размеры ставятся только по рёбрам (ребро, окружность, дуга, очерки цилиндра); точки привязки
  к отдельным вершинам и размер между наклонными параллельными прямыми — в API ядра есть, в
  интерфейсе нет. Число, вынесенное за выносные линии (короткий размер), при перетаскивании
  сдвигается только поперёк размерной линии; размер не переносится через изображение на другую
  сторону.
- Печать: Chromium округляет размер страницы до целых CSS-пикселей (до 0,26 мм); масштаб
  печати («100 %») выбирает пользователь в диалоге браузера.
- Отмена/повтор охватывают параметры модели и обновление по модели (шаги `ModelStep`); не
  охватывают настройки спецификации сборки и «Заменить модель…». История записывается в файл
  чертежа по параметру оболочки «История отмены в файле» и восстанавливается после «Прервать».
- Сторона знаков (шероховатость, допуск, база) — наружу от центра габарита вида; у вогнутых
  контуров (внутренняя полка кронштейна) знак может оказаться со стороны материала.
- Сборка открывается только со встроенной геометрией деталей (файлы деталей по путям в браузере
  не читаются).
- Свойства, введённые в форме «Свойства детали», хранятся в документе чертежа и действуют только
  для полей, пустых в документе детали (материал документа детали форма не заменяет).
- Масса в «Примечании» спецификации — только у обычной спецификации (групповая её не пишет).
- Выравнивание ручных полок позиций в строку/колонну не делается (полка перетаскивается мышью).
  Ручная позиция на детали подсборки получает номер подсборки; у «разборной» подсборки — номер
  самой детали.
- Список разборных подсборок — настройка документа спецификации: отмена (Ctrl+Z) его не
  возвращает (снимок правки охватывает только документ чертежа), флажок снимается повторным
  щелчком; в файле чертежа список хранится рядом с документом (`specification`), нативный
  документ чертежа его не содержит.
- Файл чертежа хранит копию модели: изменения файла детали после создания чертежа приходят
  только через «Заменить модель…».
- Групповая спецификация в модуле WASM: исполнения компонентов — только те, чьи определения
  есть в файле сборки (исполнение детали, включавшееся в сборке хотя бы раз); файлов деталей у
  модуля нет. Групповой чертёж — только детали.
- В групповом режиме каждый снимок модели (обновление, проверка «Модель изменилась» после правки)
  перестраивает все исполнения детали на копии документа; у тяжёлой детали с многими
  исполнениями правки чертежа заметно медленнее.

## Развёртка, таблицы гибов и отверстий

Вкладка «Виды», группа «Листовой металл»: «Развёртка» (`add-flat`), «Таблица гибов» (`add-bend-table`),
«Таблица отверстий» для выбранного вида (`add-hole-table`). Панель вида «Развёртка»: `flat-rotation`,
`flat-flip`, `flat-bend-lines`; в списке аннотаций — `bend-table` и `hole-table-<id>` с переключателями
`hole-marking-<id>`, `hole-marks-<id>`. Инструмент «Размер резьбы»: флажок `thread-leader`.
Playwright: `tests/e2e-drawing/sheet_metal_views.spec.ts`; описание — `docs/drawing/SHEET_METAL_VIEWS.md`.

## Таблицы листа (W2-6)

Инструмент «Таблица» (`tool-freeTable`, вкладка «Обозначения», группа фигур листа): надпись, текст CSV или файл (`table-new-csv`, `table-new-file`) либо размеры пустой таблицы, число строк шапки, размещение (`corner` — кнопка `table-create`; `at` — щелчок по листу) и перенос. В списке элементов листа таблица имеет кнопки «Изменить» и «×». Панель (`FreeTablePanel.tsx`, `free-table-panel`): ячейки (`free-table-cell-r-c`, правка по уходу из поля), Shift+щелчок — диапазон, объединить/разъединить, добавить/удалить строки и графы, ширины граф, строки шапки, перенос, слой, замена содержимого CSV, число листов, которые нужно добавить, с кнопкой «Добавить лист». Каждое действие — один шаг истории. JS: `addFreeTable`, `setFreeTable`, `setFreeTableCell`, `mergeFreeTableCells`, `unmergeFreeTableCells`, `insert/removeFreeTableRows/Columns`, `removeAnnotation`; `describe()` — `sheets[].freeTables[].chunks`, `tableSheetsNeeded`.
