# Интерфейс сборки: WASM-модуль документа сборки и страница `assembly`

Фаза 3 `docs/ROADMAP_GENERAL_CAD.md` (интерфейс). Документ сборки (`bendcore_assembly_document`,
`docs/assembly/ASSEMBLY_DOCUMENT.md`), решатель сопряжений (`docs/assembly/SOLVER.md`) и
библиотека крепежа (`docs/assembly/FASTENERS.md`) собираются в WebAssembly; React-страница
показывает дерево сборки, панель сопряжений с выбором граней и рёбер во вьюпорте,
перетаскивание компонента с перерешением, степени свободы, отчёт пересечений с подсветкой,
BOM, разнесённый вид, библиотеку крепежа и массивы. Вся геометрия — тесселяция деталей ядром
и положения, вычисленные документом; каждое действие интерфейса — вызов документа.

![Страница сборки: корпус с валом (1 степень свободы после соосности и совпадения), два пакета «болт — шайбы — гайка» в отверстиях Ø11, BOM](img/assembly.png)

## Состав

| Файл | Назначение |
|---|---|
| `cmake/wasm_assembly.cmake` | цель `bendcore_assembly_wasm` (только Emscripten), тест `wasm_assembly_document`; подключается из `cmake/wasm_kernel.cmake` одной строкой |
| `src/wasm/assembly_bindings.cpp` | embind: реестр документов по handle (`AssemblyHistory` поверх `AssemblyDocument`), функции → `{ok, value}` / `{ok:false, code, message}` |
| `src/wasm/bendcore_assembly_api.mjs`, `.d.mts` | JS API: `loadAssembly`, `AssemblyKernel`, `AssemblyDocumentHandle`; ошибки — `KernelError` |
| `tests/wasm/assembly_document.test.mjs` | проверка API в node: вал во втулке, плита с болтами |
| `tests/assembly-fixtures/` | документы деталей тестов (`block.json`, `shaft.json`, `plate.json`) и скрипт `make_parts.mjs`, который строит их модулем детали |
| `src/ui/assembly/AssemblyApp.tsx` | страница: лента, дерево, вьюпорт, панели справа, состояние для тестов |
| `src/ui/assembly/assemblyRibbon.ts` | лента сборки (`assemblyRibbon`, значки панелей и типов сопряжений; `docs/ui/APP_SHELL.md`, «Лента») |
| `src/ui/assembly/AssemblyViewport.tsx` | вьюпорт: все вхождения, выбор граней/рёбер, перетаскивание, подсветка |
| `src/ui/assembly/AssemblyTree.tsx` | дерево: компоненты со степенями свободы, сопряжения с состоянием, массивы |
| `src/ui/assembly/AssemblyPanels.tsx` | панели: сопряжение, крепёж, пересечения, BOM, разнесённый вид, массив, свойства |
| `src/ui/assembly/{AnalysisPanels,LevelTwoPanels,ComponentOpsPanel,ContextPanel,SkeletonPanel,AssemblyFeaturesPanel,AssemblyConfigurationPanel,DisplayStatesPanel,MotionPanel,LargeAssemblyPanel,ProjectPanel,GeneratorsPanel,RoutingPanel,HarnessPanel,FramesPanel,ToleranceChainPanel}.tsx` | панели команд ленты (разделы ниже и `docs/assembly/`) |
| `src/ui/assembly/mateRules.ts`, `assemblyMath.ts`, `labels.ts` | допустимые типы сопряжений, плоскость перетаскивания, направление установки крепежа, числовые тексты `dofText` (RU/EN); подписи — словарь `src/ui/app/messages/assembly.ts` (Jest: `src/ui/assembly/__tests__`) |
| `web/assembly/` | webpack-конфигурация страницы, шаблон, конфигурация Playwright |
| `tests/e2e-assembly/assembly.spec.ts` | сквозной тест Playwright |

## Сборка

```bash
source /root/emsdk/emsdk_env.sh
emcmake cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBENDCORE_WITH_OCCT=ON \
  -DBENDCORE_OCCT_DIR=/home/user/bendcore/third_party/occt-install-wasm-checked \
  -DBENDCORE_EIGEN_DIR=/usr/include/eigen3
cmake --build build-wasm --target bendcore_assembly_wasm
```

Собираются `bendcore_assembly_wasm` и зависимости: `bendcore_fasteners`,
`bendcore_assembly_document`, `bendcore_assembly_v2` (Eigen), `bendcore_modeling_document`
(документ детали — для вставки детали из её JSON), `bendcore_kernel_xcaf` (STEP со структурой),
`bendcore_kernel_healing`, `bendcore_kernel`. `bendcore_kernel_analysis` в модуль не входит (в
WASM нет zlib): массы BOM считает сам документ сборки — объём `BRepGProp` × плотность из
свойств детали (`bom.cpp`). Результат — `build-wasm/wasm_assembly/`: `bendcore_assembly.mjs`
(`-sEXPORT_NAME=createBendcoreAssembly`), `bendcore_assembly.wasm` и копии
`bendcore_assembly_api.mjs/.d.mts`, `bendcore_kernel_api.mjs/.d.mts`. Параметры линковки — как
у модуля детали (`-sINITIAL_MEMORY=128MB`, `-sSTACK_SIZE=8MB`); уровень оптимизации —
`BENDCORE_WASM_ASSEMBLY_OPT` (по умолчанию `Oz`).

### Размер и время

Измерено 2026-11-11, emsdk 6.0.12, OCCT 8.0.1, `Oz`: `.wasm` — 29 238 501 байт (27,9 МиБ),
gzip -9 — 7 927 567 байт (7,6 МиБ); клей `.mjs` — 235 445 байт. Больше модуля детали
(18,8 МиБ) за счёт STEP с XCAF (`TKDESTEP`, OCAF), BRepExtrema (касания) и решателя на Eigen.
Node 22: тест `assembly_document.test.mjs` целиком (5 сценариев, 4 проверки пересечений,
круговые обороты STEP и JSON) — ~5 с; шаг перетаскивания вала (решение с мягкой целью и
развёртка положений) — единицы миллисекунд.

## API JS-модуля

```js
import createBendcoreAssembly from './bendcore_assembly.mjs';
import { loadAssembly } from './bendcore_assembly_api.mjs';

const assembly = await loadAssembly(createBendcoreAssembly);
const doc = assembly.createDocument('Узел');      // или loadDocument(json) → {document, report}, importStep(bytes)
try {
  const block = doc.insertPart({ name: 'Корпус', format: 'part-json', data: blockJson, fixed: true });
  const shaft = doc.insertPart({ name: 'Вал', format: 'step', data: shaftStep, beside: true });
  doc.element({ path: [shaft.occurrence], kind: 'face', index: 0 });   // {geometry, name, entity (мировая СК)}
  doc.addMate({ type: 'concentric', a: { path: [shaft.occurrence], kind: 'face', index: 0 },
                b: { path: [block.occurrence], kind: 'face', index: 6 } });
  doc.state().solve.totalDof;                       // степени свободы после решения
  doc.dragBegin(shaft.occurrence, [50, 30, 60]);    // захват точки (мировая СК)
  doc.dragMove([40, 40, 60]);                       // {solve, placement, grabbed, placements}
  doc.dragEnd();                                    // один шаг истории
  doc.insertFasteners({ part: [block.occurrence], insertion: [0, 0, -1], radius: 5.5,
    screw: { standard: 'gost-7798', size: 10, length: 40 },
    headWashers: [{ standard: 'gost-11371', size: 10 }], nutWashers: [{ standard: 'gost-11371', size: 10 }],
    nut: { standard: 'gost-5915', size: 10 } });
  doc.interference();  doc.bom('flat');  doc.bom('structured');
  const mesh = doc.tessellate({ skip: [] });        // {meshes: {key: KernelMesh}, occurrences: [{path, mesh, world.matrix}]}
  doc.undo(); doc.redo();
  const json = doc.save();  const step = doc.exportStep({ schema: 'AP242' });  // интерфейс экспортирует AP214 (по умолчанию)
} finally {
  doc.dispose();
}
```

Каждое изменение — одна транзакция `AssemblyHistory::apply` с решением сопряжений в конце
(кроме свойств деталей и разнесённых видов, где решать нечего); ошибка правки или решения
возвращает документ к состоянию до неё и в историю не попадает.

