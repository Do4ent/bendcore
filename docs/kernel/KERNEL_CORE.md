# Ядро: Shape, обмен BRep/STEP, тесселяция (`bendcore_kernel`)

Фаза 0, пп. 4–5 `docs/ROADMAP_GENERAL_CAD.md`. Библиотека `bendcore_kernel` (STATIC),
исходники `src/kernel/`, заголовки `include/bendcore/kernel/`, пространство имён
`bendcore::kernel`, сборка — `cmake/kernel_core.cmake` (подключается при
`BENDCORE_WITH_OCCT=ON`). Основа — OCCT 8.0.1.

## Назначение

- `Shape` — значение-обёртка над `TopoDS_Shape`: проверка валидности, габарит, объём,
  площадь, центр масс, счётчики топологии.
- `TopologyIndex` — детерминированная нумерация граней, рёбер и вершин 0..n-1 с типами
  поверхностей и кривых. Эти индексы — общий язык для выбора во вьюпорте, именования и
  сериализации.
- `brep_io.hpp` — BRep в памяти: бинарный (BinTools) и текстовый (BRepTools).
- `step_io.hpp` — STEP из буфера и в буфер, без файловой системы, модель всегда в мм.
- `tessellation.hpp` — сетка для вьюпорта: треугольники сгруппированы по граням, полилинии
  рёбер, всё привязано к `TopologyIndex`.

Все функции возвращают `Result<T>` (`result.hpp`); исключения OCCT (`Standard_Failure`) и
`std::exception` перехватываются на границе модуля и превращаются в `Error` с кодом и текстом.

## API и примеры

### Shape и TopologyIndex (`shape.hpp`)

```cpp
#include <bendcore/kernel/shape.hpp>
using namespace bendcore::kernel;

Shape box(BRepPrimAPI_MakeBox(10, 20, 30).Shape());
ValidityReport check = box.checkValidity();      // check.valid, check.issues
auto v = box.volumeProperties();                 // v.value().volume == 6000, centerOfMass
auto s = box.surfaceProperties();                // area == 2200, centroid
auto b = box.boundingBox();                      // min {0,0,0}, max {10,20,30}
TopologyCounts c = box.counts();                 // 1 solid, 1 shell, 6 faces, 12 edges, 8 vertices

auto index = TopologyIndex::build(box);
for (const FaceInfo& f : index.value().faces())  // f.face, f.surface (SurfaceType)
    ...;
std::optional<std::uint32_t> i = index.value().faceIndex(someFace);  // ориентация не важна
```

| Метод | Ошибки |
|---|---|
| `checkValidity()` | не бросает; для пустой формы `valid=false` и причина «shape is null» |
| `boundingBox()` | `InvalidInput` (пустая форма), `InvalidShape` (нет геометрии) |
| `volumeProperties()` | `InvalidInput` (пустая форма или нет ни одного тела) |
| `surfaceProperties()` | `InvalidInput` (пустая форма или нет граней) |
| `TopologyIndex::build()` | `InvalidInput` (пустая форма) |

`SurfaceType`: `Plane, Cylinder, Cone, Sphere, Torus, BSpline, Other` (Other — Безье,
поверхности вращения и выдавливания, offset и прочие).
`CurveType`: `Line, Circle, Ellipse, BSpline, Other, Degenerated` (Degenerated — ребро,
стянутое в точку, например полюса сферы).

Строки `ValidityReport::issues` имеют вид `SHELL #0: BRepCheck_NotClosed` или
`EDGE #3 in FACE #1: BRepCheck_InvalidCurveOnSurface`, где номер — индекс подформы среди
подформ того же типа в порядке `TopExp::MapShapes`.

### BRep (`brep_io.hpp`)

```cpp
auto bytes = writeBrepBinary(shape);                     // Result<std::vector<uint8_t>>
auto back  = readBrepBinary(bytes.value());              // Result<Shape>
auto text  = writeBrepText(shape, {.withTriangles = true});
auto back2 = readBrepText(text.value());
```