| Метод `AssemblyDocumentHandle` | Вызов документа |
|---|---|
| `state()` | определения (свойства, источник, число граней/рёбер), дерево вхождений (положение, фиксация, подавление, массив, `dof` и `dofShared` для верхнего уровня), сопряжения со `status` (`solved`, `redundant`, `conflicting`, `unsolved`, `broken`, `suppressed`), массивы, разнесённые виды, отчёт решения (подсистемы, избыточные и противоречивые), история |
| `insertPart({name, format: 'part-json' \| 'step', data, placement, properties, fixed, parent, beside})` | `PartDocument::fromJson` + `partDataFromDocument` (карта имён элементов) или `kernel::readStep`; `addPart` + `addOccurrence`; `beside` — габарит детали на 20 мм правее габарита сборки по +X, низ на уровне низа сборки |
| `insertPart({…, source, configuration})` | документ детали с таблицей параметров регистрируется как источник детали (`source`, по умолчанию `<name>.part.json`), определение получает источник `<source>` или `<source>#<configuration>` (`addPartFromSource`, свойства исполнения); повторная вставка того же источника и исполнения — то же определение |
| `insertOccurrence({definition, …})` | ещё одно вхождение того же определения |
| `setOccurrence(id, {flexible})`, `setComponent(path, {placement, fixed})`, `dragBeginComponent(path, point)`, `addMate({…, definition})` | гибкие подсборки (`ASSEMBLY_DOCUMENT.md`, раздел 16): режим вхождения, положение и фиксация детали гибкой подсборки по пути `[вхождение, …, деталь]`, перетаскивание детали, сопряжение, записанное в определение подсборки; `state()` отдаёт `flexible`, `components` и `definitionMates` |
| `insertSubassembly({source, …})` | `addSubassemblyFromSource`: текст файла подсборки берётся из `AssemblyKernel.registerSource(name, text)` |
| `removeOccurrence`, `setOccurrence(id, {fixed, suppressed, name, designation, placement, color, configuration})`, `setProperties(def, {designation, name, material, density})` | правка состава; `configuration` — `setOccurrenceConfiguration` (исполнение документа детали или внешней подсборки, `''` — как сохранена; шаг истории «Component configuration») |
| `addMate`, `editMate`, `removeMate`, `setMateSuppressed`, `solve()` | сопряжения: `type` — `coincident`, `concentric`, `distance`, `angle` (значение в градусах), `parallel`, `perpendicular`, `tangent` (`internal`), `rigid`; уровень 2 — `limit-distance`, `limit-angle`, `symmetric`, `width`; механические (этап A2) — `cam`, `slot`, `path`, `screw`, `rack-pinion`, `hinge`, `universal`, `linear-coupling`: `value`/`max` — шаг (мм), радиус (мм), углы и пределы (градусы), отношение; `leftHanded`, `followTangent`; `extra` — плоскости шарнира или остальные элементы цепочки направляющей; `alignment` — `closest`, `aligned`, `anti-aligned`; ссылки `{path, kind: face/edge/vertex, index \| name, use: auto/axis/point}` |
| `dragBegin(occ, point)`, `dragMove(target)`, `dragEnd()`, `dragCancel()` | перетаскивание: рабочая копия документа решается `AssemblyDocument::drag` (мягкая цель, затем жёсткие сопряжения); `dragEnd` записывает копию одним шагом «Drag component»; во время перетаскивания правки отклоняются |
| `addPattern({kind: linear \| circular \| feature \| curve \| chain \| points \| table, seed, skip?, …})`, `editPattern`, `setPatternSkip`, `explodePattern`, `removePattern` | массивы компонентов (углы — в градусах; кривая — `{segments: [{kind: line, p0, p1} \| {kind: arc, center, axis, start, sweep}], edge?, normal?}`; `state().patterns[]` дополнены `memberKeys`, `skip`, `reference`, `spec`) |
| `mirrorComponent({occurrence, plane: {point, normal}, mode: auto \| rotated \| new, localPlane?, name?})` | зеркальное отражение компонента: повёрнутая копия или новая деталь (`MirrorReport`); определение зеркальной детали — `definitions[].mirror {source, plane, derived}` |
| `addExplodedView({name, steps: [{occurrences, nested, direction, distance}]})`, `removeExplodedView` | разнесённые виды; `nested` — пути `[вхождение, …, вложенное]` (`ASSEMBLY_DOCUMENT.md`, раздел 7) |
| `setExplodedView(i, view)`, `autoExplodedView({mode, gap, pivot, distance})`, `explodeLines({view, progress})`, `explodeAnimation({view, fps, assemble})` | шаги с `kind` (`linear`/`rotate`/`radial`, `pivot`, `axis`, `angle` в градусах), `sequential`, `showLines`, `animation`; автоматическое разнесение (возвращает вид, не добавляя его); линии разнесения (мировые ломаные); кадры хода анимации (`docs/assembly/EXPLODE.md`) |
| `addDisplayState`, `setDisplayState`, `removeDisplayState`, `activateDisplayState`, `resolveDisplay(name)` | состояния отображения по имени; `resolveDisplay` — видимость, цвет, непрозрачность и стиль каждой детали |
| `configurationsToXlsx()`, `configurationsFromXlsx(bytes)` | таблица исполнений как XLSX (рядом с CSV) |
| `tessellate({params, skip, view, progress})` | сетка каждого определения детали в её СК (ключ — по форме OCCT, сетки повторно не передаются, если ключ в `skip`) и все вхождения с мировой матрицей; `view/progress` — положения разнесённого вида (`explodedPlacements`, документ не меняется) |
| `placements({view, progress})` | только мировые положения (ползунок разнесённого вида) |
| `element(ref)` | тип геометрии элемента, имя из карты элементов, сущность сопряжения в мировой СК |
| `interference(options)` | `checkInterference`: пары `interference` (объём) и `touching` |
| `bom('flat' \| 'structured')` | `flatBom` / `structuredBom` с массами |
| `materials()` | библиотека материалов ядра `[{id, name, category, density, verified, source, …}]` (как у API детали) |
| `findHoles`, `insertFasteners` | `findHoleSites` + `insertFastenerStacks`; определения крепежа с тем же обозначением используются повторно (одна позиция BOM); `holes` — только выбранные грани отверстий |
| `undo()`, `redo()`, `save({embedGeometry})`, `exportStep({schema})`, `dispose()` | история, файлы |
| `configurationTable()` | таблица исполнений сборки с текущими значениями (`docs/assembly/ASSEMBLY_DOCUMENT.md`, раздел 8.2): `columns [{kind: suppression \| configuration \| mateValue, target, title (заголовок CSV), label, unit (mm, deg, ratio), options (исполнения документа компонента)}]`, `rows [{designation, fullDesignation, name, cells}]`, `active`, `base` (базовые значения), `designation` (обозначение сборки в активном исполнении) |
| `setConfigurationTable({columns: [{kind, target}], rows: [{designation, name, cells}], active})` | `AssemblyHistory::setConfigurationTable`: один шаг «Configuration table»; `active` активируется и решается |
| `activateConfiguration(designation)` | `AssemblyHistory::activateConfiguration` (`''` — базовые значения): шаг «Activate configuration»; → `{designation, fullDesignation, excluded, disabledMates [{mate, occurrence}], brokenMates [{mate, occurrence, reason}], solve}` |
| `configurationsToCsv({decimal, bom})`, `configurationsFromCsv(csv)` | CSV таблицы (`configurationTableToCsv`, `configurationTableFromCsv`); разобранная таблица не применяется — её передают в `setConfigurationTable` |
| `configurationBom()` | `configurationBom`: состав всех исполнений `{configurations, rows, parts}` с количествами по исполнениям (групповая спецификация ГОСТ 2.113) |

`AssemblyKernel`: `fastenerCatalog()` (стандарты: `id` вида `gost-7798`, `iso-4017`, вид
изделия, ГОСТ/ISO, соответствие, ряд размеров, статус сверки таблиц), `describeFastener(spec)`
(обозначение, объём, масса, резьба, размеры модели), `registerSource`, `registerPartSource(name, text)`
(документ детали для исполнений компонентов → `{configurations}`), `createDocument`,
`loadDocument`, `importStep`, `info()`.

**Индексы граней и рёбер** сетки определения — индексы `kernel::TopologyIndex` формы детали
(порядок `TopExp::MapShapes`), т. е. те же, что у `ElementRef::face/edge` в сопряжениях: индекс,
выбранный во вьюпорте, сразу становится ссылкой без поиска по геометрии.

**Ошибки** — `KernelError {code, detail}`: неверный аргумент JS → `InvalidInput`; ошибки
документа — с его кодом (например, `Unsupported` для сопряжения, которому не подходит
геометрия, `ParseError` для чужого файла); исключения OCCT → `OperationFailed`; вызов
освобождённого документа → `Disposed`.

## Страница (`AssemblyApp`)

- **Лента** (`assemblyRibbon`, устройство — `docs/ui/APP_SHELL.md`, «Лента»). Быстрый доступ:
  Новая, Открыть… (несколько файлов JSON: все регистрируются как источники подсборок по имени
  файла, открывается первый), Сохранить, Отменить / Повторить (подсказка — имя шага; Ctrl+Z,
  Ctrl+Y, Ctrl+Shift+Z); справа — итог «N степеней свободы» и состояние решения. Вкладки:

  | Вкладка | Группы и команды |
  |---|---|
  | Компоненты | «Вставка»: **Вставить деталь…** (документ детали `.json` или `.step/.stp`; первая деталь пустой сборки фиксируется, следующие ставятся рядом с габаритом сборки), **Вставить подсборку…**, деталь из открытых (в оболочке), **Открыть деталь компонента**; «Компоненты»: панели **Массив**, **Зеркало**, **Операции**, **Деталь в контексте**, **Скелет и компоновка**, **Операции сборки**, **Серия отверстий**, **Крепёж**, **Стандартные изделия**, **Генераторы**, **Трубопроводы**, **Жгуты**, **Свойства**, **Рамы**; «Проект»: **Проект**; «Обмен»: Импорт STEP/IGES, Экспорт…; «Выбор»: режим вьюпорта (Грани / Рёбра / Компоненты / Перетаскивание); «Столкновения»: **Подсветка**, **Остановка**, **Толкание**, **Сигнал** |
  | Сопряжения | «Сопряжение»: **Сопряжение** (панель); «Типы сопряжений»: совпадение, соосность, расстояние, угол, параллельность, перпендикулярность, касание, предельное расстояние, предельный угол, симметрия, ширина, жёсткая связь; «Механические сопряжения»: кулачок, паз, путь, винт, рейка-шестерня, шарнир, кардан, линейная связь. Команда типа открывает панель с выбранным типом, для выбранной пары элементов недопустимые типы затенены (`allowedMateTypes`). Типы с лишними элементами (симметрия — плоскость, ширина — вторые грани пар, угол с опорным направлением) добавляют слоты панели; число нужных слотов — `mateSlotCount`. «Решение»: **Решить** |
  | Анализ | «Проверка»: **Пересечения**, **Зазоры**, **Соосность**, **Масса**, **BOM**, **Сравнение**, **Размерная цепь**; «Большие сборки»: **Большие сборки**; «Представление»: **Разнесённый вид**, **Состояния отображения**, **Окраска**; «Датчики»: **Датчики**; «Движение»: **Движение**; «Измерения»: **Измерить**, **Сечение** |
  | Исполнения | **Исполнения** (таблица исполнений сборки) |

  Состав ленты — `src/ui/assembly/assemblyRibbon.ts`, подписи — `src/ui/app/messages/assembly.ts`,
  сквозной тест — `tests/e2e-assembly/ribbon.spec.ts`.

  Прежние вкладки панелей справа (`tab-mate`, `tab-bom`…) перенесены на ленту с теми же
  `data-testid`; в панели сопряжения у каждого типа — его значок.
  ![Сопряжение с ленты](img/commands/ribbon/4_mate.png)
- **Дерево**: компоненты (вложенные вхождения подсборок — с отступом), значок степеней свободы
  («фикс.», «1 СС»; «*» — степени свободы подсистемы из нескольких компонентов: решатель
  считает ранг по подсистеме), при наведении — Фиксировать/Освободить, Подавить/Вкл., удалить;
  сопряжения с состоянием (решено, избыточно, противоречит, не решено, ссылка потеряна,
  подавлено), подавление и удаление; щелчок по сопряжению показывает его элементы в панели;
  массивы.
- **Сопряжение**: щелчки во вьюпорте заполняют слоты A и B (повторный щелчок по элементу
  убирает его); типы, которые не принимают выбранные сущности, недоступны (`mateRules.ts`
  повторяет правила `prepareMate`), предлагается естественный тип (соосность для двух
  цилиндров/осей, совпадение для плоскостей, касание для плоскости и цилиндра); значение
  (мм, °), ориентация, внутреннее касание; два элемента одного компонента — предупреждение.
- **Перетаскивание**: нажатие на деталь начинает `dragBegin`; курсор проецируется на плоскость
  захваченной грани, если она плоская и не видна с ребра (|n·v| > 0,25), иначе на плоскость,
  обращённую к камере; каждый кадр — `dragMove`, вьюпорт получает новые положения; отпускание —
  `dragEnd`. Вал, сопряжённый соосностью и совпадением торца, при этом только поворачивается.