`BrepWriteOptions::withTriangles` — сохранять ли триангуляцию граней и полигоны рёбер
(по умолчанию нет). Пустой вход, мусор, обрезанный файл, повреждённая структура (индекс
подформы вне таблицы, неизвестный тип кривой, слишком длинное ключевое слово) → `ParseError`
(индекс положения вне таблицы OCCT сам заменяет тождественным преобразованием) (раздел «Повреждённые файлы»); пустая форма при записи → `InvalidInput`.

### STEP (`step_io.hpp`)

```cpp
auto step = writeStep(shape, {.fileUnit = StepLengthUnit::Metre});  // Result<std::string>
auto read = readStep(step.value());                                 // Result<Shape>, в мм
auto big  = readStep(text, {.maxInputBytes = std::size_t(1) << 30});  // свой предел размера

// Вход не одним блоком памяти (byte_source.hpp): size() и read(offset, dst, count).
// WASM: JsByteSource над Uint8Array из JS (src/wasm/js_byte_source.hpp).
class FileSource : public ByteSource { /* size(), read() */ };
auto fromPieces = readStep(FileSource(...));                         // тот же Result<Shape>
```

`readStep(std::string_view)` = `readStep(MemoryByteSource(text))`: память читается на месте.
Источник без `contiguous()` читается кусками по 1 МиБ дважды — лексическая проверка и разбор
OCCT, — и целиком в памяти процесса не появляется (раздел «Чтение STEP кусками»).

Запись: AP214 IS, `STEPControl_AsIs`, единица файла — мм (по умолчанию), м или дюйм.
Чтение: все корни (`TransferRoots`), несколько корней — один компаунд
(`OneShape`). Нечитаемый текст, файл без корней, символ вне лексем STEP → `ParseError`;
вход больше `StepReadOptions::maxInputBytes` (по умолчанию `kStepDefaultMaxInputBytes` =
256 МиБ) → `InvalidInput`; корни без формы после передачи или пустая форма (ни одна вершина не передана — например, все корни отвергнуты
из-за ссылки на сущность неверного типа) → `OperationFailed`.

### Тесселяция (`tessellation.hpp`)

```cpp
TessellationParams p;
p.linearDeflection = 0.05;   // мм (или доля размера при relative = true)
p.angularDeflection = 0.2;   // рад
p.batchFaceLimit = 2048;     // граней на прогон BRepMesh (0 — вся форма за один прогон)
auto mesh = tessellate(shape, p);
for (const FaceSpan& span : mesh.value().faceSpans)
    // треугольники грани span.faceIndex: indices[span.firstIndex .. + span.indexCount)
```

`Mesh`:

| Поле | Содержимое |
|---|---|
| `positions` | float xyz на вершину, глобальные координаты, мм |
| `normals` | единичные float xyz на вершину, наружу из материала |
| `indices` | uint32, тройки; обход против часовой стрелки при взгляде снаружи |
| `faceSpans` | `{faceIndex, firstIndex, indexCount}` в порядке `TopologyIndex::faces()`; диапазоны идут подряд без перекрытий и покрывают все `indices` |
| `edgePolylines` | `{edgeIndex, points}` — точки xyz полилинии ребра |
| `missingFaces` | индексы граней, для которых BRepMesh не построил триангуляцию |
| `missingEdges` | индексы невырожденных рёбер без полигона |

Вершины не разделяются между гранями (у каждой грани свои вершины): иначе нормали на
острых рёбрах усреднялись бы. Индексы `faceIndex`/`edgeIndex` — это `TopologyIndex`, т. е.
выбор треугольника во вьюпорте даёт грань B-rep.

Ошибки: пустая форма, нет граней и рёбер, неположительный или NaN прогиб → `InvalidInput`;
сбой BRepMesh → `OperationFailed`; при `requireAllFaces = true` (по умолчанию) хотя бы одна
грань без триангуляции → `OperationFailed` с числом и номерами граней. При
`requireAllFaces = false` такие грани перечислены в `missingFaces`, остальная сетка
возвращается.

## Алгоритмы