- **Крепёж**: ГОСТ/ISO (смена системы сохраняет конструкцию через стандарт-соответствие),
  болт/винт, размер из ряда таблицы, длина, шайбы под головку и под гайку, гайка; описание
  (обозначение и масса — `describeFastener`, отметка «таблица требует сверки»); щелчок по
  цилиндрической грани отверстия; направление установки — ось отверстия, направленная от камеры
  (головка со стороны наблюдателя); «во все отверстия этого диаметра и направления» или только
  выбранное.
- **Стандартные изделия**: семейство и типоразмер из `standardPartCatalog()`, описание
  (`describeStandardPart`: обозначение, масса, «таблица требует сверки»), «Вставить изделие» —
  `insertStandardPart` (компонент рядом со сборкой; `docs/assembly/FASTENERS.md`, разделы 10–16). У
  заклёпок, шплинтов, установочных винтов и шлицев — выбор длины (`standard-length`).
- <a id="user-library"></a>**Пользовательская библиотека** (панель `library-panel` под «Стандартными
  изделиями»): добавить деталь из файла или из открытых вкладок (`library-file`, `library-open-part`;
  проверка `describeLibraryPart`), выбрать деталь и типоразмер (исполнение), «Вставить из библиотеки»,
  «Убрать»; хранится в `localStorage` (`FASTENERS.md`, раздел 18). F5b: «Импорт библиотеки из файла»
  (`library-import`, флажок замены `library-replace`, отчёт `library-import-report`: добавлено, заменено,
  конфликты имён, отклонено с причиной) и «Экспорт библиотеки в файл» (`library-export`) — формат `bendcore-library`
  с необязательной таблицей типоразмеров у элемента; «Состав проекта» кладёт файл библиотеки в набор проекта,
  `openProjectSet` регистрирует его элементы до загрузки сборки (раздел 18.1–18.3).
- **Пересечения**: «Проверить» — сводка (пересечения, касания, число пар, отобранных по
  габаритам, объём), список пар; детали с пересечением подсвечиваются красным, касания —
  жёлтым (по флажку); щелчок по паре подсвечивает только её. Любая правка сбрасывает отчёт.
  Уровень 2 (`docs/assembly/ANALYSIS.md`, раздел 4): переключатели «Крепёж в отверстиях»
  (`interference-fastener-filter`) и «Совпавшие грани» (`interference-coincident`) — настройки
  документа (одна запись истории), показ резьбовых пересечений (`interference-show-threads`, зелёным);
  список по убыванию объёма, строки несут `data-kind` и `data-volume`.
- **Зазоры** (`AnalysisPanels.tsx`): порог (`clearance-threshold`, настройка документа), «тела —
  детали / группы» (группа — компонент верхнего уровня), контакты (`clearance-contacts`), «Проверить»
  (`clearance-check`), сводка и пары по возрастанию расстояния (`clearance-pair-<i>`, `data-distance`);
  щелчок подсвечивает пару оранжевым.
- **Соосность**: допуски смещения, угла и диаметра (настройки документа), «только отклонения»,
  «Проверить»; пары `coaxiality-pair-<i>` с `data-offset`, `data-ok`.
- **Масса**: итог (`MassSection`) и таблица узлов `mass-nodes` — подсборки и детали с массой и
  центром масс (`data-mass`), пометка «покупное изделие», перечень деталей без массы
  (`mass-incomplete`); щелчок по узлу подсвечивает его детали. Окно — широкая правая панель.
- **Свойства компонента**: блок «Покупное изделие» (`prop-purchased`): масса, кг
  (`prop-mass-override`) и центр масс в СК детали (`prop-center-of-mass`); пусто — по плотности.
- **BOM**: плоский и по уровням; позиция, обозначение, наименование, материал, количество,
  масса единицы и общая; итог деталей и массы.
- **Разнесённый вид**: шаги «выбранный компонент — направление ±X/±Y/±Z — смещение», создание
  вида, ползунок 0…число шагов (шаг 0,05) — положения `placements({view, progress})`.
- **Массив**: линейный, круговой, по отверстиям детали (исходное отверстие — щелчок по грани), по кривой, цепочка по замкнутой кривой (ребро или окружность), по точкам, по таблице. В дереве у массива флажки экземпляров (пропуск) и кнопка «⇲» — разбить на независимые компоненты (`pattern-<id>-key-<ключ>`, `pattern-split-<id>`).
- **Зеркало**: панель `mirror-panel` (точка и нормаль плоскости, способ, имя); результат — повёрнутая копия или новая деталь, уведомление `assembly-notice`.
- **Вписывание вида**: при открытии документа и вставке деталей/подсборок вид вписывается в
  модель; после массива и крепежа — только если добавленные вхождения не видны целиком
  (`KERNEL_VIEWPORT.md`, «Автоматическое вписывание»); перетаскивание, сопряжения и
  разнесённый вид камеру не меняют.
- **Свойства**: имя вхождения, обозначение, наименование, материал, плотность определения.
  **Материал из библиотеки**: рядом с полем материала — список библиотеки ядра
  (`prop-material-library`, `LibraryMaterialSelect`, группы по категориям, подсказка «не
  сверено» у материалов с `verified = false`; `materials()` API сборки — `kernel::builtInMaterials`).
  Выбор подставляет наименование и плотность; поле текста остаётся ручной правкой (текст не из
  библиотеки — пункт «как введено»). «Применить» (`prop-apply`) — `setProperties`, BOM и массы
  пересчитываются. Материал детали, записанный id или наименованием библиотеки без плотности,
  получает плотность библиотеки (`docs/assembly/ASSEMBLY_DOCUMENT.md`, раздел 8).
- **Масса компонента** (`component-mass`, у выбранного компонента-детали): масса = объём × плотность
  материала его детали, центр масс и тензор инерции в мировой СК — элемент `components[]` ответа
  `massProperties()` (`{path, pathName, definition, material, density, volume, mass}`, `mass` —
  `null` без плотности: «плотность не задана»). Компонент-подсборка массы компонента не показывает
  (её масса — в общей секции сборки).
- **Исполнение компонента**: у детали, вставленной из документа детали с таблицей параметров,
  в «Свойствах» — список «Исполнение»: «как в файле детали» и исполнения с полным обозначением и
  наименованием («РЦ.080.00.010-01 — Брусок большой»). Выбор — `setOccurrence(id,
  {configuration})`, одна запись истории (Ctrl+Z возвращает прежнее исполнение); обозначение,
  наименование, материал и плотность компонента становятся свойствами исполнения, BOM и масса
  считаются по нему (`docs/assembly/ASSEMBLY_DOCUMENT.md`, раздел 8.1). У экземпляра массива
  список недоступен (исполнение задаётся у исходного компонента). Состояние определения —
  `configuration`, `partSource`, `configurations [{designation, fullDesignation, name}]`.
  Подписи — `assembly.props.configuration*` (RU/EN).
- **Исполнения сборки** (вкладка «Исполнения», панель «Исполнения сборки»,
  `AssemblyConfigurationPanel.tsx`, правки таблицы — `src/ui/assembly/configurationTable.ts`
  поверх общих функций строк и столбцов таблицы детали `src/ui/modeling/configurationTable.ts`):
  сетка — переключатель активного исполнения, обозначение (подсказка — полное обозначение),
  наименование и столбцы: «Включить: <компонент>» (как в базовом / включено / исключено),
  «Исполнение: <компонент>» (как в базовом / как в файле компонента / исполнения документа
  детали или подсборки с полным обозначением и наименованием), «Значение: <сопряжение>» (число,
  мм или °). Строка «Базовые значения» показывает значения без исполнения и активирует их.
  «+ Исполнение» (копия последней строки со следующим суффиксом «-01», «-02»…), «+ Столбец»
  (компоненты верхнего уровня, кроме экземпляров массивов; компоненты с исполнениями;
  сопряжения расстояния, угла и передачи), удаление строк и столбцов, «Отменить» (тот же стек
  отмены, что Ctrl+Z), «Импорт CSV…» / «Экспорт CSV» (разделитель чисел — запятая или точка).
  Каждая правка — функция над таблицей: страница применяет её в свою очередь к таблице документа
  на этот момент (`configurationTable()` → правка → `setConfigurationTable`), поэтому две быстрые
  правки ячеек не затирают друг друга; строки адресуются обозначением, столбцы — ключом. Выбор
  исполнения —
  `activateConfiguration`: состав меняется, сборка решается, под сеткой — число исключённых
  компонентов и отключённые сопряжения («<сопряжение> — компонент <имя> исключён»), сломанные
  ссылки с причиной. Состояние документа — `configuration {active, designation, count}`;
  определение внешней подсборки с исполнениями — `assemblySource`, `configurations`. Подписи —
  `assembly.config.*` (RU/EN, одинаковые параметры), ошибки ядра — шаблоны `kernel.msg.asm*`.
- **Состояние для тестов**: `window.bendcoreAssembly.getState()` (статус, ошибка, состояние
  документа, слоты, отверстие, выбор, BOM, отчёт пересечений, разнесённый вид, отчёт решения
  во время перетаскивания, положения), `worldToClient`, `faceClientPoint(path, face)` (видимый
  треугольник грани: первое пересечение луча через его центр — эта грань), `faces(path)`.

### Импорт и экспорт, массы сборки

- «Импорт STEP/IGES…» (`import-step-input`, `.step/.stp/.igs/.iges`): `importStep` или
  `importIges` (IGES через XCAF: по детали на тело, имена и цвета файла); модулю передаются байты
  файла (`Uint8Array`), буфер переезжает в воркер без копии (`docs/ui/APP_SHELL.md`, «Байты файла
  в ядро»).
- «Вставить деталь…» принимает также IGES (`insertPart({format: 'iges'})`: все тела файла —
  одной деталью, как STEP); STEP/IGES идут в `data` байтами, часть JSON — текстом.
- «Экспорт…» (`export-open`) вместо прежней кнопки «Экспорт STEP»: диалог
  `src/ui/exchange/ExportDialog.tsx`, STEP AP214/AP242, IGES, STL (вся сборка одной сеткой), 3MF
  (объект на вхождение с действующим цветом); вызов `exportFile(format, options)`.
- Вкладка «Свойства»: под свойствами компонента — `MassSection` сборки
  (`massProperties()`): масса по плотностям деталей, центр масс, тензор, главные моменты;
  детали без плотности перечислены (`mass-missing`).
- `importFile` (свойство `AssemblyApp`): байты STEP/IGES (`{name, format, bytes}`), импортируемый при запуске вместо
  `initial` (импорт из оболочки).

## Механические сопряжения (A2)