- **Валидность**: `BRepCheck_Analyzer(shape, GeomControls=true)`; при `IsValid()==false`
  обходятся все подформы (`TopExp::MapShapes`), из `BRepCheck_Result` собираются статусы
  самой подформы и статусы в контексте (`InitContextIterator`), текст — `BRepCheck::Print`.
- **Габарит**: `BRepBndLib::AddOptimal(shape, box, useTriangulation=false,
  useShapeTolerance=false)` — точный габарит по геометрии без допусков.
- **Свойства**: `BRepGProp::VolumeProperties` / `SurfaceProperties`. Объём знаковый:
  у вывернутого тела (`Reversed()`) он отрицательный.
- **Индексация**: `TopExp::MapShapes(shape, TopAbs_FACE|EDGE|VERTEX)`; индекс = позиция в
  `NCollection_IndexedMap` минус 1. Порядок определяется обходом структуры формы
  (`TopExp_Explorer`), поэтому одна и та же форма и её круговой проход через BRep дают те же
  индексы. Подформы различаются по `IsSame` (TShape + Location): одно тело, вставленное
  дважды с разными положениями, даёт две группы граней. Тип поверхности — `BRepAdaptor_Surface::GetType`,
  тип кривой — `BRepAdaptor_Curve::GetType`, вырожденность — `BRep_Tool::Degenerated`.
- **BRep-ввод**: данные читаются через собственный `std::streambuf` поверх буфера (без
  копирования, с поддержкой `seekg`). В маске исключений потока стоят `failbit|badbit`:
  `BRepTools::Read` на обрезанном тексте иначе зацикливается в
  `BRepTools_ShapeSet::ReadGeometry` (не проверяет состояние потока), а так первое
  неудачное извлечение выходит исключением и превращается в `ParseError`.
- **STEP**: `STEPControl_Reader::ReadStream(name, istream)` (сигнатура 8.0.1), затем
  `SetSystemLengthUnit(1.0)` — модель в мм, `TransferRoots`, `OneShape`; читатель (модель
  STEP и результаты перевода) живёт только внутри `readStep` и освобождается до возврата формы.
  Поток — `detail::makeStreamBuf(source)`: для памяти `MemoryStreamBuf` на месте, для
  прочих источников `SourceStreamBuf` (буфер 1 МиБ, `underflow` дочитывает следующий кусок
  через `ByteSource::read`, `seekg` в пределах источника). Лексер OCCT сам читает поток
  блоками по 16 КиБ (`YY_READ_BUF_SIZE`), копии всего текста OCCT не делает. Запись:
  `STEPControl_Writer`, `Model()->SetLocalLengthUnit(1.0)`, `DESTEP_Parameters::WriteUnit`
  задаёт единицу файла, `Transfer(shape, STEPControl_AsIs, params)`, `WriteStream(ostream)`.
- **Тесселяция**: `BRepTools::Clean` (удаляет прежнюю триангуляцию, чтобы результат зависел
  только от параметров; триангуляция граней без поверхности сохраняется), затем
  `BRepMesh_IncrementalMesh` с `IMeshTools_Parameters{Deflection, Angle, Relative,
  InParallel}` — **пакетами независимых частей** (см. ниже). Для каждой грани из `TopologyIndex`:
  - `BRep_Tool::Triangulation(face, loc)`; узлы переводятся в глобальные координаты
    `loc.Transformation()`;
  - у грани `TopAbs_REVERSED` порядок узлов треугольника меняется (n2↔n3) и нормаль
    поверхности разворачивается — триангуляция OCCT ориентирована по параметризации
    поверхности (Du×Dv), а не по грани;
  - нормаль — по поверхности в UV-узле: `BRepLProp_SLProps` на `BRepAdaptor_Surface(face)`
    (адаптер учитывает положение грани, нормаль сразу глобальная). Где нормаль не определена
    (полюс сферы) или у грани нет поверхности/UV (триангуляция из сеточного импорта) —
    взвешенная по площади сумма нормалей соседних треугольников.
  - Полилиния ребра: `BRep_Tool::PolygonOnTriangulation(edge, tri, loc)` на триангуляции
    первой смежной грани (`TopExp::MapShapesAndAncestors`), для свободного ребра —
    `BRep_Tool::Polygon3D`. Вырожденные рёбра полилинии не имеют и в `missingEdges` не
    попадают.
  - Выходные массивы резервируются заранее по сумме узлов и треугольников всех граней (без
    перевыделений и временных двойных копий при росте).
- **Пакеты тесселяции** (`TessellationParams::batchFaceLimit`, по умолчанию 2048 граней).
  Один прогон BRepMesh на всю форму держит дискретную модель всех граней и рёбер
  (`BRepMeshData_Model` на общем `NCollection_IncAllocator`) до конца прогона: на STEP
  110,7 МиБ (41 622 грани) это +796 МиБ памяти, выделенной OCCT, на пике (замер ниже). Поэтому
  форма делится на **части**: грани, связанные общими рёбрами (ключ — ребро без положения,
  `TopTools_ShapeMapHasher`), и одна грань, вставленная дважды (ключ — грань без положения),
  объединяются системой непересекающихся множеств; свободное ребро присоединяется к части
  грани с тем же ребром или образует свою. Части укладываются целиком, в порядке первой
  грани в `TopologyIndex`, в компаунды не больше `batchFaceLimit` граней (часть крупнее
  предела идёт отдельным пакетом); каждая грань добавляется один раз, при первом вхождении,
  как это делает и `IMeshTools_ShapeExplorer`. На каждый пакет — свой
  `BRepMesh_IncrementalMesh::Perform(context)`; модель и рабочие аллокаторы освобождаются до
  следующего пакета, пик определяется крупнейшим пакетом, а не файлом.
  Сетка **не зависит** от размера пакета: BRepMesh дискретизирует ребро по всем граням
  модели, которые его ограничивают (они всегда в одном пакете), а грань — по своим рёбрам;
  порядок граней внутри части сохраняется. Единственная зависимость от всей формы — при
  `relative = true` прогиб ребра масштабируется наибольшим габаритом модели
  (`BRepMesh_Deflection::ComputeAbsoluteDeflection`): построитель модели пакета
  (`BRepMesh_ModelBuilder`, наследник в `tessellation.cpp`) подставляет габарит всей формы
  (`BRepBndLib::Add(shape, box, false)` → `BRepMesh_ShapeTool::BoxMaxDimension`, как в
  самом OCCT). `batchFaceLimit = 0` — один прогон на всю форму (прежнее поведение).
  Тест `BatchesGiveTheSameMeshAsOneRun` сверяет массивы поэлементно; на STEP 110,7 МиБ хэш
  (грань, число треугольников) по всем граням, число вершин (601 144) и треугольников
  (517 900) совпали с прогоном на всю форму.

## Повреждённые файлы

Файл пользователя может быть повреждён как угодно; читатели ядра (`readBrepBinary`,
`readBrepText`, `readStep`, `readStepAssembly` из `xcaf_io.hpp`, а через них загрузчики
документов детали и сборки) обязаны вернуть ошибку, а не уронить процесс. Fuzz-проверка
(`docs/qa/QA.md`, раздел 7) нашла 229 падений внутри читателей OCCT; защита в четыре слоя:

1. **OCCT с проверками в Release** (`docs/kernel/OCCT_BUILD.md`, раздел 6): без `-DNo_Exception`
   индекс подформы, положения, кривой, поверхности вне таблицы даёт `Standard_OutOfRange`
   (`NCollection_Array1::Value`, `TopTools_IndexedMapOfShape::FindKey` и др.), который
   читатели переводят в `ParseError`.
2. **OCCT как C++20**: ключевые слова разделов (`TShapes`, `Curves`…) OCCT читает
   `stream >> char[255]`; в C++20 это чтение ограничено размером массива (P0487), в C++17
   слово длиннее 254 байт переполняет стек (`stack smashing detected`).