Группа ленты «Механические сопряжения» (вкладка «Сопряжения»; `MECHANICAL_MATES` в `mateRules.ts`)
содержит восемь типов; кнопка типа затенена, если выбранная пара его не допускает. Правила
(`mateAccepts`, `allowedMateTypes`): толкатель A — точка, сфера или цилиндр (кулачок), точка, ось или
цилиндр (паз, путь); B кулачка — любая грань, B паза и пути — любое ребро (сущность сопряжения не
нужна: направляющую строит ядро); винт, рейка-шестерня, шарнир, карданный шарнир — две оси или
цилиндра; линейная связь — два элемента с направлением. Панель сопряжения (`MatePanel`) получает
поля по типу: шаг и «левая резьба» (винт), делительный радиус (рейка-шестерня), радиус ролика
(кулачок), «ориентировать по касательной» с рысканием и тангажом (путь), «ограничить угол» с
пределами (шарнир), угол входной вилки (карданный шарнир), передаточное отношение (линейная связь).
Дополнительные слоты: у шарнира два (плоскости), у кулачка, паза и пути — цепочка до четырёх
дополнительных элементов (`MATE_SLOT_TOTAL = 6`, `mateRouteCount`). Отмена и повтор — общая история
документа. Подписи — `assembly.mateType.*`, `assembly.mate.mech.*`, `ribbon.group.mechanicalMates` (RU и
EN); новые сообщения ядра — шаблоны `mate*` в `kernelMessages.ts`. Playwright —
`tests/e2e-assembly/mates_mechanical.spec.ts`.

## Измерения

Панель «Измерения» боковой колонки (`MeasurePanel`, `docs/ui/KERNEL_VIEWPORT.md`, «Измерения и
сечение»): расстояние, угол, длина ребра, площадь грани, радиус между элементами компонентов в
мировых координатах. Вызов — `doc.measure({ type, a: { path, kind, index }, b })`; ядро сдвигает
форму детали на положение вхождения (`worldPlacement`, `toLocation`) и считает `bendcore_kernel_analysis`.
Пока инструмент включён, щелчок по грани или ребру выбирает элемент измерения (режим выбора
берётся из панели измерений, не из переключателя «Грань / ребро / перетаскивание»), компонент не
выделяется и сопряжение не набирается. Линия и подпись результата рисуются во вьюпорте.
Проверка: `tests/wasm/viewport_tools.test.mjs` (расстояние 30 при сдвиге 50, угол 90° при повороте
вокруг Y), Playwright `tests/e2e-assembly/assembly.spec.ts` «measurements between faces of two
components»: вал в отверстии — угол между верхними гранями 0°, площадь торца вала π·10², расстояние
от торца до передней грани корпуса 20.
Ограничения: по точкам справочной сетки измеряется только расстояние (раздел «Справочная
сетка»); результат сохраняется кнопкой «Сохранить измерение» (раздел «Сохранённые сечения и
измерения»).

## Сравнение, окраска, датчики (A5b)

Код `src/ui/assembly/LevelTwoPanels.tsx`, чистые функции `levelTwo.ts`, расчёты — `docs/assembly/ANALYSIS.md`, разделы 10-12.

- **Сравнение** (`compare-panel`): базовая сборка загружается файлом `.json` (`compare-input`) и
  хранится как текст; при каждом обновлении сборки сравнение пересчитывается. Допуски положения и
  угла - поля `compare-tol-*`. Строки `compare-change-i` (`data-kind`, `data-shift`, `data-angle`)
  выбирают вхождение; в окне добавленное окрашено зелёным, изменённое синим, сдвинутое
  оранжевым (атрибут вьюпорта `data-part-colors`). «Скачать CSV» выгружает отчёт, «Сбросить»
  убирает базу.
- **Окраска** (`viz-panel`): режим (нет, масса, материал, количество, свойство), свойство,
  порядок. Числовое - шкала `viz-scale` (`data-min`, `data-max`, `data-unit`) и строки
  `viz-row-i` (`data-value`, `data-color`); текстовое - категории `viz-category-i`. Окраска -
  настройка документа, входит в отмену и повтор; выбор подсветки имеет приоритет над окраской.
- **Датчики** (`sensors-panel`): вид, условие, порог (и верхний порог для диапазона), кнопки «Взять A»
  и «Взять B» по выделению, имя, «Добавить». Строка `sensor-<id>` показывает значение и
  состояние (`data-status`, `data-value`); правка условия и порогов, включение и удаление - шаги
  истории. При пересчёте с новой тревогой над окном появляется предупреждение
  (`sensor-warning`, роль alert). Датчики перечислены в дереве (`tree-sensor-<id>`).

## Столкновения (C1)

Код `src/ui/assembly/collision.ts` (чистые функции и звук), `AssemblyApp.tsx` (состояние перетаскивания),
`assemblyRibbon.ts` (группа ленты); расчёт — `docs/assembly/COLLISION.md`.

- **Лента.** Вкладка «Компоненты», группа «Столкновения»: `ribbon-collision-highlight`,
  `ribbon-collision-stop` (режимы взаимоисключающие: повторное нажатие выключает), `ribbon-collision-physical`
  (толкание, независимо от режима), `ribbon-collision-sound` (сигнал). Состояние кнопок — `aria-pressed`;
  правка — шаг истории «Collision settings» (`doc.setCollision`), настройка хранится в документе
  (формат v16) и приходит в `state.collision`.
- **Перетаскивание.** `dragBegin` строит сцену столкновений, если режим не `off` или включено
  толкание; каждый ответ `dragMove` несёт `collision` (`blocked`, `fraction`, `contacts`, `pushed`).
  Приложение подсвечивает детали пар меткой `interference` (приоритет выше остальных подсветок),
  сохраняет ответ в `pageState.dragCollision` и последнюю точку захвата в `dragGrabbed`.
  Отпускание — один шаг истории «Drag component», в который входят и толкнутые компоненты.
- **Строка состояния.** `collision-status` (`data-kind`: `colliding`, `stopped`, `pushing`) с
  названиями пар или числом толкаемых компонентов; без столкновения элемента нет.
- **Звук.** `createBeeper` (Web Audio): один `AudioContext`, создаётся при первом сигнале (перетаскивание —
  действие пользователя, браузер разрешает), тон 880 Гц, 140 мс. Сигнал — только когда в ответе
  появилась пара, которой не было в предыдущем (`hasNewCollision`); число сигналов —
  `pageState.beeps`. Нет Web Audio или он вызвал ошибку — тишина без сообщений.
- **Тесты.** Jest `collision.test.ts`; Playwright `tests/e2e-assembly/collision.spec.ts`
  (порт `ASSEMBLY_PAGE_PORT=3253`): остановка у зазора 20 мм, подсветка и сигнал, толкание на движение
  минус зазор с отменой одним шагом, настройка в документе.

## Движение (C2)

Код: `MotionPanel.tsx` (панель), `useMotionStudy.ts` (состояние, воспроизведение, ключевые кадры, запись видео),
`motion.ts` (чистые функции: графики, позы, видимость, форматы видео, CSV), `videoExport.ts` (MediaRecorder),
`AssemblyViewport.tsx` (`getCamera`, `setCamera`, `renderNow`, `canvas` в `AssemblyViewportHandle`); расчёт —
`docs/assembly/MOTION.md`.

- **Лента.** Вкладка «Анализ», группа «Движение»: кнопка `tab-motion` открывает панель `motion-panel`. Переход на другую
  панель останавливает воспроизведение и возвращает документ в окно; разнесённый вид на этой панели не сбрасывается
  (нужен для ключевых кадров).
- **Двигатели.** Список сопряжений, годных для привода («Расстояние» и ориентированный «Угол»), закон (`motor-law`:
  постоянная скорость, таблица, выражение от `$t`), «Взять текущее» (`motor-take-current`) подставляет измеренное
  значение сопряжения. Добавление, правка скорости, включение, удаление — шаги истории документа
  (`doc.addMotor`, `editMotor`, `removeMotor`); состояние — `state.motors`.
- **Исследование.** Длительность и число шагов (`study-duration`, `study-steps`), точки (`probe-part`, `probe-x/y/z`,
  `probe-add`; `state.motionStudy`), флажок столкновений, `study-run`. Расчёт идёт на копии в worker; документ не
  меняется. Результат (`motion-result`, `data-completed`, `data-samples`) — массивы выборок (`MotionResult`).
- **Графики.** `motion-graph` — SVG положения, скорости или ускорения выбранной точки (`graph-quantity`,
  `graph-component`, `graph-probe`); `data-min`/`data-max` — границы шкалы; красная точка — текущее время
  воспроизведения; выборки с недостигнутым допуском производной линией не соединяются. `motion-csv` — таблица CSV.
- **Траектория.** `trace-make` строит кривую точки в плоскости, перпендикулярной выбранной оси (`trace-plane`), с
  допуском прореживания; `trace-info` (`data-closed`, `data-points`, `data-deviation`) — сводка, `trace-download` —
  JSON `{plane, sketch}` для элемента «Эскиз» детали.
- **Отчёт о столкновениях.** Таблица `collision-report`: время «от … до» и пара компонентов; строка
  (`collision-row-N`, `data-start`, `data-end`, `data-open`) переводит воспроизведение к началу события.
- **Воспроизведение.** `playback-source` (расчёт или анимация), `playback-play`, `playback-stop`, ползунок
  `playback-time`, `playback-clock`. Положения расчёта рисуются из записанных поз (линейно между выборками,
  slerp для поворота); анимация — из `doc.sampleAnimation`.
- **Ключевые кадры.** `key-time`, `key-label`, `key-ease`, `key-capture` записывают положения компонентов, видимость
  (флажки `vis-toggle-ID`: скрытые компоненты не отдаются окну просмотра), камеру окна и текущий разнесённый вид;
  кадр с тем же временем заменяется; `key-fps`. Правка — шаг истории «Animation».
- **Видео.** `video-format` (WebM всегда там, где есть `MediaRecorder`; MP4 только если браузер его пишет),
  `video-export`, `video-progress`, `video-cancel`. Файл скачивается как `<имя сборки>.webm|mp4`. Без `MediaRecorder` —
  сообщение `video-unsupported`.
- **Тесты.** Jest `motion.test.ts`, `videoExport.test.ts`; Playwright `tests/e2e-assembly/motion.spec.ts`
  (порт `ASSEMBLY_PAGE_PORT=3255`, конфигурация `web/assembly/playwright.config.ts`).

## Сохранённые сечения и измерения