3. **Защита от аппаратных сбоев** (`src/kernel/occt_fault_guard.*`, native POSIX): чтение
   выполняется внутри `runConvertingFaults`. Обработчик SIGSEGV/SIGBUS/SIGFPE, установленный
   один раз на процесс, переводит сбой потока, находящегося внутри защищённого вызова, в
   исключение OCCT (`OSD_SIGSEGV`, `OSD_SIGBUS`, `Standard_NumericError`) через
   `Standard_ErrorHandler::Abort` — тот же механизм `OCC_CATCH_SIGNALS`, что у OCCT в Draw и в
   самих трансляторах (STEP переводит каждую сущность в своей точке перехвата, поэтому сбой на
   одной сущности OCCT записывает как ошибку передачи и продолжает). Сбой вне защищённого
   вызова и в других потоках передаётся прежнему обработчику (ASan, libFuzzer, системный
   дамп) или действию по умолчанию. Это нужно для разыменования нулевых дескрипторов, которые
   OCCT не проверяет и в Debug: базовая кривая обрезанной кривой неизвестного типа
   (`GeomTools_CurveSet::ReadCurve` → `Geom_TrimmedCurve`), направление `VECTOR`, указывающее на
   `CARTESIAN_POINT` (`StepToGeom`). Ограничения: `longjmp` пропускает деструкторы кадров
   между сбоем и точкой перехвата — объекты прерванного чтения теряются (утечка памяти на
   каждый такой файл); сбой с порчей кучи обычно заканчивается SIGABRT распределителя и не
   перехватывается; переполнение стека не перехватывается (нет альтернативного стека
   сигналов); захваченный при сбое мьютекс OCCT останется захваченным. В WebAssembly сигналов
   нет: обращение по нулевому адресу читает линейную память, выход за её пределы — ловушка
   (`RuntimeError` JS), после которой модуль непригоден; там изоляция — Web Worker импорта
   (`docs/ui/APP_SHELL.md`), а слои 1, 2 и 4 действуют так же, как в native.

   **Код ошибки `ErrorCode::Fault`** (`include/bendcore/kernel/result.hpp`). Сбой, дошедший до
   точки перехвата читателя, возвращается не как `ParseError`, а с отдельным кодом `Fault`
   (`toString` — `"Fault"`): после `longjmp` состояние процесса уже не полностью надёжно
   (утечка объектов, возможно захваченный мьютекс), и вызывающий должен это знать, не разбирая
   текст. Распознавание — `detail::isConvertedFault(failure)` / `detail::faultOr(failure,
   иначе)`: обработчик сигнала записывает текст сбоя (с адресом) в `thread_local` буфер, и
   исключение считается сбоем, только если его тип — `OSD_SIGSEGV`, `OSD_SIGBUS` или
   `Standard_NumericError` (точно, `typeid`) и сообщение совпадает с записанным; обычное
   исключение OCCT того же типа (например, `Standard_NumericError("…")` из кода OCCT) остаётся
   `ParseError`. Сбой, который перехватила собственная точка OCCT (STEP — по сущностям), наружу
   не выходит и кода `Fault` не даёт (результат — обычный `ParseError`/`OperationFailed`).
   Проброс: `readBrepBinary`, `readBrepText`, `readStep`, `readStepAssembly` → `Fault`;
   загрузчик сборки (`assembly_v2`, встроенный BRep и внешний источник детали — сбой внешнего
   источника не заменяется встроенной геометрией, загрузка целиком завершается `Fault`),
   кэш документа детали (`modeling`: запись кэша со сбоем не пропускается, загрузка
   завершается `Fault`), загрузчик модели чертежа (`drawing_v2::fileModelLoader`) передают код
   без изменений; WASM-биндинги пишут `toString(code)` в `code` ответа, JS — `KernelError.code
   === 'Fault'` (`src/wasm/bendcore_kernel_api.d.mts`). В WASM сигналов нет, код возникает
   только в native; интерфейс распознаёт его по коду (`docs/ui/APP_SHELL.md`, «Сбой модуля»).