Панели «Сохранённые сечения» и «Сохранённые измерения» под «Сечением» (`SavedViewsPanel`, общие с
деталью; `docs/ui/KERNEL_VIEWPORT.md`, `docs/assembly/ASSEMBLY_DOCUMENT.md`, раздел 15). Списки
приходят в состоянии модуля (`getState().state.sections`, `.measurements`) и пересчитываются при
каждом чтении: перемещение компонента, решение сопряжений, перезагрузка детали и отмена меняют
значения измерений. Вызовы: `doc.addSection({ plane: 'X'|'Y'|'Z', offset, flip, visible })`,
`editSection`, `removeSection`, `doc.addMeasurement({ type, a: { path, kind, index }, b })`
(элемент сохраняется по имени из карты имён детали), `removeMeasurement`, `setMeasurementLabel`;
каждый — шаг истории (`AssemblyHistory::apply`). Сечение сборки — только плоскость X, Y или Z
мировой СК (во сборке нет вспомогательных плоскостей); включённое сохранённое сечение отсекает
сборку вместо сечения с ползунком, «Площадь сечения» — сумма по деталям, как у живого. Висячее
измерение — компонент удалён или его нет в открытом файле, элемент пропал из новой геометрии
детали: в строке причина, значение последнее найденное, «Показать» недоступно. Состояние для
тестов — `getState().state.sections` и `.measurements`, `getState().shownMeasureId`.
Playwright `tests/e2e-assembly/saved_views.spec.ts` (2 теста): расстояние между верхом вала и верхом
корпуса `hypot(зазор, 40)` сохранено, после сопряжений (вал в отверстии, торцы вровень) — 0, сечение
z = 30 → 12,5, файл версии 5 записан и открыт после «Новая», отмена сопряжений возвращает первое
значение; файл со ссылкой на отсутствующее вхождение открывается с висячим измерением.

## Фильтры выбора, выбор рамкой и сечение

**Режимы и фильтры.** Переключатель страницы «Грани / Рёбра / Компоненты / Перетаскивание»
(`mode-face`, `mode-edge`, `mode-component`, `mode-drag`) и панель «Выбор»: фильтры «Плоские»,
«Цилиндрические» (грани), «Прямые», «Круговые» (рёбра), «Выбор рамкой», счётчик и итог ядра
(`doc.measure`: площадь граней или длина рёбер выбранных вхождений). Типы граней и рёбер
приходят в сетках `AssemblyDocumentHandle.tessellate()` (`faceTypes`, `edgeTypes`). При наведении
подсвечивается только допустимый элемент (грань, ребро, а в режиме компонентов — компонент
целиком, `data-hover`); щелчок по грани запрещённого типа ничего не выбирает. Режим «Компоненты»
выбирает вхождение верхнего уровня по грани под курсором; выбранные компоненты подсвечены.
Сопряжения и крепёж по-прежнему набираются обычным щелчком по грани или ребру (слоты A/B,
отверстие крепежа; фильтры типа применяются к щелчку).

**Выбор рамкой.** При включённом «Выборе рамкой» левая кнопка тянет прямоугольник: слева направо
берутся целиком попавшие грани, рёбра и компоненты, справа налево — задетые (тесселяция детали,
мировая матрица вхождения, проекция на экран; `AssemblyViewport`, `boxParts.ts`, `boxFaces`/`boxEdges` из
`src/ui/kernel/selection.ts`). Детали больших сборок, нарисованные партиями (инстансинг), проверяются по сетке и
матрице без создания объектов (сначала по проекции габарита), поэтому `data-batches` рамкой не меняется;
выбранный целиком компонент остаётся в партии и красится цветом экземпляра. Shift добавляет, Ctrl убирает, без модификатора — заменяет; Shift и
Ctrl действуют и на щелчок. Грани и рёбра рамки образуют множество выбора страницы (подсвечено; в
слоты сопряжения рамка не кладёт), компоненты — множество компонентов. Фильтры типа применяются и к
рамке; режим перетаскивания рамку отключает. `getState().elements`: `faces`, `edges` как
`{path, index}`, `components`, `total`.

## Сечение сборки

Сечение сборки — та же панель «Сечение», что у детали и просмотра STEP (`useViewTools`,
`SectionPanel`): плоскость нормали X, Y, Z, ползунок вдоль габарита сборки в мировых координатах
(`placedBox` — габарит вершин всех показанных деталей с их мировыми матрицами). Вьюпорт сборки
(`AssemblyViewport`) отсекает модель плоскостью отсечения отрисовщика (`clip`, как в
`KernelViewport`), поэтому ползунок вызова ядра не требует; после паузы 150 мс страница вызывает
`AssemblyDocumentHandle.section(plane, 0.05, {view, progress})`. Привязка `asmSection`
(`src/wasm/assembly_bindings.cpp`) берёт развёрнутые вхождения (`placedParts`, с разнесённым видом,
если он включён), каждую форму детали в мировой СК режет `sectionByPlane` ядра и отдаёт
`{area, polylines, parts}`: площадь — сумма площадей сечений деталей (перекрывающиеся детали
считаются дважды), контуры — красные линии (`data-section-lines`), `parts` — число разрезанных
деталей. Отсечённые грани не выбираются щелчком и рамкой. Атрибут `data-clipped` вьюпорта и
`getState().tools.sectionArea` — для тестов.

Проверка: node `tests/wasm/selection_data.test.mjs` — две копии коробки 100×60×20: плоскость
z = 15 даёт площадь 12000 мм² и 2 детали, z = 25 — 6000 и 1, выше обеих — 0, плоскость X = 50 —
2·60·20, нулевая нормаль и плоскость без нормали — `InvalidInput`. Playwright
`tests/e2e-assembly/selection.spec.ts` «section of the assembly»: корпус 80×60×20 с отверстием
Ø20 и двумя Ø11 и вал Ø20×60 рядом; z = 6 — площадь `80·60 − π·10² − 2·π·5,5² + π·10²`, z = 36 —
`π·10²` (только вал), плоскость X = 39,96 — `60·20 − 20·2√(100 − 0,04²)`; `data-clipped`
включается и снимается вместе с сечением.

Проверка выбора: Playwright `tests/e2e-assembly/selection.spec.ts` (3): корпус и вал, рамка слева
направо — все 12 граней (8 плоских и 4 цилиндрических по записям `element()` ядра), фильтр
«Плоские» — 8 с двух деталей и итог площади `2(80·60 + 80·20 + 60·20) − 2(π·10² + 2π·5,5²) + 2π·10²`,
Ctrl убирает цилиндрические, Shift возвращает плоские; режим компонентов — рамка вокруг корпуса
берёт его, вокруг обоих — оба, Ctrl снимает корпус; наведение и щелчок с фильтром; сечение (выше).
Jest `src/ui/assembly/__tests__/selectionSet.test.ts` (объединение множеств, габарит в мировых
координатах).

## Справочная сетка

Панель «Справочные сетки» под «Измерениями» (`ReferenceMeshPanel`, общая с деталью):
«Вставить сетку STL…» → `doc.insertMesh({ fileName, data })` — компонент-сетка
(`docs/assembly/ASSEMBLY_DOCUMENT.md`, раздел 14), не деталь: его нет в дереве компонентов, BOM,
массе, пересечениях и экспорте. Имя, единицы, смещение и поворот (углы X, Y, Z переводятся в
кватернион положения `eulerToQuaternion`, обратно — `quaternionToEuler`, `assemblyMath.ts`),
видимость, непрозрачность — `doc.setMesh(id, changes)`, один шаг отмены. Сопряжений к сетке нет:
положение задаётся только смещением и поворотом. `AssemblyViewport` рисует видимые сетки
полупрозрачными (`referenceMeshObject.ts`), вписывает вид в сетки, если деталей нет, атрибут
`data-reference-meshes`. При измерении расстояния щелчок по сетке выбирает точку на треугольнике
(как в детали); расстояние — между точками сеток или точкой сетки и элементом детали в мировых
координатах. Состояние — `bendcoreAssembly.getState().state.referenceMeshes` (положение,
свойства мировой сетки).

Проверка: node `tests/wasm/reference_mesh.test.mjs` (вставка без вхождений и строк BOM, поворот
90° и перенос 100 по Z, сечение z = 105 — 100, отмена, сохранение v4 и загрузка, битый ASCII —
`ParseError`); Playwright `tests/e2e-assembly/reference_mesh.spec.ts` (вставка, нет вхождений,
12 треугольников, расстояние 14,142 мм по точкам сетки, смещение «0, 0, 50» и отмена).

## Запуск и тесты

```bash
npm ci --ignore-scripts
BENDCORE_ASSEMBLY_WASM_DIR=build-wasm/wasm_assembly npm run dev:assembly   # http://127.0.0.1:3120/

ctest --test-dir build-wasm -R 'wasm_assembly_(document|configurations|design_table|patterns2)' --output-on-failure
npm run test:assembly-wasm -- --module build-wasm/wasm_assembly
npx jest src/ui/assembly
PLAYWRIGHT_CHROMIUM_EXECUTABLE=/opt/pw-browsers/chromium-1243/chrome-linux64/chrome \
  BENDCORE_ASSEMBLY_WASM_DIR=$PWD/build-wasm/wasm_assembly npm run test:e2e:assembly -- --trace off   # в том числе patterns_level2.spec.ts (порт ASSEMBLY_PAGE_PORT, режимы st и mt)
# снимок для документации:
BENDCORE_DOC_SCREENSHOT=$PWD/docs/ui/img/assembly.png npm run test:e2e:assembly -- -g fasteners
# документы деталей тестов заново (модуль детали):
node tests/assembly-fixtures/make_parts.mjs --module build-wasm/wasm_modeling
```

### Что проверяется

`tests/wasm/assembly_document.test.mjs` (5 тестов, грани выбираются по геометрии через
`element()`, не по индексу):

- **Вал во втулке** (корпус 80×60×20 с отверстием Ø20, вал Ø20×60, вставлен повёрнутым и
  смещённым): свободный вал — 6 СС, после соосности — 2, после совпадения торца с низом
  корпуса — 1; начало вала (40, 30, 0), ось ∥ Z. Перетаскивание точки обода по дуге на 90°:
  решение выполнено на каждом шаге, захваченная точка в (40, 40, 60) с точностью 1e-3, ось и
  положение начала сохранены (1e-7), поворот 90° (1e-3); отмена возвращает угол. Пересечение:
  одна пара, касание, без пересечения. BOM: объёмы и массы корпуса `80·60·20 − π(10² + 2·5,5²)·20`
  и вала `π·10²·60` при ρ = 7850 (отн. 1e-6). Параллельность поверх соосности и соосность по
  круговому ребру вала (ось через центр) — `redundant`; расстояние 10 поверх совпадения —
  подсистема `Conflicting` с перечнем; подавление возвращает решение; правка совпадения в
  расстояние 5 — z = −5; линейный массив ×3 с шагом 100 — экземпляр в (240, 30, −5), в BOM 3 вала;
  ошибки (сопряжение плоскости с цилиндром соосностью, неизвестный тип, перетаскивание
  фиксированной детали, битый JSON детали) не меняют историю; вставка «рядом» — зазор 20 мм по
  X, низ и центр по Y по габариту сборки.
- **Плита с болтами** (100×60×20, два отверстия Ø11; болт М10×40 ГОСТ 7798 + шайбы ГОСТ 11371 +
  гайка ГОСТ 5915): найдено 2 отверстия глубиной 20; grip 32, выступ 8; положения болта, шайб и
  гайки z = 22 / 20 / 0 / −2 в центрах отверстий; 8 СС (четыре подсистемы «шайба — болт» и
  «шайба — гайка» по 2 СС); пересечений нет, касаний 10; BOM: плита 1, болты 2, шайбы 4, гайки 2,
  объём и масса шайбы `π/4·(21² − 10,5²)·2`, масса плиты по формуле, объём болта в пределах 6 %
  от «стержень + шестигранник», общая масса — сумма строк; разнесённый вид из двух шагов
  (болты +50, гайки −30) на 0,5 и 2 — положения по формуле, документ не изменился;
  тесселяция — 4 сетки на 9 вхождений, спаны граней покрывают все треугольники, повторно
  известные сетки не передаются.
- **Подсборка, JSON, STEP**: плита с болтами сохранена и вставлена дважды как внешняя
  подсборка: плоский BOM — 4 болта, 18 деталей; по уровням — одна строка сборки ×2 с позициями
  1.1…, та же масса; сохранение → загрузка (`AssemblyLoaded`, 18 деталей, та же масса);
  экспорт STEP → импорт — те же 18 положений (1e-6).
- **Ошибки и каталог**: короткий болт, нет отверстия такого радиуса, неизвестный стандарт — без
  записи в историю; постановка в одно выбранное отверстие; отмена до пустого документа, ошибка
  «nothing to undo», повтор; вызов освобождённого документа — `Disposed`; `liveDocuments = 0`.

`tests/e2e-assembly/assembly.spec.ts` (2 теста, ~20 с): вставка корпуса и вала файлами
(корпус фиксирован, вал рядом, 6 СС); щелчки по цилиндру вала и отверстию — предложена
соосность, «Добавить»; щелчки по торцу вала и верху корпуса — совпадение; строка состояния
«1 степень свободы», значок вала «1 СС», вал на оси (40, 30), z = −40. Перетаскивание мышью
точки торца по четверти окружности: во время перетаскивания решение выполнено; после — то же
начало на оси (1e-6), ось поворота Z, угол изменился на 45°…135°, 1 СС, шаг «Drag component».
Крепёж: щелчок по отверстию Ø11, описание «Болт М10×40 ГОСТ 7798-70», постановка — 10
компонентов, болты в (15, 30, 22) и (65, 30, 22); пересечений 0; плотность корпуса 7850 в
свойствах; BOM: корпус 1, вал 1, болт 2, шайба 4, гайка 2, всего 10, масса корпуса по формуле;
снимок экрана. Второй тест: Ctrl+Z / Ctrl+Y (2 ↔ 1 СС), разнесённый вид вала +80 мм на
ползунке 0,5 и 1 (документ не меняется), сохранение в файл, новая сборка и открытие — те же
сопряжения и 1 СС, два элемента одного компонента — кнопка «Добавить» недоступна.

`tests/wasm/assembly_configurations.test.mjs` (2 теста): документ
`tests/assembly-fixtures/configured_block.json` (брусок со скруглением R = 2 и отверстием r = 5,
исполнения РЦ.080.00.010, -01, -02) вставлен, второе вхождение получает «-01»: источник
`Брусок.part.json#-01`, обозначение, материал 6061-T6; BOM — 2 строки, объёмы и массы `V·ρ` по
формуле, общая масса; «-02» без материала — плотность стали детали; возврат «как сохранена» —
одно определение, количество 2; отмена; неизвестное исполнение — ошибка; сохранение и загрузка
(`Loaded`), та же масса; вставка сразу в исполнении «-02», `registerPartSource`.

`tests/e2e-assembly/configurations.spec.ts` (1 тест, ~5 с): брусок вставлен дважды (одно
определение), второй компонент — «Свойства» → «Исполнение» «-01»: список из четырёх вариантов,
обозначение «РЦ.080.00.010-01», плотность 2700; BOM — две строки с обозначениями исполнений и
наименованиями, общая масса `V₀·7850 + V₁·2700`; «Отменить» — одна строка, количество 2.

`tests/wasm/assembly_design_table.test.mjs` (2 теста): корпус `block.json` (фиксирован), вал
`shaft.json` в отверстии (соосность; расстояние торца от низа корпуса — столбец), планка
`plate.json` (столбец включения), брусок `configured_block.json` (столбец исполнения);
исполнения РЦ.500.00.000 (планка, брусок как сохранён, 0) и -01 (без планки, брусок -01, 15).
Заголовки CSV столбцов, исполнения бруска в столбце, полное обозначение «РЦ.500.00.000-01»;
13 → 7 степеней свободы; торец вала на z = 0 и −15 (расстояние со знаком); BOM 4 → 3 строки,
масса бруска -01 `V·2700` по формуле; туда и обратно — те же положения; отмена и повтор
активации; `configurationBom` — количества [1, 0] и [0, 1], 4 и 3 детали; CSV туда и обратно с
точкой и запятой, ошибка неизвестного имени; файл v3 — таблица, базовые значения, активное
исполнение и положения базового. Вложенная подсборка: узел с двумя валами (второй исключён в
базовом исполнении) зарегистрирован как `unit.json`, вставлен; у определения `assemblySource`
и исполнения узла; «-01» у вхождения — источник `unit.json#-01`, обозначение
«РЦ.600.00.000-01», валов в BOM 1 → 2, отмена → 1.

`tests/e2e-assembly/assembly_configurations.spec.ts` (1 тест): брусок вставлен дважды; во
вкладке «Исполнения» — столбцы «Включить: <второй>» и «Исполнение: <первый>» (базовые
значения «включено», «как в файле компонента»), строки РЦ.700.00.000 и -01 (второй исключён,
первый «-01», список из пяти вариантов); выбор -01 — «Активно исполнение РЦ.700.00.000-01»,
«Исключено компонентов: 1», BOM — одна строка РЦ.080.00.010-01 с массой `V·2700`; первая
строка — две строки бруска базового исполнения, масса `2·V·7850`; «Отменить» — снова -01;
экспорт CSV с запятой (заголовок и строка «-01;;1;-01»), импорт исправленного текста меняет
наименование -01, активное исполнение сохраняется.

## Автосопряжения, ссылки, папки (A1b)

Раздел 18 `docs/assembly/ASSEMBLY_DOCUMENT.md`. Тексты — RU/EN (`assembly.auto.*`, `assembly.tree.*`
в `src/ui/app/messages/assembly.ts`), чистая логика — `src/ui/assembly/mateAssist.ts`.

- **Распознавание пары.** Когда в панели «Сопряжение» выбраны элементы A (двигаемый) и B (целевой)
  разных компонентов, ядро (`suggestMates`) распознаёт пару, панель показывает блок
  `mate-suggestion` (атрибут `data-kind`: `concentric`, `concentric+coincident`, `coincident`,
  `tangent`; радиус цилиндра или ребра). «Предпросмотр» (`mate-preview`) показывает положение
  двигаемого компонента, найденное решателем на копии документа (`previewMates`): документ и дерево
  не меняются, строка `mate-preview-state` — степени свободы или «решатель не сошёлся»; «Отменить
  предпросмотр» (`mate-preview-cancel`) возвращает вид. «Применить» (`mate-apply-suggestion`) — один
  шаг отмены (положение и сопряжения вместе).
- **Alt + перетаскивание.** В режиме «Перетаскивание» с нажатым Alt грань, за которую взяли
  компонент, и грань другого компонента под курсором в момент отпускания распознаются и сопрягаются
  (`applyMates`); внизу вьюпорта плашка `assist-note`. Это шаг отмены после самого перетаскивания.
- **Ссылки детали.** При вставке детали из библиотеки (`matchReferences`) ссылки сопряжений нового
  компонента сопрягаются с одноимёнными ссылками остальных (плашка «Сопряжено по ссылкам детали: N»);
  вставка и сопряжения — один шаг отмены. Ссылки задаются в редакторе детали (панель «Ссылки
  сопряжений», `docs/ui/PART_MODELING_UI.md`).
- **Правка ссылок сопряжения.** Щелчок по сопряжению в дереве открывает его в панели; выбор новых
  A и B и кнопка «Применить ссылки» (`mate-update-refs`) заменяют элементы того же сопряжения
  (`editMate`, один шаг отмены).
- **Дерево сопряжений.** Поле поиска `mate-search` (по названию, типу и именам компонентов без учёта
  регистра), флажок «Только выбранного компонента» `mates-of-component`, счётчик `mate-search-count`;
  папки сопряжений: «Папка сопряжений» (`mate-folder-add`), переименование на месте
  (`mate-folder-name-<id>`), свернуть, подавить или включить всю папку, удалить папку (сопряжения
  остаются), выбор папки у сопряжения (`mate-folder-select-<id>`).
- **Проверка.** Jest `mateAssist.test.ts` (поиск, фильтр по компоненту, группировка, матрицы
  предпросмотра), node `wasm_mate_references`, Playwright `tests/e2e-assembly/mate_assist.spec.ts`
  (распознавание и отмена, Alt-перетаскивание, вставка по ссылке «axis», папки и поиск).

## Гибкие подсборки

Дерево сборки: у подсборки метка «Жёсткая» / «Гибкая» (`data-testid=mode-<id>`, атрибут
`data-flexible`) и кнопка-переключатель (`flex-<id>`, `aria-pressed`); переключение — одна запись
истории («Flexible subassembly» / «Rigid subassembly»). Детали гибкой подсборки перетаскиваются
(`dragBeginComponent`); строка вложенного компонента в дереве выбирается щелчком и
используется шагом разнесённого вида «Добавить шаг для вложенного компонента»
(`explode-add-nested-step`). Тексты — RU/EN, `src/ui/app/messages/assembly.ts`. Проверка:
Jest `assemblyTreeFlexible`, node `tests/wasm/assembly_flexible.test.mjs`
(`wasm_assembly_flexible`), Playwright `tests/e2e-assembly/flexible.spec.ts`.

## Правка подсборки на месте

В строке подсборки, которую можно править (`editable`: файл без `#`, не исполнение), кнопка
«Править» (`edit-in-place-<id>`). Страница переходит в режим правки: полоса `edit-bar` с путём
«сборка › подсборка» (`edit-path`) и кнопками «Завершить правку» (`finish-edit`, запись в
определение или в файл подсборки, один шаг истории родителя) и «Отменить правку»
(`discard-edit`). Внутри работают прежние вкладки: сопряжения, вставка, массивы, исполнения,
отмена и повтор действуют на документ подсборки. «Сохранить» записывает сборку и скачивает
файлы внешних подсборок, правленных на месте (`pendingSources`, затем `sourceSaved`).
Изменение файла внешней подсборки в другой вкладке (одноимённый файл сборки передаётся
редактору свойством `siblingFiles`) или повторная загрузка одноимённого файла показывает
панель `external-changes`: «Перечитать» (`reload-<id>`, правка на месте отбрасывается) и
«Позже» (`later-<id>`). Список исполнений в свойствах показывается и у подсборки.
Тексты — RU/EN (`assembly.edit.*`). Проверка: Jest `assemblyTreeEditInPlace`, node
`wasm_assembly_subassembly_edit`, Playwright `tests/e2e-assembly/subassembly_edit.spec.ts`.