4. **Предварительная проверка STEP** (`src/kernel/step_preflight.*`) до разбора:
   - предел размера `maxInputBytes` (256 МиБ: читателю нужно около 10× размера файла,
     `docs/qa/PERFORMANCE.md`, — это ~2,5 ГиБ, предел 32-битного WASM-модуля 4 ГиБ);
   - лексическая проверка по ISO 10303-21: вне строк и комментариев допустимы только буквы,
     цифры, `_`, пробельные символы и `# $ & ( ) * + , - . / ; = ! "`. Лексер OCCT (`step.lex`,
     последнее правило `[^)]`) превращает любой другой символ в отдельный параметр, и строка
     из 200 000 символов `[` заставляла читатель выделить больше 8 ГиБ. Сканер повторяет
     состояния лексера OCCT (комментарий `/* */`, строка с правилом конца «апостроф, затем
     пробелы и `,` или `)`», всё после `END-ISO-10303-21;` пропускается), поэтому любой файл,
     который OCCT читает по назначению, проходит проверку; сообщение называет символ, строку
     и столбец. Проверены все 49 файлов STEP репозитория и сгенерированный файл 68 МБ
     нагрузочного теста — ни один не отвергнут.

Чтение STEP идёт из памяти без копии текста (`MemoryStreamBuf`), прежде `std::istringstream`
копировал вход.

Регрессия: `tests/kernel/test_kernel_malformed_input.cpp` (ctest `kernel_malformed_input`) —
по одному детерминированному входу на каждый класс дефектов (индекс подформы вне
диапазона — сообщение содержит `Standard_OutOfRange`; индекс положения вне диапазона —
тождественное положение, ребро от 0 до 10; ключевое слово 100 000 и 4096 символов в
тексте и двоичном BRep; обрезанная кривая на неизвестной базе; символ `[` с позицией; 200 000
`[` отвергаются быстрее 2 с, а внутри строки читаются; `[ ] { } ~ @ % ?` в строке и
комментарии не мешают (объём бруска 120 000, 6 граней), строка длиннее буфера лексера OCCT —
его собственная `ParseError`; предел размера; ссылка неверного типа — SIGSEGV внутри OCCT
доходит до точки перехвата транслятора, оболочка отброшена, `OperationFailed` «empty shape»;
тот же предварительный контроль у `readStepAssembly`), `tests/kernel/test_kernel_fault_guard.cpp`
(ctest `kernel_fault_guard`: SIGSEGV и SIGFPE → исключение, 50 сбоев подряд, вложенность,
исключения и значения проходят без изменений, сбой вне защиты по-прежнему убивает процесс
исходным сигналом; `ConvertedFaultsAreToldApartByCode` — SIGSEGV и SIGFPE дают `Fault`, а
`Standard_OutOfRange`, `Standard_NumericError` и `OSD_SIGSEGV`, брошенные кодом, — `ParseError`,
в том числе сразу после сбоя на том же потоке).

## Допуски и единицы

- Длины — миллиметры везде внутри bendcore; STEP пересчитывается при чтении из единицы
  файла (мм, м, дюйм и прочие, поддерживаемые OCCT) и записывается в выбранной единице.
- Углы — радианы.
- Свойства (`BRepGProp`) точны для аналитических поверхностей с относительной погрешностью
  ~1e-9 (тор ~1e-7); тесты сверяют с формулами с допуском 1e-9…1e-7.
- Сетка: `float` координаты (около 7 значащих цифр: при координатах ~1e3 мм погрешность
  ~1e-4 мм). Нормали единичные с погрешностью < 1e-5.
- Точность сетки задают `linearDeflection` (максимальное отклонение от поверхности) и
  `angularDeflection`; при грубом угловом прогибе (0.5 рад по умолчанию) площадь сферы
  занижена на проценты, при 0.004 мм / 0.5 рад — < 0.1 %.

## Ограничения

- Пик памяти тесселяции определяется крупнейшей **частью** формы (грани, связанные общими
  рёбрами, делить нельзя без изменения сетки): одно тело на 100 000 граней тесселируется
  одним прогоном BRepMesh, как и раньше. Пакеты снижают пик для файлов из многих тел.
- При `inParallel` параллельность внутри пакета (по граням пакета); пакеты идут по очереди.
  На STEP 110,7 МиБ (4 потока) время то же, что у одного прогона (4,8–5,0 с).