## Деталь в контексте (B1a)

Вкладка «Деталь в контексте» (`tab-context`, группа «Компоненты») открывает панель `context-panel`. Описание слоя —
`docs/assembly/IN_CONTEXT.md`.

- **Новая деталь на грани.** «Выбрать грань» (`context-pick-base`) включает захват: щелчок по плоской грани в окне
  подставляет её (`context-pick-base-value`). Профиль (`context-profile`: прямоугольник или окружность), размеры
  (`context-width`, `context-height`), «Наружу от грани» (`context-outward`), длина (`context-distance`) или флажок
  «До грани другого компонента» (`context-upto-check`) с выбором грани-предела (`context-pick-limit`). «Создать деталь»
  (`context-create`, недоступна без грани и верных размеров, причина — `context-missing`) делает деталь закреплённой на
  месте одним шагом истории.
- **Правка в контексте.** Кнопка «В контексте» в строке детали дерева (`edit-in-context-<id>`; только детали с документом)
  или `context-open` открывает редактор `context-editor`: операции, внешние ссылки, объём детали
  (`context-volume`, `data-volume`). Остальные компоненты рисуются прозрачными (0.28) и выбираются; атрибут
  `data-context-active` у окна — вхождение под правкой. Полоса `context-bar` с «Завершить правку детали»
  (`context-bar-finish`, `context-finish`). Каждая операция записывается в деталь сразу (один шаг истории сборки,
  «Правка детали в контексте»), деталь остаётся открытой; отмена и повтор сборки закрывают деталь и действуют на
  документ сборки.
- **Ссылки.** Список ссылок детали (`context-link-<id>`, `data-link-state`) с кнопками «Заморозить / Разморозить»
  (`link-freeze-<id>`), «Заблокировать / Разблокировать» (`link-lock-<id>`), «Разорвать» (`link-break-<id>`), «✕»
  (`link-remove-<id>`; нельзя, пока ссылка используется). «Новая связь»: грань источника, выбранная в окне
  (`context-add-face`), или выбранные рёбра (`context-add-edges`).
- **Операции со ссылками.** «До грани» (`context-up-to`): выдавливание берёт предел из ссылки; плоскость со смещением
  от грани (`context-datum`, `context-offset`); проекция рёбер в эскиз (`context-project`).
- **Дерево.** Значок состояния связей у детали (`link-state-<id>`, `data-link-state`): ↻ устарела, ⚠ потеряна, ⛓
  разорвана, ❄ заморожена, ∞ актуальна; подсказка называет состояние.
- **Перестроение.** «Перестроить по связям (N)» (`context-rebuild`; N — число деталей с устаревшей связью) —
  `rebuildInContext`, один шаг истории; недоступна, когда перестраивать нечего. Сообщение «Перестроено деталей: N».

Тексты — RU/EN (`assembly.context.*`, `assembly.link.*`, `kernel.msg.ec*`). Проверка: Jest `inContext.test.tsx`
(спецификация новой детали, действия ссылки, значок и кнопка дерева на RU и EN), узловой `wasm_in_context`,
Playwright `tests/e2e-assembly/in_context.spec.ts` (деталь «до грани» плиты: объём 120·30; плита выше на 12 —
значок «устарела», перестроение даёт 120·42; заморозка не следует за плитой; разрыв хранит геометрию; отмена).
Для сквозных тестов страница отдаёт `window.bendcoreAssembly.moveComponent`.

### Адаптивные детали и циклы (B1b)

Описание слоя — `docs/assembly/IN_CONTEXT.md`, разделы 9–10.

- **Флажок «адаптивный».** В редакторе детали (`context-editor`) раздел «Адаптивные параметры» показывает переменные
  детали: флажок (`context-adaptive-<имя>`), поля границ «мин.» / «макс.» (`context-adaptive-min-<имя>`, `-max-`; пустое
  поле — без границы; неверные границы блокируют флажок и показывают причину), удаление переменной
  (`context-var-remove-<имя>`) и кнопку «Длина выдавливания» (`context-var-bind-<имя>`) — привязать размер первой операции
  выдавливания к переменной. Форма «Добавить переменную» (`context-var-name`, `context-var-value`, `context-var-add`).
  Каждое действие — шаг истории «Правка детали в контексте».
- **Значок в дереве.** У адаптивной детали стоит ⇔ (`adaptive-<id>`, `data-adaptive` — переменные; подсказка называет
  значения).
- **Решение.** Панель без открытой детали показывает «Адаптивные детали» (`context-adaptive-parts`,
  `adaptive-part-<определение>`) и кнопку «Решить адаптивные параметры» (`context-solve-adaptive`; один шаг истории
  «Решение адаптивных параметров»; сообщение — найдено или сопряжения не удовлетворены в границах). «Перестроить по связям
  (N)» (`context-rebuild`, N — устаревшие детали и адаптивные) решает и ссылки, и адаптивные параметры.
- **Цикл.** Когда граф зависимостей замкнут (файл с циклом или отвергнутая ссылка), панель показывает блок
  `context-cycle` (`data-chain` — «A → B → A») с шагами `context-cycle-step-<n>` (`data-kind`: `externalReference` или
  `adaptive`) и подсказкой, как разорвать цикл; ошибка ядра показывается по шаблону `kernel.msg.adCycle`
  («Цикл зависимостей: …») на RU и EN.
- **Блокировка ссылки** держит геометрию как заморозка: значок ❄, пометка «(заблокирована)», кнопка «Разморозить»
  недоступна, пока ссылка заблокирована.

Тексты — RU/EN (`assembly.adaptive.*`, `assembly.cycle.*`, `kernel.msg.ad*`). Проверка: Jest `adaptive.test.tsx` (границы,
цепочка, значок дерева, флажок, кнопки, блок цикла на RU и EN), узловой `wasm_assembly_adaptive`, Playwright
`tests/e2e-assembly/adaptive.spec.ts` (порт 3254: шток на корпусе, переменная `L`, флажок, сопряжение с плитой,
«Решить» даёт `L = 30` и объём `π·4²·30`, плита выше на 9 — «Перестроить» даёт `L = 39`, ссылка плиты на шток отвергается с
цепочкой). Для сквозных тестов страница отдаёт `window.bendcoreAssembly.fixComponent` и `addMate`.

## Разнесённые виды, состояния отображения и исполнения уровня 2 (C4)

Описание модели — `docs/assembly/EXPLODE.md`. Вкладка «Анализ → Представление» содержит «Разнесённый вид» и
«Состояния отображения».

- **Панель `explode-panel`.** Список видов (щелчок включает показ), ползунок `explode-slider` (0 … полный ход вида),
  «Разнести» / «Собрать» (`explode-play`, `explode-play-assemble`) и «Стоп» (`explode-stop`) — анимация по кадрам
  `explodeAnimation` с сглаживанием вида, длительность — `explode-duration` (секунды, применяется при выходе из поля),
  флажок «Линии разнесения» (`explode-lines`). «Автоматическое разнесение»: зазор `explode-gap`, кнопки «По
  сопряжениям» (`explode-auto-mates`) и «Радиально от оси Z» (`explode-auto-radial`, точка оси — поля центра); созданный
  вид сразу показывается. Новый вид: вид шага `explode-kind` (перенос, поворот, радиальный), ось/направление
  `explode-direction`, точка оси `explode-pivot-x/y/z` (для поворота и радиального), угол `explode-angle` (градусы),
  смещение `explode-distance`, флажок `explode-sequential` (шаги по очереди или вместе), «Добавить шаг для выбранного
  компонента» и «… вложенного компонента», «Создать вид».
- **Окно.** Линии разнесения рисуются пунктиром поверх деталей (`data-explode-lines` на контейнере — число линий);
  при смене показываемого вида и хода они пересчитываются в ядре (`explodeLines`).
- **Панель `display-states-panel`.** Список состояний (радио `display-state-none`, `display-state-<i>`), добавление по
  имени (`display-state-name`, `display-state-add`), удаление. Для активного состояния — запись для выбранного
  компонента (или всей сборки, если ничего не выбрано): видимость (`display-visible`), цвет (`display-use-color`,
  `display-color`), непрозрачность (`display-use-opacity`, `display-opacity`), стиль (`display-style`), «Добавить запись»
  (`display-apply`); записи перечислены в `display-entries` и удаляются по одной. Окно применяет состояние к
  деталям: скрытые не рисуются и не выбираются, цвет и непрозрачность, каркас (без заливки), «с рёбрами» и «без рёбер»
  у стиля заливки, «скрытые линии видны» — полупрозрачная заливка с рёбрами. Состояние не зависит от исполнений.
- **Исполнения.** «+ Столбец» предлагает «Фиксация», «Положение» (`x y z rx ry rz`), «Цвет» (`#RRGGBB`/`none`) для
  каждого компонента и «Число экземпляров» для каждого массива (линейный, круговой, по кривой, цепочка). Кнопки
  «Импорт XLSX» (`asm-config-import-xlsx`) и «Экспорт XLSX» (`asm-config-export-xlsx`) рядом с CSV.
- **Чертёж.** Разнесённый вид выбирается в чертеже сборки вызовом `setAssemblyExplode`; линии идут на все виды как
  тонкая штрихпунктирная (ГОСТ 2.303).

**Формат v34.** У нового шага вложенного компонента — список «Система координат шага»
(`explode-frame`: подсборки или мировая), у радиального — «Опорная точка радиального шага»
(`explode-reference`: центр масс или центр габарита). У автоматического разнесения — флажок «Без
пересечений деталей» (`explode-avoid`); «Радиально от выбранной оси» берёт ось из поля «Ось» /
«Направление» нового шага. Оставшиеся пересечения и исполнения, положения в которых не удалось
сохранить при переносе компонента, показываются в строке сообщения.

## Выполнение в Web Worker (фаза 5)

Страница вызывает модуль не напрямую, а через воркер (`docs/ui/APP_SHELL.md`): загрузчик
возвращает `WasmClient`, методы API на странице асинхронны (`Promise`), ошибки — тот же
`KernelError`. Долгие вызовы показывают индикатор с кнопкой «Прервать»; после отмены или сбоя
модуля документ восстанавливается в новом воркере по журналу правок с историей отмены или из
снимка последнего завершённого изменения (`docs/ui/APP_SHELL.md`, «Восстановление после
прерывания и сбоя»). Тестовый хук страницы получил
`idle()` — сквозные тесты читают состояние после него. Синхронный API `src/wasm/*_api.mjs`
не изменился и используется в node-тестах и внутри воркера.

## Операции с компонентами (A4b)

Панель «Операции» (вкладка «Компоненты» ленты) собирает операции раздела 19
`docs/assembly/ASSEMBLY_DOCUMENT.md`; каждая — один шаг отмены, сообщение о результате — в строке
уведомлений. Выбор компонентов — щелчок по строке дерева, Ctrl/Shift/Cmd-щелчок добавляет или
убирает компонент верхнего уровня (множественный выбор подсвечивается), а также выбор на модели
в режиме «компонент» (Shift добавляет).

- **Подсборка.** «Сформировать подсборку» (`ops-form`) берёт выбранные компоненты, имя и флажок
  «гибкая»; «Растворить подсборку» (`ops-dissolve`) доступна для выбранной подсборки.
- **Уровень в дереве.** Строку компонента можно перетащить на строку подсборки или на заголовок
  «Компоненты» (`tree-drop-top`) — вынос на верхний уровень; допустимая цель обводится пунктиром.
  То же — списком в панели (`ops-parent`, `ops-move-level`). Мировое положение сохраняется,
  сопряжения переписываются.
- **Копирование.** Число экземпляров подряд и сдвиг между ними, «Копировать сопряжения» и
  «с теми же элементами». Для каждого сопряжения, которому нужна новая ссылка, панель
  (`ops-pending`) просит щелчком выбрать элемент на модели вместо внешнего; кнопки «Оставить
  прежний элемент», «Пропустить сопряжение», «Закончить выбор». Щелчок по модели в этом режиме
  не меняет выбор компонентов.
- **Перемещение и поворот.** Способы: сдвиг вдоль оси мира или на вектор, поворот вокруг оси мира
  или вокруг оси по трём точкам (ось через вторую точку), совмещение тройки точек с другой
  тройкой. Привязка — шаг в мм или градусах. Кнопка «Взять с модели» подставляет мировую точку
  последнего щелчка. Сопряжения после движения решаются только при флажке «Решать сопряжения».
- **Выравнивание по граням.** Элемент подвижного компонента (A), затем опоры (B) выбираются на
  модели (слоты как у панели сопряжений), условие и направление — списками; «Выровнять» ставит
  компонент в положение сопряжения и не создаёт сопряжения.

Ограничения: те же, что в разделе 19 документа сборки (компоненты массивов, жёсткие сопряжения
через границу выбора, закреплённые компоненты вне гибкой подсборки — отказ с сообщением);
перетаскивание в дереве работает мышью (на сенсорных экранах — список в панели). Проверка:
`tests/e2e-assembly/component_ops.spec.ts` (порт `ASSEMBLY_PAGE_PORT=3251`).

## Панели генераторов, трасс, рам, цепей, проекта и стандартных изделий

Описание интерфейса — в документах функций; здесь только соответствие команды ленты и файла.

| Команда ленты | Файл панели | Документ | Сквозной тест |
|---|---|---|---|
| **Генераторы** | `GeneratorsPanel.tsx` | `../assembly/GENERATORS.md`, раздел 5 | `tests/e2e-assembly/generators.spec.ts` |
| **Трубопроводы** | `RoutingPanel.tsx` | `../assembly/PIPING.md` | `tests/e2e-assembly/piping.spec.ts` |
| **Жгуты** | `HarnessPanel.tsx` | `../assembly/HARNESS.md` | `tests/e2e-assembly/harness.spec.ts` |
| **Рамы** | `FramesPanel.tsx` | `../assembly/FRAMES_IN_ASSEMBLY.md` | `tests/e2e-assembly/frames.spec.ts` |
| **Размерная цепь** (линейная, плоская, угловая; «Назначить допуски», F10) | `ToleranceChainPanel.tsx` | `../assembly/TOLERANCE_CHAINS.md` | `tests/e2e-assembly/tolerance_chain.spec.ts` |
| **Проект** | `ProjectPanel.tsx` | `../assembly/EXCHANGE.md` | `tests/e2e-assembly/exchange_level2.spec.ts` |

Панель «Стандартные изделия» (`standard-panel`, F5a) дополнительно показывает статус сверки
(`standard-status`), загружает таблицу пользователя (`standard-table-file`, отчёт
`standard-table-report`, `standard-table-clear`) и обновляет изделия, построенные по изменившимся
строкам (`standard-update`, `updateStandardParts`) — `../assembly/STANDARD_DATA.md`, разделы 6 и 7.

## Ограничения

- Степени свободы показываются по подсистемам решателя: у компонентов, сопряжённых друг с
  другом, — общее число подсистемы (отметка «*»); разложения по компонентам решатель не даёт.
- Внешние подсборки при открытии берутся только из выбранных вместе файлов
  (`registerSource`); детали вставляются со встроенной геометрией, связи с файлами деталей
  (`source`) страница не создаёт — кроме документа детали с таблицей параметров: он
  регистрируется в модуле как источник (в пределах страницы; при открытии сохранённой сборки в
  новой странице такая деталь берётся из встроенной геометрии, `MissingEmbedded`, пока документ
  детали не вставлен заново).
- Вершины в сборке не выбираются (в сетках сборки нет положений вершин); рамка считается по
  проекции без учёта закрытости; перетаскивание — вхождений верхнего уровня (вложенное
  перетаскивает свою подсборку, кроме деталей гибкой подсборки, которые тянутся по отдельности). Площадь сечения сборки — сумма по деталям (перекрытия считаются
  дважды).
- Плоскость перетаскивания — плоскость грани или камеры; для движений, перпендикулярных
  обеим, нужно несколько жестов.
- Положение вставляемой детали — рядом с габаритом сборки; поворот при вставке — через API
  (`placement`).
- Вызовы модуля идут в Web Worker (`APP_SHELL.md`), страница не блокируется, но проверка
  пересечений больших сборок занимает время (`docs/qa/PERFORMANCE.md`). По умолчанию модуль
  однопоточный; при изоляции страницы и наличии сборки `-mt` берётся многопоточный
  (`web/wasm-threads.config.js`, `src/ui/worker/wasmWorker.ts`).
- Таблицы крепежа требуют сверки с официальными изданиями (`FASTENERS.md`, раздел 1); панель
  показывает это у стандарта со статусом `verified = false`.
- Сквозной тест есть только для Chromium.

## Большие сборки

Вкладка «Анализ → Большие сборки», панель `large-panel` (`docs/assembly/LARGE_ASSEMBLIES.md`).

- `large-pending` — число деталей без BRep; `large-resolve` разбирает все.
- `large-cache` — кэш тесселяции и уровни детализации: влияет на вид и на сохранение файла. Включён, если открытый
  файл уже содержит кэш (тогда же открытие облегчённое).
- Представление: `large-min-size`, `large-fasteners`, `large-internal`, `large-preview` (скрыть исключённые),
  `large-show-all`, `large-excluded`, `large-save`, список `large-representation` («Применить», «Удалить»).
- `large-shrinkwrap` — оболочка выбранного компонента верхнего уровня; `large-supplier` — скачать STEP для поставщика.
- Изменённые файлы деталей (F4): список `large-part-files` (`data-count`), строка `large-part-change-<определение>`
  (`data-state` — `Changed` или `Conflict`) с кнопкой `large-part-reload-<определение>` («Обновить кэш», один шаг отмены);
  то же предупреждение над видом — `external-changes` (`external-change-<определение>`, `data-kind` — `part` или
  `assembly`, кнопка `reload-<определение>`).
- Оболочки (F4): список `large-shells` (`data-count`), строка `large-shell-<определение>` (`data-state` — `current`,
  `stale`, `sourceMissing`), кнопка `large-shell-update-<определение>` («Обновить оболочку») доступна у устаревшей.
- Окно: `data-batches` = «инстансированных,нарисованных,отсечённых», `data-lod` — число нарисованных по уровням,
  `data-batch-edges` — число нарисованных отрезков рёбер инстансированных деталей (отсечённые не считаются).

## Скелет и компоновка (B2)

Кнопка `tab-skeleton` (группа «Компоненты») открывает панель `skeleton-panel` (`SkeletonPanel.tsx`, логика —
`skeleton.ts`): вставка скелета (`skeleton-input`), список и публикация элементов выбранной детали
(`publication-name`, `publication-feature`, `publish-feature`, `publish-element` — по грани или ребру, выбранным в окне),
новая деталь от скелета (`skeleton-source`, `skeleton-sketch`, `skeleton-upto`, `skeleton-distance`,
`skeleton-create`), копирование в деталь «в контексте» (`copy-source`, `copy-pub-*`, `copy-apply`), компоновка
(`layout-input`, `layout-info` с `data-dof`, `layout-dimension`, `layout-value`, `layout-drive`, `layout-sweep`,
`layout-parts`, `layout-remove`). Скелет рисуется с прозрачностью 0,18.

F3: размер скелета (`skeleton-size`, `skeleton-size-apply`, `skeleton-size-fit`), строгая публикация
(`strict-publications`, `violations-count`, `violations-check`, `violations`, `rebind-<определение>-<ссылка>`,
`rebind-all`), графическая компоновка: `layout-draw` / `layout-edit` открывают редактор эскиза на месте окна сборки
(`assembly-sketch`, `sketch-host`; модуль моделирования грузится при первом открытии), холст `layout-canvas` с блоками
`layout-block-<экземпляр>` (`data-x`, `data-y`, `data-angle`) и перетаскиванием, `layout-outside`, `layout-levels`,
`layout-part-block`, `layout-part-one`, сообщение `layout-message`. Кнопка «Эскиз…» (`feature-sketch-open`) в панели
операций сборки открывает тот же редактор для контура выреза. Подробности — `../assembly/SKELETON.md`, раздел 9.

## Операции сборки и серии отверстий (F7)

Панель «Операции сборки» (`features-panel`): «Откуда резать» (`feature-plane`: грань, XY, XZ, YZ; смещение
`feature-offset`), профиль выреза «По эскизу» (`feature-contour`: вершины `contour-x-N`/`contour-y-N`,
`contour-add-vertex`, окружности `circle-x-N`/`circle-y-N`/`circle-r-N`, `contour-add-circle`), правка готовой
операции (`feature-edit-<id>`, `feature-apply`, `feature-cancel`). Панель «Серия отверстий»: флажок «Обновлять
автоматически» (`series-auto-<id>`) и сообщение `series-error-<id>`. Панель «Исполнения»: столбцы операций сборки
(`featureSuppression`, `featureParameter`). Подробности — `../assembly/ASSEMBLY_FEATURES.md`.