- `tessellate` изменяет триангуляцию, хранящуюся в TShape формы (стандартное поведение OCCT):
  формы, разделяющие TShape, видят новую триангуляцию. Для параллельной тесселяции одной и
  той же формы из разных потоков нужна внешняя синхронизация.
- Бесконечные грани (неограниченная плоскость) BRepMesh не триангулирует — они попадают в
  `missingFaces` или дают ошибку.
- STEP: читается только геометрия; при записи — AP214 IS без атрибутов. Имена, цвета, слои
  и структура сборки — модуль `bendcore_kernel_xcaf` (`docs/kernel/XCAF_IO.md`).
- Повреждённые файлы: см. одноимённый раздел; в WASM нет перевода аппаратных сбоев в ошибки.
- STEP больше 256 МиБ читается только с явно увеличенным `StepReadOptions::maxInputBytes`;
  `readStepAssembly` использует предел по умолчанию.
- `BrepWriteOptions` не сохраняет нормали триангуляции (нормали вычисляются заново при
  тесселяции).
- Отчёт валидности перечисляет статусы BRepCheck; исправление формы — модуль лечения
  геометрии (`healing.hpp`), не этот.

## Как тестировать

```bash
cmake -S . -B build-occt -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DBENDCORE_WITH_OCCT=ON -DBENDCORE_OCCT_DIR=/home/user/bendcore/third_party/occt-install-checked
cmake --build build-occt --target test_kernel_shape test_kernel_brep_io \
  test_kernel_step_io test_kernel_tessellation test_kernel_fault_guard test_kernel_malformed_input
ctest --test-dir build-occt -R '^kernel_' --output-on-failure
```

Тесты (`tests/kernel/`, GoogleTest) сверяют с независимыми эталонами:

- `test_kernel_shape` — объём, площадь, центр масс коробки, цилиндра, сферы, конуса, тора
  против формул; габарит повёрнутой коробки ((a+b)/√2); число и типы граней и рёбер
  (включая B-сплайн после `NurbsConvert`, эллипс и «прочее» у выдавленного эллипса);
  отрицательный объём вывернутого тела; тело с незамкнутой оболочкой → `NotClosed`;
  детерминированность и поиск индексов.
- `test_kernel_brep_io` — круговой проход bin/text: объём, по индексу — тип и площадь каждой
  грани, ориентация, координаты вершин; сохранение положения; триангуляция пишется только
  по запросу; случайные байты, пустой и обрезанный вход → `ParseError`.
- `test_kernel_step_io` — круговой проход STEP коробки, цилиндра, сферы (объём, число и типы
  граней); единицы мм/м/дюйм: в файле нужная единица и координаты угла в ней, после чтения —
  габарит в мм; компаунд из двух тел; мусор и STEP без данных → `ParseError`.
- `test_kernel_tessellation` — диапазоны граней покрывают все индексы без перекрытий,
  индексы < числа вершин, нормали единичные и согласованы с обходом треугольников; объём по
  теореме Гаусса — Остроградского положителен и равен объёму тела (замкнутость и наружная
  ориентация, в т. ч. для граней `REVERSED`); нормали сферы радиальные, включая полюса;
  площадь сетки сходится к 4πr² при уменьшении прогиба; относительный режим не зависит от
  масштаба; поворот+сдвиг (TopLoc) применён к вершинам, нормалям и полилиниям; два положения
  одного тела; полилинии рёбер на цилиндре, свободное ребро, вырожденные рёбра сферы;
  бесконечная грань → ошибка или `missingFaces`; грань только с триангуляцией; неверные
  параметры; пакеты по 1, 3, 7, 2048 граней дают те же массивы, что один прогон на всю форму
  (`batchFaceLimit = 0`), с абсолютным и относительным прогибом — на компаунде из трёх тел
  общего разбиения с общими гранями, цилиндра в двух положениях, сфер R0,5 и R8 и свободного
  ребра; 60 тел в пакетах по 16 граней — площадь и объём сетки против формул.
