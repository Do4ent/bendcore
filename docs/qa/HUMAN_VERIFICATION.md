# Что требует проверки человеком

Единый перечень всего, что в проекте помечено как непроверенное. Составлен по состоянию ветки на
коммите `c971e84f` (2026-12-24). Перечень не заменяет первичные документы: подробные формулировки —
по ссылке в графе «Основание». Значения таблиц здесь не повторяются: построчный чек-лист —
[`STANDARD_TABLES_CHECKLIST.md`](STANDARD_TABLES_CHECKLIST.md) (4866 значений: строки таблиц и
материалы из `data/`, массы по модели и значения жгутов; `docs/assembly/STANDARD_DATA.md`, раздел 4).

Редакция стандарта указана только там, где она записана в проекте. Год из обозначения в коде не
означает, что эта редакция действующая: сверять следует по действующей редакции.

## Сводка

| Раздел | Высокий (В) | Средний (С) | Низкий (Н) | Всего |
|---|---|---|---|---|
| 1. Сверка таблиц стандартов | 75 | 2 | 0 | 77 |
| 2. Марки материалов | 21 | 0 | 0 | 21 |
| 3. Инженерные коэффициенты, формулы и допущения | 28 | 3 | 7 | 38 |
| 4. Оформление чертежей и документов | 1 | 50 | 1 | 52 |
| 5. Открытие файлов в стороннем ПО и обмен | 12 | 6 | 1 | 19 |
| 6. Проверки на реальном оборудовании и в интерфейсе | 0 | 5 | 19 | 24 |
| 7. Эталоны и примеры расчёта | 3 | 2 | 0 | 5 |
| 8. Лицензии, производство, инфраструктура | 1 | 1 | 4 | 6 |
| **Итого** | **141** | **69** | **32** | **242** |

Пункт — одна строка таблиц ниже. Пункты различаются по объёму: от одной константы до таблицы из
нескольких сотен значений.

**Приоритет.** В — ошибка меняет массу или геометрию изделия либо передаваемого файла; С —
оформление документов и представление; Н — справочные расчёты, удобство, внешний вид.

## Порядок работы

1. Получить действующие редакции стандартов для пунктов приоритета В.
2. Раздел 1: сначала крепёж, подшипники и трубы, которые входят в выпускаемое изделие, затем
   остальные таблицы. Расхождения в `data/standards` — см. отметку J1.
3. Раздел 2: марки материалов (плотность определяет массу).
4. Раздел 3 (допуски ISO 286, листовой металл, жгуты, генераторы) и раздел 7 (примеры расчёта).
5. Раздел 5: открыть файлы в сторонних программах; раздел 4: нормоконтроль чертежей после сверки
   таблиц (иначе нормоконтролёр проверяет несверенные размеры).
6. Разделы 6 и 8 — по мере доступности оборудования и участников.

## Как отметить результат

| Код | Действие |
|---|---|
| J1 | В `data/standards/<tableId>.json` у строки `verification`: `verified: true`, `verifiedBy`, `verifiedAt` (ГГГГ-ММ-ДД), `clause` (пункт или таблица); без трёх последних полей схема не примет `true`. `verification` таблицы — когда сверены все строки, ряды и редакция. Затем `python3 scripts/check_standard_data.py`. Расхождение значения исправляется в самом JSON (`tableVersion` увеличить), чек-лист пересоздаётся `scripts/gen_standard_checklist.sh` (`docs/assembly/STANDARD_DATA.md`, раздел 5) |
| J2 | В `data/materials/<категория>.json` у марки: заполнить `designation`, `standard`, `edition`, сверить свойства, поставить `verified`, `verifiedBy`, `verifiedAt`, `clause`; при изменении свойств увеличить `version`; запустить `check_standard_data.py`. Расхождение значения исправляется в JSON (тот же порядок, что в J1) |
| SV | В [`../STANDARDS_VERIFICATION.md`](../STANDARDS_VERIFICATION.md): исправить значение в коде и связанные тесты, заменить отметку на «сверено (издание, год)» и убрать строку из перечня (порядок — в начале того документа). Для рядов крепежа в коде дополнительно `verified = true` и редакция в `TableInfo::source` (`docs/assembly/FASTENERS.md`, раздел 1) |
| PL | Отдельного поля нет. Записать результат (что проверено, чем и какой версией, дата, кто) в `docs/PROJECT_LOG.md` и уточнить соответствующий документ; найденную ошибку — записью об ошибке с примером файла |

**Обозначения в графе «Основание».** SV — `docs/STANDARDS_VERIFICATION.md`; SD —
`docs/assembly/STANDARD_DATA.md`; OIP — `docs/assembly/OPEN_ISSUES_PLAN.md`; PL —
`docs/PROJECT_LOG.md`; V1 — `docs/V1_READINESS.md`; прочие имена — одноимённые документы в `docs/`.

## 1. Сверка таблиц стандартов

### 1.1. Подшипники качения

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 1-1 | 39 строк; r: в коде r_s min ISO 15, учебные таблицы ГОСТ дают для 204–206 r = 1,5; правило d по двум последним цифрам (ГОСТ 3189); обозначение изделия (SV) | ГОСТ 8338-75 (ред. 1975); ISO 15 (редакция не указана) | `data/standards/ball-radial.json` | В | J1 | SD §5; SV |
| 1-2 | 18 строк; d, D, B, r взяты как у серий 02 и 03; соответствие обозначений ГОСТ и ISO (SV) | ГОСТ 5720-75 (ред. 1975); ISO 15 (редакция не указана) | `data/standards/ball-self-aligning.json` | В | J1 | SD §5; SV |
| 1-3 | 90 строк; d, D, B, r приняты равными шариковым 62xx/63xx; исполнения N/NU и NF, NJ, NUP по ГОСТ 3189; r1 колец без бортов (SV) | ГОСТ 8328-75 (ред. 1975); ISO 15 (редакция не указана) | `data/standards/roller-cylindrical.json` | В | J1 | SD §5; SV |
| 1-4 | 8 строк; обозначения ГОСТ для NN30 не внесены (SV) | ISO 15 (редакция не указана) | `data/standards/roller-double.json` | В | J1 | SD §5; SV |
| 1-5 | 27 строк; в первую очередь T и C серий 303 и 322 при d = 55, 60 и r серии 303; соответствие серий 72/73/75 и 302/303/322, суффикс «А» (SV) | ГОСТ 27365-87 (ред. 1987); ISO 355 (редакция не указана) | `data/standards/roller-tapered.json` | В | J1 | SD §5; SV |
| 1-6 | 9 строк; обозначения ГОСТ для NA49 не внесены (SV) | ГОСТ 4657-82 (ред. 1982); ISO 1206 (редакция не указана) | `data/standards/needle.json` | В | J1 | SD §5; SV |
| 1-7 | 18 строк; d, D, T, r и соответствие ГОСТ и ISO (SV) | ГОСТ 7872-89 (ред. 1989); ISO 104 (редакция не указана) | `data/standards/thrust-ball.json` | В | J1 | SD §5; SV |
| 1-76 | 16 строк (серии 22 и 23, d = 25…60); значения d, D, B, r записаны по памяти; обозначения ГОСТ 3505…3512 и 3605…3612 и их соответствие ISO 22205…22312 (SV; этап F5b) | ГОСТ 5721-75 (ред. 1975); ISO 15 (редакция не указана) | `data/standards/spherical-roller.json` | В | J1 | SD §5; SV; FASTENERS 10.1 |

### 1.2. Крепёж и шаги резьбы

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 1-8 | 8 строк; s, k, e, b (М6–М24); наличие М10×1 и М12×1,5 (SV) | ГОСТ 7798-70 (ред. 1970) | `data/standards/hex-bolt-gost7798.json` | В | J1 | SD §5; SV |
| 1-9 | 11 строк; s, k, e; длина резьбы b (SV) | ISO 4014 (редакция не указана) | `data/standards/hex-bolt-iso4014.json` | В | J1 | SD §5; SV |
| 1-10 | 11 строк; s, k, e (SV) | ISO 4017 (редакция не указана) | `data/standards/hex-bolt-iso4017.json` | В | J1 | SD §5; SV |
| 1-11 | 11 строк; принята таблица ISO 4762: совпадение с ГОСТ; мелкий шаг (SV) | ГОСТ 11738-84 (ред. 1984) | `data/standards/socket-screw-gost11738.json` | В | J1 | SD §5; SV |
| 1-12 | 11 строк; размеры винтов (SV) | ISO 4762 (редакция не указана) | `data/standards/socket-screw-iso4762.json` | В | J1 | SD §5; SV |
| 1-13 | 11 строк; s, m, e; мелкий шаг (SV) | ГОСТ 5915-70 (ред. 1970) | `data/standards/hex-nut-gost5915.json` | В | J1 | SD §5; SV |
| 1-14 | 11 строк; s, m, e (SV) | ISO 4032 (редакция не указана) | `data/standards/hex-nut-iso4032.json` | В | J1 | SD §5; SV |
| 1-15 | 11 строк; все размеры строк | ГОСТ 11371-78 (ред. 1978) | `data/standards/plain-washer-gost11371.json` | В | J1 | SD §5 |
| 1-16 | 11 строк; все размеры строк | ISO 7089 (редакция не указана) | `data/standards/plain-washer-iso7089.json` | В | J1 | SD §5 |
| 1-17 | 5 строк; ряд ограничен М5–М12 (SV) | ГОСТ 6402-70 (ред. 1970) | `data/standards/spring-washer-gost6402.json` | В | J1 | SD §5; SV |
| 1-18 | 9 строк; принята таблица фасок ISO 2338: совпадение с ГОСТ (SV) | ГОСТ 3128-70 (ред. 1970) | `data/standards/parallel-pin-gost3128.json` | В | J1 | SD §5; SV |
| 1-19 | 9 строк; все размеры строк | ISO 2338 (редакция не указана) | `data/standards/parallel-pin-iso2338.json` | В | J1 | SD §5 |
| 1-20 | 11 строк; мелкие шаги крепежа М8–М24 (SV) | ISO 261 (редакция не указана); ГОСТ 8724-2002 (ред. 2002) | `data/standards/thread-pitch-metric.json` | В | J1 | SD §5; SV |
| 1-21 | 7 строк; все размеры строк | ГОСТ 1476-93 (ред. 1993) | `data/standards/set-screw-cone.json` | В | J1 | SD §5 |
| 1-22 | 7 строк; все размеры строк | ГОСТ 1477-93 (ред. 1993) | `data/standards/set-screw-flat.json` | В | J1 | SD §5 |
| 1-23 | 7 строк; все размеры строк | ГОСТ 1478-93 (ред. 1993) | `data/standards/set-screw-dog.json` | В | J1 | SD §5 |
| 1-24 | 7 строк; все размеры строк | ГОСТ 1479-93 (ред. 1993) | `data/standards/set-screw-cup.json` | В | J1 | SD §5 |
| 1-25 | 7 строк; все размеры строк | ГОСТ 5918-73 (ред. 1973) | `data/standards/castle-nut.json` | В | J1 | SD §5 |
| 1-26 | 8 строк; все размеры строк | ГОСТ 13463-77 (ред. 1977) | `data/standards/lock-washer-tab.json` | В | J1 | SD §5 |
| 1-27 | 10 строк; значения приняты по ISO 1234 (SV) | ГОСТ 397-79 (ред. 1979) | `data/standards/split-pin-gost.json` | В | J1 | SD §5; SV |
| 1-28 | 10 строк; все размеры строк | ISO 1234 (редакция не указана) | `data/standards/split-pin-iso.json` | В | J1 | SD §5 |
| 1-29 | 8 строк; все размеры строк | ГОСТ 10299-80 (ред. 1980) | `data/standards/rivet-round.json` | В | J1 | SD §5 |
| 1-30 | 8 строк; все размеры строк | ГОСТ 10300-80 (ред. 1980) | `data/standards/rivet-countersunk.json` | В | J1 | SD §5 |

### 1.3. Стопорные кольца и уплотнения

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 1-31 | 17 строк; значения приняты по DIN 471; обозначение кольца по ГОСТ (SV) | ГОСТ 13942-86 (ред. 1986) | `data/standards/circlip-shaft-gost.json` | В | J1 | SD §5; SV |
| 1-32 | 17 строк; все размеры строк | DIN 471 (редакция не указана) | `data/standards/circlip-shaft-din.json` | В | J1 | SD §5 |
| 1-33 | 15 строк; значения приняты по DIN 472; обозначение кольца по ГОСТ (SV) | ГОСТ 13943-86 (ред. 1986) | `data/standards/circlip-bore-gost.json` | В | J1 | SD §5; SV |
| 1-34 | 15 строк; все размеры строк | DIN 472 (редакция не указана) | `data/standards/circlip-bore-din.json` | В | J1 | SD §5 |
| 1-35 | 18 строк; 18 колец, обозначение «-2-2»; SV называет также ГОСТ 18829-73 | ГОСТ 9833-73 (ред. 1973) | `data/standards/o-ring-gost.json` | В | J1 | SD §5 |
| 1-36 | 27 строк; ряд d1×d2 и обозначения (SV) | ISO 3601-1 (редакция не указана) | `data/standards/o-ring.json` | В | J1 | SD §5; SV |
| 1-37 | 10 строк; ряд d×D×h; плотность манжеты условна (SV) | ГОСТ 8752-79 (ред. 1979) | `data/standards/lip-seal.json` | В | J1 | SD §5; SV |

### 1.4. Пружины, шпонки, шлицы

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 1-38 | 33 строк; набор d×D1×n условный, позиции ГОСТ 13766–13776 в `spring-position.json` не внесены, таблица пуста (см. 1-77); G, τ3, поправка Валя, опорные витки (SV) | ГОСТ 13765-86 (ред. 1986) | `data/standards/spring-compression.json` | В | J1 | SD §5; SV |
| 1-39 | 33 строк; то же, что у пружин сжатия, плюс геометрия зацепов (SV) | ГОСТ 13765-86 (ред. 1986) | `data/standards/spring-extension.json` | В | J1 | SD §5; SV |
| 1-40 | 15 строк; b×h, t1, t2, фаски, диапазоны валов и длин, ряд 6…500, обозначение исполнений 2 и 3 (SV) | ГОСТ 23360-78 (ред. 1978) | `data/standards/key-parallel-gost23360.json` | В | J1 | SD §5; SV |
| 1-41 | 16 строк; все размеры строк | ГОСТ 24071-97 (ред. 1997) | `data/standards/woodruff-key.json` | В | J1 | SD §5 |
| 1-42 | 37 строк; z, d, D, b по сериям (SV) | ГОСТ 1139-80 (ред. 1980) | `data/standards/spline-straight-shaft.json` | В | J1 | SD §5; SV |
| 1-43 | 37 строк; z, d, D, b по сериям (SV) | ГОСТ 1139-80 (ред. 1980) | `data/standards/spline-straight-hub.json` | В | J1 | SD §5; SV |
| 1-44 | 11 строк; D, m, z и формулы смещения, da, df, Da (SV) | ГОСТ 6033-80 (ред. 1980) | `data/standards/spline-involute-shaft.json` | В | J1 | SD §5; SV |
| 1-45 | 11 строк; D, m, z и формулы смещения, da, df, Da (SV) | ГОСТ 6033-80 (ред. 1980) | `data/standards/spline-involute-hub.json` | В | J1 | SD §5; SV |
| 1-77 | Таблица позиций пружин пуста (0 строк): внести позиции по тексту ГОСТ 13766…13776 (обозначение «13766-12», разряд `series`, F3, d, D1, c1, s3; строки вносятся на уровне пользователя или проекта), затем сверить; выбор позиции работает только по внесённым строкам (этап F5b) | ГОСТ 13766-86 … ГОСТ 13776-86 | `data/standards/spring-position.json` | В | J1 | SD; SV; FASTENERS 10 |

### 1.5. Трубы, фитинги, фланцы

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 1-46 | 42 строк; наружный диаметр, стенка, условный проход (SV, «Трубопроводы») | ГОСТ 3262-75 (ред. 1975) | `data/standards/pipe-gost3262.json` | В | J1 | SD §5; SV |
| 1-47 | 26 строк; внесена выборка; диаметр, стенка, условный проход (SV, «Трубопроводы») | ГОСТ 8732-78 (ред. 1978) | `data/standards/pipe-gost8732.json` | В | J1 | SD §5; SV |
| 1-48 | 19 строк; внесена выборка; диаметр, стенка, условный проход (SV, «Трубопроводы») | ГОСТ 10704-91 (ред. 1991) | `data/standards/pipe-gost10704.json` | В | J1 | SD §5; SV |
| 1-49 | 19 строк; радиусы отводов (SV) | ГОСТ 17375-2001 (ред. 2001) | `data/standards/elbow-gost17375.json` | В | J1 | SD §5; SV |
| 1-50 | 19 строк; C и M, в том числе переходных тройников (SV) | ГОСТ 17376-2001 (ред. 2001) | `data/standards/tee-gost17376.json` | В | J1 | SD §5; SV |
| 1-51 | 18 строк; длина переходов, допустимые пары диаметров (SV) | ГОСТ 17378-2001 (ред. 2001) | `data/standards/reducer-gost17378.json` | В | J1 | SD §5; SV |
| 1-52 | 18 строк; высота заглушек (SV) | ГОСТ 17379-2001 (ред. 2001) | `data/standards/cap-gost17379.json` | В | J1 | SD §5; SV |
| 1-53 | 28 строк; тип 01, PN10 и PN16: D, D1, толщина, отверстия; уплотнительная поверхность не моделируется (SV) | ГОСТ 33259-2015 (ред. 2015) | `data/standards/flange-gost33259.json` | В | J1 | SD §5; SV |

### 1.6. Таблицы вне `data/standards` и сводные пункты

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 1-54 | Ряды длин болтов и винтов для умного крепежа; выход резьбы 1…3 шага и ввинчивание 0,5…3 d. В чек-листе этих рядов нет | ГОСТ 7798-70, ISO 4014/4017, ГОСТ 11738-84 / ISO 4762 | `src/assembly_v2/fasteners/smart.cpp` | В | SV | SV; SD §4 |
| 1-55 | Номера стандартов крепежа с мелкой резьбой (существует ли ISO 12474 для винтов ISO 4762); размеры головок и гаек приняты равными ISO 4014/4017/4762/4032 | ISO 8765, 8676, 12474, 8673 | `src/assembly_v2/fasteners/tables.cpp` (`finePitches`) | С | SV | SV |
| 1-56 | Действующие редакции стандартов классов прочности, ряды классов по изделиям, запись класса в обозначении | ГОСТ 1759.4-87 / ISO 898-1, ГОСТ 1759.5-87 / ISO 898-2 | `src/assembly_v2/fasteners/tables.cpp` (`finePitches`) | С | SV | SV |
| 1-57 | Ряды шагов резьбы M1–M48 (крупный и мелкие; ряды 2 и 3) | ISO 261 / ГОСТ 8724 | `src/modeling/features/thread.cpp` (`pitchTable`) | В | SV | SV |
| 1-58 | Диаметр сверла под резьбу: в коде правило D − P, значения ГОСТ 19257 округлены | ISO 2306 / ГОСТ 19257 | `src/modeling/features/thread.cpp` (`pitchTable`) | В | SV | SV |
| 1-59 | Сквозные отверстия, ряды 1–3, M1…M48: числа совпадают с bd_warehouse, не с изданием; расхождение ISO 273 M12–M16 | ГОСТ 11284-75 / ISO 273 | `src/modeling/features/hole_standards.cpp` | В | SV | SV |
| 1-60 | Цековки M3…M24 и зенковки M3…M10 (таблица ГОСТ 12876 не воспроизведена) | ГОСТ 12876-67 | `src/modeling/features/hole_standards.cpp` | В | SV | SV |
| 1-61 | Отверстия под штифты: ряды диаметров, посадка H7, конусность 1:50 | ГОСТ 3128-70 / ISO 2338 | `src/modeling/features/hole_standards.cpp` | В | SV | SV |
| 1-62 | Трубная цилиндрическая резьба G, 24 размера (сверено только с bd_warehouse) | ГОСТ 6357-81 | `src/modeling/features/thread_standards.cpp` | В | SV | SV |
| 1-63 | Трубная коническая R/Rc: d, d1, шаг, конусность, базовые длины | ГОСТ 6211-81 | `src/modeling/features/thread_standards.cpp` | В | SV | SV |
| 1-64 | Коническая дюймовая K (NPT): число ниток, длины L1, формулы E0, E1, h | ГОСТ 6111-52 (NPT) | `src/modeling/features/thread_standards.cpp` | В | SV | SV |
| 1-65 | Коническая метрическая MK 6…60: шаг, d1, конусность | ГОСТ 25229-82 | `src/modeling/features/thread_standards.cpp` | В | SV | SV |
| 1-66 | Основной профиль моделированной резьбы; допуск посадки грани выбран проектом | ГОСТ 9150-2002 / ISO 68-1 | `src/modeling/features/modeled_thread.cpp`, `src/modeling/document/curve_features.cpp` | В | SV | SV |
| 1-67 | Уголки: 15 и 10 размеров (h, b, t, R, r, масса 1 м) | ГОСТ 8509, 8510 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-68 | Швеллеры и двутавры: размеры, уклон полок, радиусы, массы | ГОСТ 8240, 8239, 26020 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-69 | Профильные трубы, 16 размеров: радиусы R = 2t, r = t приняты по формуле массы | ГОСТ 30245 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-70 | Трубы для рам (17, 11 и 9 размеров) и масса 1 м (отдельные таблицы от data/standards) | ГОСТ 8732, 10704, 3262 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-71 | Полоса и круг: массы по формулам, допуски не учтены | ГОСТ 103, 2590 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-72 | Уголки EN 10056 и IPE/HEA/HEB EN 10365: размеры, радиусы, массы | EN 10056, 10365 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-73 | Швеллеры UPN: соглашение о толщине полки и значения | EN 10279 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-74 | Профильные трубы EN 10219: пороги радиусов по толщине; таблица масс не задана | EN 10219 | `src/modeling/features/frame_profiles.cpp` | В | SV | SV |
| 1-75 | Массы единицы стандартных изделий (вопрос 25): внести `massKg` там, где стандарт даёт массу; тест допуска 2 % — часть 2 этапа F5a | стандарт соответствующей таблицы | `data/standards/*.json`, поле `massKg` (сейчас не заполнено ни в одной строке) | В | J1 | OIP H; SD §5 |

## 2. Марки материалов

### 2.1. 21 марка встроенной библиотеки (источник — поле `source` марки; программа пока читает `src/kernel/analysis/material.cpp`)

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 2-1 | S235 (EN 10025-2) (`steel_s235`), ρ = 7850 кг/м³ и прочие свойства; пусто: designation, edition | EN 1993-1-1:2005 3.2.6 (E, nu, density); EN 10025-2:2004 (ReH, t <= 16 mm); EN 1993-1-2:2005 3.4.1.3 (lambda at 20 C) | `data/materials/steel.json` | В | J2 | SD §5, §8; SV |
| 2-2 | S355 (EN 10025-2) (`steel_s355`), ρ = 7850 кг/м³ и прочие свойства; пусто: designation, edition | EN 1993-1-1:2005 3.2.6 (E, nu, density); EN 10025-2:2004 (ReH, t <= 16 mm); EN 1993-1-2:2005 3.4.1.3 (lambda at 20 C) | `data/materials/steel.json` | В | J2 | SD §5, §8; SV |
| 2-3 | C245 (GOST 27772) (`steel_c245`), ρ = 7850 кг/м³ и прочие свойства; пусто: edition | SP 16.13330.2017 (E, nu, density); GOST 27772-2015 (Ryn, t 2-20 mm) | `data/materials/steel.json` | В | J2 | SD §5, §8; SV |
| 2-4 | Steel 45 (GOST 1050) (`steel_45`), ρ = 7826 кг/м³ и прочие свойства; пусто: edition | GOST 1050-2013 (yield, normalised); density and E: Marochnik staley i splavov (ed. Zubchenko), steel 45 | `data/materials/steel.json` | В | J2 | SD §5, §8; SV |
| 2-5 | 12Kh18N10T (GOST 5632) (`stainless_12x18n10t`), ρ = 7920 кг/м³ и прочие свойства; пусто: edition | Marochnik staley i splavov (ed. Zubchenko) (density); GOST 5949 (0.2 % proof stress, bars) | `data/materials/stainless_steel.json` | В | J2 | SD §5, §8; SV |
| 2-6 | 1.4301 / AISI 304 (EN 10088) (`stainless_1_4301`), ρ = 7900 кг/м³ и прочие свойства; пусто: edition | EN 10088-1:2014 (density, E, lambda at 20 C); EN 10088-2:2014 (Rp0.2, hot rolled plate P); EN 1993-1-4:2006 (nu) | `data/materials/stainless_steel.json` | В | J2 | SD §5, §8; SV |
| 2-7 | 1.4404 / AISI 316L (EN 10088) (`stainless_1_4404`), ρ = 8000 кг/м³ и прочие свойства; пусто: edition | EN 10088-1:2014 (density, E, lambda at 20 C); EN 10088-2:2014 (Rp0.2, hot rolled plate P); EN 1993-1-4:2006 (nu) | `data/materials/stainless_steel.json` | В | J2 | SD §5, §8; SV |
| 2-8 | EN AW-6082 T6 (`al_6082_t6`), ρ = 2700 кг/м³ и прочие свойства; пусто: standard, edition | EN 1999-1-1:2007 3.2.5 (E, nu); EN 1999-1-1:2007 table 3.2a (f0); density: ASM Handbook vol. 2 (1990) | `data/materials/aluminum.json` | В | J2 | SD §5, §8; SV |
| 2-9 | EN AW-5083 O/H111 (`al_5083_o`), ρ = 2660 кг/м³ и прочие свойства; пусто: standard, edition | EN 1999-1-1:2007 3.2.5 (E, nu); EN 1999-1-1:2007 table 3.2a (f0); density: ASM Handbook vol. 2 (1990) | `data/materials/aluminum.json` | В | J2 | SD §5, §8; SV |
| 2-10 | 6061-T6 (`al_6061_t6`), ρ = 2700 кг/м³ и прочие свойства; пусто: standard, edition | ASM Handbook vol. 2 (1990), typical room-temperature values | `data/materials/aluminum.json` | В | J2 | SD §5, §8; SV |
| 2-11 | 2024-T3 (D16T analogue) (`al_2024_t3`), ρ = 2780 кг/м³ и прочие свойства; пусто: standard, edition | ASM Handbook vol. 2 (1990), typical room-temperature values | `data/materials/aluminum.json` | В | J2 | SD §5, §8; SV |
| 2-12 | 7075-T6 (`al_7075_t6`), ρ = 2810 кг/м³ и прочие свойства; пусто: standard, edition | ASM Handbook vol. 2 (1990), typical room-temperature values | `data/materials/aluminum.json` | В | J2 | SD §5, §8; SV |
| 2-13 | AMg6 (GOST 4784) (`al_amg6`), ρ = 2640 кг/м³ и прочие свойства; пусто: edition | GOST 4784-2019 (grade); density: Spravochnik po alyuminievym splavam | `data/materials/aluminum.json` | В | J2 | SD §5, §8; SV |
| 2-14 | Ti-6Al-4V (Grade 5) (`ti_6al4v`), ρ = 4430 кг/м³ и прочие свойства; пусто: standard, edition | ASM Handbook vol. 2 (1990), Ti-6Al-4V annealed, typical values | `data/materials/titanium.json` | В | J2 | SD §5, §8; SV |
| 2-15 | ABS (`plastic_abs`), ρ = 1040 кг/м³ и прочие свойства; пусто: designation, standard, edition | Typical values of unfilled grades (manufacturer datasheets vary by grade) | `data/materials/plastic.json` | В | J2 | SD §5, §8; SV |
| 2-16 | PA6 (dry) (`plastic_pa6`), ρ = 1130 кг/м³ и прочие свойства; пусто: designation, standard, edition | Typical values of unfilled grades (manufacturer datasheets vary by grade) | `data/materials/plastic.json` | В | J2 | SD §5, §8; SV |
| 2-17 | POM-H (`plastic_pom_h`), ρ = 1420 кг/м³ и прочие свойства; пусто: designation, standard, edition | Typical values of unfilled grades (manufacturer datasheets vary by grade) | `data/materials/plastic.json` | В | J2 | SD §5, §8; SV |
| 2-18 | PC (`plastic_pc`), ρ = 1200 кг/м³ и прочие свойства; пусто: designation, standard, edition | Typical values of unfilled grades (manufacturer datasheets vary by grade) | `data/materials/plastic.json` | В | J2 | SD §5, §8; SV |
| 2-19 | PMMA (`plastic_pmma`), ρ = 1190 кг/м³ и прочие свойства; пусто: designation, standard, edition | Typical values of unfilled grades (manufacturer datasheets vary by grade) | `data/materials/plastic.json` | В | J2 | SD §5, §8; SV |
| 2-20 | PTFE (`plastic_ptfe`), ρ = 2170 кг/м³ и прочие свойства; пусто: designation, standard, edition | Typical values of unfilled grades (manufacturer datasheets vary by grade) | `data/materials/plastic.json` | В | J2 | SD §5, §8; SV |
| 2-21 | PP (homopolymer) (`plastic_pp`), ρ = 905 кг/м³ и прочие свойства; пусто: designation, standard, edition | Typical values of unfilled grades (manufacturer datasheets vary by grade) | `data/materials/plastic.json` | В | J2 | SD §5, §8; SV |

## 3. Инженерные коэффициенты, формулы и допущения

### 3.1. Листовой металл

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-1 | Ряд номинальных толщин листа (92 значения, 0,35…50 мм); горяче- и холоднокатаный ряды не разделены | ГОСТ 19903-2015, ГОСТ 19904-90 | `src/modeling/features/sheet_metal/params.cpp` (`nearestSheetGauge`) | В | SV | SV |
| 3-2 | Множители минимального радиуса гиба по материалам | справочные ориентиры, стандарт не указан | `src/modeling/features/sheet_metal/params.cpp` (`minimumBendRadius`) | В | SV | SV |
| 3-3 | K-фактор: запись формулы, предел применимости, граничные значения (влияет на длину развёртки) | DIN 6935 | `src/modeling/features/sheet_metal/params.cpp` (`kFactorDin6935`) | В | SV | SV |

### 3.2. Инженерные генераторы

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-4 | Клиновые ремни: сечения Z, A–E, ряд длин, канавки, коэффициенты Cα, CL, Cz | ГОСТ 1284.1–1284.3, ГОСТ 20898 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | В | SV | SV «Инженерные генераторы» |
| 3-5 | Мощность на ремень P0 — приближённая оценка, не таблица стандарта (таблица `belt-power-gost1284` есть, но пуста — см. 3-33) | ГОСТ 1284.3 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | В | SV | SV; OIP H, вопрос 28 |
| 3-6 | Цепи ПР: шаг, ролик, валик, пластины, разрушающая нагрузка, масса; профиль зуба звёздочки — по формулам ГОСТ 591 (см. 3-34) | ГОСТ 13568, ГОСТ 591 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | В | SV | SV; OIP F6 |
| 3-7 | Пружины генератора: допускаемые напряжения по классам, длина при соприкосновении витков | ГОСТ 13764–13776 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | В | SV | SV |
| 3-8 | Болтовое соединение: упрощённый метод, пределы текучести классов, предел выносливости резьбы | по образцу VDI 2230 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | Н | SV | SV; GENERATORS §6 |
| 3-9 | Вал: предел выносливости 0,43σв, коэффициенты концентрации, масштабные и качества поверхности | источник в SV не назван | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | Н | SV | SV |
| 3-10 | Геометрия и смещение цилиндрической пары | ГОСТ 16532 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | В | SV | SV |
| 3-11 | Расчёт на прочность пары: ZE, ZH, Zε, YFS, Yβ, Yε, K, пределы выносливости; коэффициенты ZN, ZR, Zv, YN и масштабные приняты 1 | ГОСТ 21354 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | Н | SV | SV; GENERATORS |
| 3-12 | Коническая пара: углы делительных конусов при угле осей Σ 20–160° (`tg δ1 = sin Σ/(u + cos Σ)`), размеры, c* = 0,2; тангенциальный зуб βm ≤ 45° (см. 3-35) | ГОСТ 19624, ГОСТ 13754 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | В | SV | SV |
| 3-13 | Червячная пара: геометрия, b1, b2, daM2; колесо без выемки вершин; червяк построен операциями дерева (Revolve, Helix, Sweep), профиль витка 20° | ГОСТ 19650 | docs/assembly/GENERATORS.md; `src/assembly_v2/generators/` | В | SV | SV |

### 3.3. Зубчатые венцы

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-14 | Исходный контур: ρf* = 0,38 — значение ГОСТ или только ISO; редакция ГОСТ в таблице параметров | ГОСТ 13755-2015 / ISO 53:1998 | `include/bendcore/modeling/gear.hpp` (`BasicRack`) | В | SV | SV |
| 3-15 | Формулы геометрии и длины общей нормали W; эталоны теста не сверены со справочником | ГОСТ 16532-70 | `src/modeling/features/gear.cpp` (`gearGeometry`), `src/drawing_v2/annotations/gears.cpp` (`commonNormalLength`) | В | SV | SV |
| 3-16 | Порог предупреждения sa < 0,25m | ГОСТ 16532-70, справочники по зубчатым передачам | `gear.cpp` (`gearProfile`) | Н | SV | SV |

### 3.4. Жгуты

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-17 | Наружные диаметры изолированных проводов по 9 сечениям; марка провода не выбрана | ГОСТ 6323-79 (ориентир) | docs/assembly/HARNESS.md; чек-лист, разделы «Провода жгута», «Жгут» | В | SV | SV «Кабели и жгуты»; чек-лист №4754–4762 |
| 3-18 | Коэффициент укладки k = 1,2 в D = k·√(Σd²) | источник не определён | docs/assembly/HARNESS.md; чек-лист, разделы «Провода жгута», «Жгут» | В | SV | чек-лист №4763 |
| 3-19 | Минимальный радиус изгиба 6·D | источник не определён | docs/assembly/HARNESS.md; чек-лист, разделы «Провода жгута», «Жгут» | В | SV | чек-лист №4764 |
| 3-20 | Толщина оболочки кабеля 0,8 мм | источник не определён | docs/assembly/HARNESS.md; чек-лист, разделы «Провода жгута», «Жгут» | В | SV | чек-лист №4765 |
| 3-21 | Запас 5 % и припуск 30 мм на длину проводов | источник не определён | docs/assembly/HARNESS.md | С | SV | PL, приёмка восьмой волны |
| 3-22 | Собственная библиотека соединителей: стандарт не заявляется, проверить пригодность | стандарт не заявляется | docs/assembly/HARNESS.md | Н | SV | SV |

### 3.5. Трубопроводы

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-23 | Применимость фитингов ГОСТ 17375–17379 к трубам ГОСТ 3262 (диаметры отличаются на десятые доли мм); упрощённые обозначения фитингов | ГОСТ 3262-75, 17375…17379 | `src/assembly_v2/piping/` | В | SV | SV «Трубопроводы» |

### 3.6. Допуски и размерные цепи

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-24 | ISO 286: таблица IT и основные отклонения a…zc / A…ZC по тексту стандарта, эталоны тестов (значения j, J, t…zc, CD/EF/FG, j8, значения свыше 500 мм). Первым — m = 76 мкм для 2800–3150 мм | ISO 286-1/286-2, ГОСТ 25346–25347 | `src/drawing_v2/annotations/` | В | SV | SV, раздел «ISO 286»; ANNOTATIONS |
| 3-25 | ISO 286: правило Δ для K, M, N, P…U свыше 500 мм; M и N свыше IT8; начало t (24 мм), v (14 мм), y (18 мм) | ISO 286-1 | `src/drawing_v2/annotations/` | В | SV | SV, «ISO 286» |
| 3-26 | Термины размерных цепей | ГОСТ 16319-80 | docs/assembly/TOLERANCE_CHAINS.md | Н | SV | SV «Размерные цепи» |
| 3-27 | Формулы максимума-минимума и вероятностного метода, относительное рассеяние 1/9, 1/6, 1/3, асимметрия, t = 3 | ГОСТ 16320-80 | docs/assembly/TOLERANCE_CHAINS.md | В | SV | SV «Размерные цепи» |
| 3-36 | Плоские и угловые цепи (F10): коэффициенты влияния ξ как проекция звена на замыкающее, угловой член `ξ′ = (n × v)·d`, метод равных допусков и метод одного квалитета (единица допуска i = 0,45·∛D + 0,001·D мкм, старший подходящий квалитет), ограничение звеньев L ≤ 500 мм; сверить с текстом и примерами ГОСТ 16319-80 и ГОСТ 16320-80 | ГОСТ 16319-80, ГОСТ 16320-80 | `src/assembly_v2/tolerance_chains/planar.cpp`, `distribute.cpp`; docs/assembly/TOLERANCE_CHAINS.md, разделы 4, 11 | В | SV | SV «Размерные цепи»; TOLERANCE_CHAINS §11 |
| 3-37 | Поля предложенных допусков в «Назначить допуски»: `H` — `[0, +T]`, `h` — `[−T, 0]`, `js` — `±T/2`; отклонения те же `limitDeviations` (ISO 286, ГОСТ 25347), что у чертежа; поля выбирает пользователь, определения «отверстие или вал» нет | ISO 286-1, ГОСТ 25347-82 | `src/assembly_v2/tolerance_chains/distribute.cpp`; docs/assembly/TOLERANCE_CHAINS.md, раздел 11 | С | SV | SV «ISO 286»; TOLERANCE_CHAINS §11 |
| 3-38 | Смешанная плоская цепь «ось + нормаль плоскости»: знак нормали (`n` — направление первой оси, знак влияет только на знак углового члена при несимметричном допуске) и модуль угла (360° для ориентированных нормалей, 180° при наличии прямой) сверить на примере из практики; плоская грань в плоской цепи не поддерживается | ГОСТ 16319-80 | `src/assembly_v2/tolerance_chains/planar.cpp`; docs/assembly/TOLERANCE_CHAINS.md, раздел 11 | С | PL | TOLERANCE_CHAINS §11; PL, F10 |

### 3.7. Проектные допуски и эвристики

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-28 | Допуски поверхностей B3: 0,1° на границе, G2 приближённое, допуск сшивки | проектное решение, не стандарт | `LOFT_BOUNDARY.md`, раздел 4 | В | SV | SV |
| 3-29 | Допуски B4a: сшивка 0,001 мм, касание заполнения, продление поверхностей, толщина утолщения | проектное решение, не стандарт | `docs/modeling/SURFACES.md`, раздел 5 | В | SV | SV |
| 3-30 | Допуски B4b: порог толщины стенки 10 мм, пара граней 1e-6 мм, нечёткое объединение | проектное решение, не стандарт | `docs/modeling/SURFACES.md`, раздел 6 | В | SV | SV |
| 3-31 | Пороги распознавания резьбы и соосности в анализе сборки — эвристики (резьбовое пересечение: соосность 1e-3 мм, глубина до 30 % радиуса) | проектное решение | `src/assembly_v2/` | Н | SV | V1 §3; PL, этап A5a |

### 3.8. Рамы

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 3-32 | Учёт массы отрезка: в панели раскроя детали по объёму, в сборке линейная масса × наружная длина (значения различаются) — подтвердить принятое решение | проектное решение | docs/assembly/FRAMES_IN_ASSEMBLY.md | В | SV | PL, этап E4 и приёмка восьмой волны |
| 3-33 | Таблица мощности на ремень `belt-power-gost1284` пуста (0 строк): внести P0 по ГОСТ 1284.3 (сечение `series`, диаметр малого шкива `d1`, частота вращения `n`, `p0`) и сверить; до этого P0 — приближённая оценка | ГОСТ 1284.3 | `data/standards/belt-power-gost1284.json`; docs/assembly/GENERATORS.md, 3.2 | В | J1 | GENERATORS; SV; OIP F6 |
| 3-34 | Зуб звёздочки по формулам ГОСТ 591, набранным по памяти: радиус впадины, углы дуги и касательной, наружный диаметр; сверить профиль и построенную звёздочку по чертежу стандарта | ГОСТ 591-69 | docs/assembly/GENERATORS.md, 3.3; `src/assembly_v2/generators/` | В | SV | GENERATORS; SV |
| 3-35 | Тангенциальный зуб конической пары: линия зуба по развёртке конуса, профиль взят в поперечном сечении (не в нормальном), цилиндрическая пара — прочность по упрощённому ГОСТ 21354 (расчёта прочности конической пары нет); сверить с методикой | ГОСТ 19624; ГОСТ 21354 | docs/assembly/GENERATORS.md, 3.6, 3.7 | В | SV | GENERATORS; SV |

## 4. Оформление чертежей и документов

### 4.1. Листы, основная надпись, спецификации, исполнения, позиции

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 4-1 | Размеры граф основной надписи форм 1 и 2а, строки изменений | ГОСТ 2.104 | `src/drawing_v2/title_block*.cpp` | С | SV | SV |
| 4-2 | Раскладка полей основной надписи 180×36, высота наименований, обязательные поля | ISO 7200:2004 | `src/drawing_v2/title_block.cpp` (`addIsoFrameAndTitleBlock`) | С | SV | SV |
| 4-3 | Поля и линия рамки, метки центрирования | ISO 5457 | `src/drawing_v2/title_block.cpp` (`addIsoFrameAndTitleBlock`) | С | SV | SV |
| 4-4 | Удлинённые форматы и сетка зон | ISO 5457, разд. 2, п. 3.5 | `src/drawing_v2/sheet.cpp` (`iso5457Sheet`), `src/drawing_v2/title_block.cpp` (`zoneGrid`, `zoneMarkingGeometry`) | С | SV | SV |
| 4-5 | Правила разметки зон ЕСКД, запись зоны | ГОСТ 2.104-2006 (зоны) | `src/drawing_v2/title_block.cpp`, `src/drawing_v2/document/drawing_document.cpp` (`positionZones`) | С | SV | SV |
| 4-6 | Пропорции знака метода проекций | ISO 5456-2 / ISO 128-30 | `src/drawing_v2/views/center_lines.cpp`, `render.cpp` (`renderCenterLines`) | С | SV | SV |
| 4-7 | Ширины граф спецификации форм 1 и 2 | ГОСТ 2.106, 2.104 | `src/drawing_v2/` | С | SV | SV |
| 4-8 | Позиции подсборок на сборочном чертеже | ГОСТ 2.106-96, ГОСТ 2.109-73 | `src/drawing_v2/annotations/specification.cpp` (`dissolve`), `src/drawing_v2/document/model_snapshot.cpp` (`positionOwner`) | С | SV | SV |
| 4-9 | Отрезки и трубы в спецификации, раздел «Материалы» | ГОСТ 2.106-96 (verified=false, требует человека) | `src/drawing_v2/annotations/specification.cpp` (`materialItem`), `group_documents.cpp` | С | SV | SV |
| 4-10 | Групповой чертёж: таблица исполнений, «См. табл.» | ГОСТ 2.113-75, разд. 2 | `src/drawing_v2/document/group_drawing.cpp`, `src/drawing_v2/annotations/group_documents.cpp` | С | SV | SV |
| 4-11 | Групповая спецификация: графы, ширины, заголовки, нумерация | ГОСТ 2.113-75, разд. 4 | `src/drawing_v2/annotations/group_documents.cpp` | С | SV | SV |
| 4-12 | Исполнение зеркальной детали: суффикс «-01», порядок нумерации, надпись | ГОСТ 2.113-75 | `src/modeling/document/body_features.cpp` (`MirrorPart`), `PartDocument::orientationSign()` | С | SV | SV |
| 4-13 | Зеркальное отражение компонента сборки: обозначение «-01», запись в спецификации | ГОСТ 2.113-75 | `src/assembly_v2/document/mirror.cpp` | С | SV | SV |
| 4-14 | Полки позиций: порядок, непересечение, зазоры, номера пунктов | ГОСТ 2.109-73, ГОСТ 2.316-2008 | `src/drawing_v2/annotations/balloon_layout.cpp`, `src/drawing_v2/document/drawing_document.cpp` | С | SV | SV |

### 4.2. Виды, разрезы, линии, штриховка

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 4-15 | Стрелки и буквы разрезов и видов | ГОСТ 2.305 | `src/drawing_v2/views/` | С | SV | SV |
| 4-16 | Дополнительный вид, знак «повернуто» | ГОСТ 2.305-2008, п. 5.4–5.6 | `src/drawing_v2/views/render.cpp` (`rotationSignGeometry`, `viewArrowGeometry`) | С | SV | SV |
| 4-17 | Штриховка по материалу: рисунки, номера пунктов, классификация | ГОСТ 2.306-68, табл. 1 | `src/drawing_v2/views/hatch_materials.cpp`, `src/drawing_v2/document/model_snapshot.cpp` (`hatchMaterialOf`) | С | SV | SV |
| 4-18 | Штриховка смежных сечений, палитра шагов | ГОСТ 2.306-68 | `src/drawing_v2/views/render.cpp` (`hatchPatterns`) | С | SV | SV |
| 4-19 | Местные и сложные разрезы, условности: номера пунктов | ГОСТ 2.305-2008 | `src/drawing_v2/views/section_cuts.cpp`, `src/drawing_v2/document/section_rules.cpp` | С | SV | SV |
| 4-20 | Что не рассекается в продольном разрезе, критерий «продольный» | ГОСТ 2.109-73, ГОСТ 2.305-2008 | ось·нормаль\ | С | SV | SV |
| 4-21 | Центровые линии отверстий на окружности центров | ГОСТ 2.303, 2.305, 2.307 (центровые) | `src/drawing_v2/views/center_lines.cpp`, `render.cpp` (`renderCenterLines`) | С | SV | SV |
| 4-22 | Волнистая линия и штрихи перегибов | ГОСТ 2.303-68 | `render.cpp` (`makeWavyPath`, `renderSteppedPlaneMark`) | С | SV | SV |
| 4-23 | Линия сгиба развёртки: штрихи и промежутки | ГОСТ 2.303-68, табл. 1 (линия 9) | `src/drawing_v2/line_types.cpp`, `sheet_metal_drawing.cpp` | С | SV | SV |
| 4-24 | Линии разнесения сборки: начертание | ГОСТ 2.303-68 | `src/drawing_v2/document/drawing_document.cpp` (вывод `explodeLines`), `src/assembly_v2/document/explode.cpp` (`kExplodeLineType`) | С | SV | SV |
| 4-25 | Упрощённое изображение подшипника | ГОСТ 2.420-69, ISO 8826-1 | `src/drawing_v2/annotations/bearings.cpp` | С | SV | SV |

### 4.3. Размеры, допуски, таблицы, швы, листовой металл

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 4-26 | Запись нулевого отклонения, размеры стрелок | ГОСТ 2.307 | `src/drawing_v2/annotations/` | С | SV | SV |
| 4-27 | Справочные размеры: пункты и формулировка ТТ | ГОСТ 2.307-2011, ISO 129-1:2018 (справочные размеры) | `src/drawing_v2/annotations/dimensions.cpp` (`makeText`), `src/drawing_v2/document/reference_dimension_item.cpp` | С | SV | SV |
| 4-28 | Расстояния размерных линий 10 и 7 мм, размещение видов | ГОСТ 2.307-2011, ГОСТ 2.305-2008 | `src/drawing_v2/annotations/dimension_layout.cpp`, `src/drawing_v2/document/drawing_document.cpp` | С | SV | SV |
| 4-29 | Знаки шероховатости, рамки допусков и баз | ГОСТ 2.309, 2.308 | `src/drawing_v2/annotations/` | С | SV | SV |
| 4-30 | Таблица отверстий: графы и запись описания | ГОСТ 2.307 | `src/drawing_v2/annotations/holes.cpp` | С | SV | SV |
| 4-31 | Развёртка: таблица гибов, линии сгиба, слои DXF | ГОСТ 2.109 | `src/modeling/features/sheet_metal/export.cpp` | С | SV | SV |
| 4-32 | Вид «Развёртка»: надпись, знак «развёрнуто», таблица и номера гибов | ГОСТ 2.109 | `src/drawing_v2/annotations/sheet_metal_drawing.cpp`, `sheet_tables.cpp` | С | SV | SV |
| 4-33 | Обозначения типов сварных соединений (в коде проверяются только буква и номер) | ГОСТ 5264-80, 14771-76 | `src/modeling/features/weldments.cpp` (`weldJointDesignation`, `weldStandardTitle`) | С | SV | SV |
| 4-34 | Знаки и обозначения швов, размеры знаков | ГОСТ 2.312-72 | `src/drawing_v2/annotations/weld_marks.cpp` | С | SV | SV |
| 4-34.1 | Фаска «c×45°» и «c×α°»: катет, угол, выноска, положение знака | ГОСТ 2.307-2011 | `src/drawing_v2/annotations/dimensions.cpp` (`Chamfer`) | С | SV | B1 проход 1 |
| 4-34.2 | Длина дуги: знак дуги (в коде «∩» перед числом, по ГОСТ — «⌒» над числом), размерная дуга и выносные линии | ГОСТ 2.307-2011, ISO 129-1:2018 | `dimensions.cpp` (`ArcLength`), `stroke_font.cpp` | С | SV | B1 проход 1 |
| 4-34.3 | Расстояние между окружностями; половинный размер; вынос стрелок и числа на полку | ГОСТ 2.307-2011 | `dimensions.cpp` (`CircleDistance`, `half`, `arrows`, `textPlacement`) | С | SV | B1 проход 1 |
| 4-34.4 | Конусность и уклон: запись «1:n», знаки ▷ ◁ ∠ и их направление | ГОСТ 2.307-2011 | `dimensions.cpp` (`Taper`, `Slope`), `stroke_font.cpp` | С | SV | B1 проход 1 |
| 4-34.5 | Ординатные размеры и таблица координат; знаки «Сфера», «□», «s», «глуб.» | ISO 129-1:2018, ГОСТ 2.307-2011 | `dimensions.cpp` (`Ordinate`, `notation`), `coordinate_table.cpp` | С | SV | B1 проход 1 |
| 4-34.6 | Общие допуски: значения таблицы и строка ТТ; упрощённое обозначение отверстий «N отв.» | ГОСТ 30893.1, 30893.2, 2.318 | `general_tolerances.cpp`, `holes.cpp` | С | SV | B1 проход 1 |
| 4-34.7 | Открыть DXF с новыми размерами (линии и текст, не `DIMENSION`) в AutoCAD, КОМПАС, nanoCAD; оценить удобство инструментов | — | `docs/drawing/ANNOTATIONS.md` | С | SV | B1 проход 1 |
| 4-34.8 | Таблица координат на виде плиты с отверстиями: номера у точек, графы «№ X Y», начало отсчёта; сравнить с оформлением таблиц по ISO 129-1 | — | `docs/drawing/ANNOTATIONS.md` | С | SV | B1 (подключение к документу) |
| 4-34.9 | Упрощённое обозначение отверстий «N отв. ⌀d» и строка «Общие допуски по ГОСТ 30893.1-m» в технических требованиях: положение выноски и полки, формулировки по ГОСТ 2.318 и ГОСТ 2.316 | — | `docs/drawing/ANNOTATIONS.md` | С | SV | B1 (подключение к документу) |

### 4.4. Резьба и зубчатые колёса

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 4-35 | Наружная и коническая резьба, формула d1 | ГОСТ 2.311-68 (наружная и коническая резьба, обозначение выноской), ГОСТ 24705-2004 | `src/drawing_v2/annotations/threads.cpp` | С | SV | SV |
| 4-36 | Изображение резьбы: пункты, зазор, разрыв дуги | ГОСТ 2.311-68, ISO 6410-1 | `src/drawing_v2/annotations/threads.cpp` | С | SV | SV |
| 4-37 | Обозначение резьбы в атрибуте | ISO 965-1, ГОСТ 8724 / ГОСТ 2.311 | `src/modeling/features/thread.cpp` (`pitchTable`) | С | SV | SV |
| 4-38 | Запись обозначения резьбы на чертеже | ГОСТ 16093 / ISO 965-1, ГОСТ 2.311 | `src/drawing_v2/annotations/threads.cpp` | С | SV | SV |
| 4-39 | Обозначение резьб G, Rc, R, K, MK и изображение конической резьбы | ГОСТ 2.311-68 | `src/drawing_v2/annotations/threads.cpp` | С | SV | SV |
| 4-40 | Резьба в аксонометрии (стандарт условного изображения не даёт) | ГОСТ 2.317-2011, ГОСТ 2.311-68 | `src/drawing_v2/annotations/threads.cpp` (`ThreadAspect::Oblique`) | С | SV | SV |
| 4-41 | Изображение зубчатого колеса, косой зуб | ГОСТ 2.402-68 | `src/drawing_v2/annotations/gears.cpp` | С | SV | SV |
| 4-42 | Зацепление на сборочном чертеже | ГОСТ 2.402-68 | `gears.cpp` (`gearMeshes`, `applyGearMesh`) | С | SV | SV |
| 4-43 | Таблица параметров зубчатого венца | ГОСТ 2.403-75 | `gears.cpp` (`gearTableRows`, `addGearTable`) | С | SV | SV |
| 4-44 | Запись степени точности; действует ли ГОСТ 1643-81 | ГОСТ 1643-81 | `examples/gearbox/gearbox_drawings.cpp` | С | SV | SV |

### 4.5. Шрифт ГОСТ 2.304

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 4-45 | Выбор свободного чертёжного шрифта типов А и Б для надписей и текста эскиза (сейчас DejaVu Sans) — решение человека | ГОСТ 2.304 | `src/modeling/sketch/text.cpp` (размеры из самого шрифта), `docs/modeling/TEXT_WRAP.md` | С | SV | SV |
| 4-46 | Шрифт типа Б: параметры и ширины букв, номера таблиц | ГОСТ 2.304-81 | `src/drawing_v2/stroke_font.cpp` (`kGlyphs`), `tests/drawing_v2/test_stroke_font.cpp` (`gostWidths`) | С | SV | SV |
| 4-47 | Начертание знаков по сетке, знаки без нормы | ГОСТ 2.304-81 | `stroke_font.cpp` | С | SV | SV |
| 4-48 | Греческий алфавит: начертание и ширины | ГОСТ 2.304-81 | `src/drawing_v2/stroke_font.cpp` (`kGlyphs`, `kAliases`) | С | SV | SV |

### 4.6. Общие проверки

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 4-49 | Оформление развёртки жгута: состав сведений на листе; основной надписи и части условных обозначений нет | ГОСТ 2.414 | docs/assembly/HARNESS.md, раздел 5 | С | SV | SV «Кабели и жгуты»; HARNESS §5 |
| 4-50 | Нормоконтроль 10 чертежей по ЕСКД без замечаний (критерий фазы 4) | ЕСКД | `examples/gearbox/`, `tests/drawing_v2/` | В | SV | V1 §3–4 |
| 4-51 | Импорт CSV: сверх RFC 4180 — автоопределение разделителя, десятичная запятая, строка заголовка | RFC 4180 | `src/modeling/features/feature_table.cpp` | Н | SV | SV |
| 4-52 | Элементы модели на чертеже (W2-5): номера пунктов и формулировки ГОСТ 2.307-2011 (размеры из модели, справочные), ГОСТ 2.318 (запись «N отв. ⌀d»), ISO 129-1 разд. 7 (ординатные размеры от базы) для автообразмеривания; достаточность размеров — нормоконтроль 5 деталей с автоматическим набором (габариты, диаметры, положения) | ГОСТ 2.307-2011; ГОСТ 2.318; ISO 129-1:2018 | docs/drawing/ANNOTATIONS.md, «Элементы модели на чертеже»; `tests/drawing_v2/test_drawing_autodim.cpp` | С | SV | W2-5 |
| 4-53 | Разрезы уровня 2 (A1a): рисунки обозначений «природный камень», «керамика», «грунт»; порог зачернения узких сечений 2 мм, определение ширины и минимальный просвет заливок 0,8 мм; смысл сдвига штриховки; вид заливок и штриховки в PDF и DXF в стороннем просмотрщике против предпросмотра | ГОСТ 2.306 (издание сверяет человек, `verified=false`) | docs/drawing/SECTIONS_LEVEL2.md, п. 6; `tests/drawing_v2/test_drawing_document_sections_level2.cpp` | С | SV | A1a |
| 4-54 | Разрезы уровня 2 (A1b): правило «ребро жёсткости и тонкая стенка в продольном разрезе не штрихуются» (пункт и формулировка), порог продольности 0,1, линия стыка нештрихуемого ребра со штрихуемой частью, умолчание включённого флажка у новых разрезов; вид PDF и DXF в стороннем просмотрщике | ГОСТ 2.305 (издание сверяет человек, `verified=false`) | docs/drawing/SECTIONS_LEVEL2.md, п. 7; `tests/drawing_v2/test_drawing_views_sections_level2.cpp`, `test_drawing_document_sections_level2.cpp` | С | SV | A1b |
| 4-55 | Разрезы уровня 2 (A1c): ломаный разрез и плоскость под углом — правило совмещения (сдвиг по общей горизонтали, полоса по биссектору излома), обозначение (штрихи у изломов, стрелки и буквы только на концах, длина штриха), сочетание с рёбрами и условностями сборок (предупреждение, обычная штриховка) | глазами по образцам ГОСТ 2.305 и ISO 128-40 | `docs/drawing/SECTIONS_LEVEL2.md`, п. 8 |
| 4-56 | Разрезы уровня 2 (A1d): вынесенное сечение (надпись «А–А», штрихи и стрелки на виде, проекционная связь или свободное место), наложенное сечение (тонкий сплошной контур, отсутствие буквы и надписи, центр габарита в точке следа, линии вида под фигурой остаются), знак «повёрнуто» и его положение у повёрнутого сечения; вид PDF и DXF в стороннем просмотрщике | ГОСТ 2.305 (издание сверяет человек, `verified=false`) |
| 4-57 | Половина вида и половина разреза (A1e): штрихпунктирная осевая линия на границе половин, штриховка только на половине разреза, отсутствие невидимых линий на обеих половинах, положение разреза (справа от вертикальной и снизу от горизонтальной оси), вылет осевой за контур; вид PDF и DXF в стороннем просмотрщике | ГОСТ 2.305 (издание сверяет человек, `verified=false`) |
| 4-58 | Местный разрез на разрезе и на аксонометрии и вырез четверти (A1f): вид границы с изломами (шаг 30 мм, высота 5, ширина 4 мм листа), положение дна местного разреза на аксонометрии (параллельно виду, площадь 100 вместо 57,735 по координатной плоскости), углы штриховки граней выреза (30° и 60° в изометрии), отсутствие надписи и стрелок у выреза; вид PDF и DXF в стороннем просмотрщике | ГОСТ 2.305, 2.303 (издание сверяет человек, `verified=false`) |
| 4-59 | Свободная геометрия листа (W2-2): отрезок, окружность, дуга и контур в PDF и на экране — толщина и штрихи по типу линии (сплошная тонкая и основная, штриховая, штрихпунктирные), дуга против часовой стрелки от начала к концу, слой `GEOMETRY` (ACI 5, синий) в DXF открытого в AutoCAD, nanoCAD и КОМПАС (слой виден, линии не оборваны, окружность и дуга остаются `CIRCLE` и `ARC`); точки, привязанные к модели, следуют за ней после смены параметра | ГОСТ 2.303 (типы и толщина линий), ISO 128-20 (издание сверяет человек, `verified=false`) |

## 5. Открытие файлов в стороннем ПО и обмен

### 5.1. Экспорт и импорт

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 5-1 | STEP AP214/AP242 детали и сборки: открыть минимум в двух сторонних CAD (имена, цвета, структура) | ISO 10303 | меню «Экспорт…»; `tests/corpus/reference_parts/` (26 деталей) | В | PL | V1 §3–4; REFERENCE_PARTS |
| 5-2 | STEP набором файлов с внешними ссылками и по состояниям отображения (PMI в наборе — отдельная опция, см. 5-17) | ISO 10303 | `tests/wasm/assembly_exchange_level2.test.mjs` | В | PL | EXCHANGE (сборка); PL, D3 |
| 5-3 | STEP для поставщика: открыть в сторонней CAD | ISO 10303 | docs/assembly/LARGE_ASSEMBLIES.md | В | PL | COMMANDS_READINESS; PL, приёмка пятой волны |
| 5-4 | STEP AP242 с PMI: размеры, допуски, базы в CAD с поддержкой PMI (для 40 мм H7, k6, h9: +25/0, +18/+2, 0/−62 мкм) | ISO 10303-242 (AP242, PMI), ISO 1101, ASME Y14.5; ISO 286 | `src/kernel/xcaf_io.cpp`, `tests/kernel/test_kernel_pmi.cpp` | В | PL | SV; EXCHANGE_LEVEL2 |
| 5-5 | IGES: открыть экспортированные файлы (режимы brep и faces) в сторонней CAD | IGES 5.3 | `writeIgesAssembly`, `tests/kernel/test_kernel_iges.cpp` | В | PL | EXCHANGE_LEVEL2; V1 §5 (STEP/IGES) |
| 5-6 | STEP и glTF зубчатых колёс (тела BREP): автоматически проверены размеры и число граней (F9), открытие в сторонних программах — см. 5-18 | ISO 10303, glTF 2.0 | генераторы D2b | В | PL | PL, приёмка седьмой волны; OIP F9 |
| 5-7 | glTF/GLB детали: единицы (метры), ось Y, цвета | glTF 2.0 | `src/kernel/mesh_formats.cpp`, `tests/kernel/test_kernel_mesh_formats.cpp`, `tests/wasm/exchange_level2.test.mjs` | С | PL | SV; EXCHANGE_LEVEL2 |
| 5-8 | glTF сборки и трубопровода: дерево, общие меши, положения | glTF 2.0 | `tests/assembly_v2/test_assembly_document_interop.cpp` | С | PL | EXCHANGE (сборка); PL, D3 |
| 5-9 | OBJ + MTL и 3MF: единицы, оси, цвета (Blender, MeshLab) | Wavefront OBJ/MTL, 3MF Core 1.x | `src/kernel/mesh_formats.cpp`, `tests/kernel/test_kernel_mesh_formats.cpp`, `tests/wasm/exchange_level2.test.mjs` | С | PL | SV; EXCHANGE_LEVEL2 |
| 5-10 | DXF чертежей в AutoCAD, nanoCAD, КОМПАС-3D: масштаб 1:1, невидимый TEXT, полилинии шрифта, восстановление LAYOUT, кириллица | DXF R2000; ГОСТ 2.301 | `examples/gearbox/`, docs/drawing/EXPORT.md | В | PL | EXPORT «Не проверено»; V1 §4 |
| 5-11 | PDF чертежей в Acrobat: масштаб 1:1, печать | ГОСТ 2.301 | docs/drawing/EXPORT.md | С | PL | EXPORT «Не проверено»; V1 §4 |
| 5-12 | Печать листа на физическом принтере в масштабе 1:1 | ГОСТ 2.301 | docs/drawing/EXPORT.md | С | PL | EXPORT «Не проверено» |
| 5-13 | DWG: открыть в сторонней программе (сторонними читателями не проверялся) | DWG | `dwg_export_e2e` | В | PL | EXPORT «Не проверено» |
| 5-14 | DXF развёртки листовой детали (прочитан только ezdxf): открыть в CAD/CAM | DXF | docs/modeling/SHEET_METAL.md | В | PL | SHEET_METAL §5–6; V1 §4 |
| 5-15 | XLSX таблицы исполнений открыть в Microsoft Excel | XLSX | docs/assembly/EXPLODE.md, «XLSX» | Н | PL | PL, приёмка четвёртой волны и C4 |
| 5-16 | Импорт STEP из сторонних систем: прямое редактирование, распознавание и перенос граней на реальных файлах заказчика | ISO 10303 | docs/modeling/DIRECT_EDIT.md | В | PL | DIRECT_EDIT; PL |
| 5-17 | STEP набором файлов с PMI (`exportStepSet` с опцией `pmi`): номиналы сохранённых измерений (расстояние, длина, радиус или диаметр, угол) в стороннем CAD с поддержкой PMI; допуски не пишутся, база и допуски формы не читаются | ISO 10303-242 (AP242, PMI) | docs/assembly/EXCHANGE.md; `tests/assembly_v2/test_assembly_document_interop.cpp` | В | PL | EXCHANGE; OIP F9 |
| 5-18 | glTF колеса и сборки с колёсами, а также STEP колеса после генератора, в стороннем просмотрщике и CAD: ось колеса, единицы, габарит по вершинам зубьев | glTF 2.0; ISO 10303 | docs/assembly/GENERATORS.md, раздел «Обмен колеса»; `tests/assembly_v2/test_generators_models.cpp` | В | PL | GENERATORS; OIP F9 |
| 5-19 | DXF с блоками, вставками (поворот, масштаб, зеркало), атрибутами `ATTRIB` без `ATTDEF` и слоями (заморожен, не печатается, толщина слоя) открыть в AutoCAD, nanoCAD, КОМПАС-3D: геометрия вставки, видимость и печать слоёв, редактирование атрибутов | DXF R2000 | docs/drawing/EXPORT.md, «Слои и блоки»; `tests/drawing_v2/test_blocks_layers.cpp` | С | PL | W2-7a |

## 6. Проверки на реальном оборудовании и в интерфейсе

### 6.1. Оборудование, браузеры, визуальная оценка

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 6-1 | Вращение большой сборки ≥ 30 кадр/с на интегрированной графике — не измерено | цель плана C3 | docs/qa/PERFORMANCE.md, 11.4 | Н | PL | PERFORMANCE; PL, C3 |
| 6-2 | Открытие 10 000 вхождений в браузере < 15 с: устойчиво не подтверждено (замер на ненагруженной машине) | цель плана C3 | docs/qa/PERFORMANCE.md, 11.4 | Н | PL | PERFORMANCE; OIP F4 |
| 6-3 | Реальная большая сборка из сторонней CAD: открытие и работа | — | docs/assembly/LARGE_ASSEMBLIES.md | С | PL | PL, приёмка пятой волны |
| 6-4 | Диалог выбора папки проекта (`webkitdirectory`) в настоящем браузере: выбор папки, разрешение ссылок между файлами; сквозного теста этого поля нет | — | `src/ui/assembly/ProjectPanel.tsx` | С | PL | EXCHANGE §ограничения браузера; код |
| 6-5 | Приёмка в Firefox, Safari, Windows, macOS (сквозные тесты только Chromium под Linux) | — | docs/USER_GUIDE/13_LIMITATIONS.md | С | PL | V1 §4 |
| 6-6 | Полосы «зебра» на реальном видеоадаптере | — | docs/modeling/ANALYSIS_LEVEL2.md | Н | PL | ANALYSIS_LEVEL2; PL, B6 |
| 6-7 | Видео движения (WebM, MP4) в браузерах: качество, плавность воспроизведения и анимаций | — | docs/assembly/MOTION.md | Н | PL | MOTION; PL, C2 |
| 6-8 | Звуковой сигнал и ощущение от толкания при перетаскивании со столкновениями; цилиндрический контакт с нулевым зазором | — | docs/assembly/SOLVER.md, COLLISION.md | Н | PL | PL, C1 |
| 6-9 | Вид на экране: графики движения, цвета окраски, прозрачные «призраки» и скелет, стили «каркас» и «скрытые линии» | — | docs/ui/ASSEMBLY_UI.md | Н | PL | PL, волны 1–5; V1 §3 |
| 6-10 | Вид моделей и панелей: трубопроводы, колёса, генераторы, пружины, обработанные тела, «Проект», «Скелет и компоновка», чертёж сборки с обработкой | — | docs/ui/ASSEMBLY_UI.md | Н | PL | PL, приёмки пятой–седьмой волн |
| 6-11 | Форма срединной поверхности на углах и заплаты G1/G2 на криволинейных гранях (визуальная оценка) | — | docs/modeling/SURFACES.md, LOFT_BOUNDARY.md | С | PL | PL, приёмки волн детали |
| 6-12 | Удобство мышью: выбор граней, выбор ближайшей из одноимённых ссылок, предпросмотр автосопряжений, Alt-перетаскивание, дерево и мультивыбор, правка подсборки в соседней вкладке | — | docs/ui/ASSEMBLY_UI.md | Н | PL | PL, A1b, A4b; V1 §3 |
| 6-13 | Папка проекта через `showDirectoryPicker` (File System Access API) в Chrome и Edge: «Открыть папку проекта», «Записать в папку» (только изменённые файлы, запрос `readwrite`), подтверждение удаления старых файлов; в Firefox и Safari кнопок нет; сквозной тест использует поддельный выбор папки | — | `src/ui/assembly/projectFolder.ts`; docs/assembly/EXCHANGE.md | С | PL | EXCHANGE; OIP F9 |
| 6-14 | Эргономика графического редактора эскиза на странице сборки (компоновка и контур выреза, кнопки «Нарисовать компоновку», «Править», «Эскиз…») и перетаскивания блоков на холсте компоновки: отклик, ветвь решения при перетаскивании, различимость конфликта и избыточности (в режиме компоновки метки скрыты); сквозные тесты проверяют только числа | — | `src/ui/assembly/SketchHost.tsx`, `LayoutCanvas.tsx`; docs/assembly/SKELETON.md, раздел 9 | Н | PL | PL, F3 |
| 6-15 | Время загрузки второго модуля WASM (моделирование) при первом открытии редактора эскиза на странице сборки на обычном канале и слабом компьютере; на странице, где редактор не открывали, модуль не грузится | — | `src/ui/assembly/SketchHost.tsx`, `web/assembly/webpack.config.js`; docs/ui/SKETCH_EDITOR.md | Н | PL | PL, F3 |
| 6-16 | Эргономика команд правки эскиза в ленте (смещение, зеркало, линейный и круговой массив, «Вспомогательная»): расположение и значки группы «Копирование и смещение», понятность режима с блоком параметров слева, порядок «кривые → параметры → Выполнить», направление смещения при автоматическом порядке цепочки, поведение в Firefox/Safari и на сенсорном экране; сверка с Offset/Mirror/Pattern Entities SolidWorks на реальных эскизах (площади, поведение размеров) | — | `src/ui/modeling/sketch/sketchRibbon.ts`, `SketchEditor.tsx`; docs/modeling/SKETCH_RIBBON_COMMANDS.md | Н | PL | E1 |
| 6-17 | Фигуры ленты эскиза: паз (4 способа), параллелограмм, прямоугольник по 3 точкам (от угла и от центра), осевая линия, динамическое зеркало — вид кнопок и значков в группе «Рисование» (26 кнопок) и «Копирование и смещение», понятность подсказок по щелчкам, поле ширины паза; сверка способов паза и поведения динамического зеркала с Slot / Parallelogram / 3 Point Rectangle / Dynamic Mirror Entities SolidWorks на реальных эскизах (площади, поведение размеров) | — | `src/ui/modeling/sketch/drawTools.ts`, `SketchEditor.tsx`; docs/modeling/SKETCH_DRAW_SHAPES.md | Н | PL | E2 |
| 6-18 | Преобразования эскиза в ленте (переместить, копировать, повернуть, масштабировать): вид кнопок и значков группы «Преобразования», понятность блока параметров (вектор числами или двумя точками, центр, угол, коэффициент, число копий), сообщение о снятых связях; сверка с SolidWorks правил «Сохранить взаимосвязи» (поворот вне осей снимает горизонталь/вертикаль, размеры длины умножаются на коэффициент, копии свободны) и вытягивания смежных кривых; щелчок по полю эскиза для выбора центра и вектора не реализован | — | `src/ui/modeling/sketch/sketchTransform.ts`, `SketchEditor.tsx`; docs/modeling/SKETCH_TRANSFORM.md | Н | PL | E3 |
| 6-19 | Разделить и растянуть объекты эскиза (E4.1, E4.2): вид кнопок и значков «Разделить» и «Растянуть», рамки выбора и привязки точки деления, понятность сообщений об отказе; сверка с SolidWorks правил деления (отрезок — `collinear` без клонирования прочих связей, дуга — общий центр, окружность — две дуги) и растяжения (размеры между сдвинутой и несдвинутой точкой, отказ при нарушении связи, дуга с частью точек отклоняется); вектор растяжения щелчком по полю не реализован | — | `src/ui/modeling/sketch/SketchEditor.tsx`, `sketchEditCommands.ts`; docs/modeling/SKETCH_EDIT_TOOLS.md | Н | PL | E4 |
| 6-20 | Слияние точек и команды взаимосвязей эскиза (E4.3): вид группы «Взаимосвязи» и значков `sketch-relation-list`, `sketch-relation-merge`, удобство панели предложений и списка; сверка с SolidWorks: наше слияние — `coincident` с переездом второй точки в первую (у закреплённой второй точки переезжает первая), а в SolidWorks семантика не подтверждена; состав списка взаимосвязей выбора (связи, все точки которых принадлежат выбранным кривым) | — | `src/ui/modeling/sketch/SketchEditor.tsx`, `sketchModel.ts` (`constraintsOfSelection`), `sketchRibbon.ts`; docs/modeling/SKETCH_EDIT_TOOLS.md | Н | PL | E4 |
| 6-21 | Проверка эскиза для элемента (E4.4): вид кнопки «Проверка эскиза» и панели, понятность текстов проблем и подсветки по «Показать» (сообщение называет место, вид на поле не смещается); сверка с SolidWorks состава проверок: наши правила взяты из ядра (тонкостенное — замкнутый контур; вращение — ось-отрезок и одна сторона; траектория — строгая цепочка; сечение — одна область), параметр узла эскиза «контур» не учитывается | — | `src/ui/modeling/sketch/sketchCheck.ts`, `SketchEditor.tsx`; docs/modeling/SKETCH_EDIT_TOOLS.md | Н | PL | E4 |
| 6-22 | Исправление эскиза (E4.5): вид кнопки «Исправление эскиза» и панели (флажки, допуск зазора, список неисправленного), понятность счётчиков и сообщений; сверка с SolidWorks: наш состав действий (нулевые кривые, точные дубликаты, замыкание зазоров в допуске по размеру эскиза, не более 0,1 мм по умолчанию) и выбор подвижного конца (конец с меньшим числом ограничений) — в таблице сравнения источник «не найден» | — | `src/modeling/sketch/sketch_tools.cpp` (`repairSketch`), `SketchWholePanels.tsx`; docs/modeling/SKETCH_EDIT_TOOLS.md | Н | PL | E4 |
| 6-23 | Изменить эскиз (E4.6): вид кнопки «Изменить эскиз» и панели (порядок полей, центр), понятность отказа с перечнем кривых; сверка с SolidWorks: наш порядок действий (масштаб, поворот, перенос), набор параметров диалога и поведение со связями — в таблице сравнения состав диалога не сверен | — | `src/ui/modeling/sketch/sketchWhole.ts`, `SketchWholePanels.tsx`; docs/modeling/SKETCH_EDIT_TOOLS.md | Н | PL | E4 |
| 6-24 | Кривая по уравнению (E5a, E5b): вид кнопки `tool-equation-curve` в группе «Рисование», значка `sketch-equation` и панели (виды уравнения, примеры полей, сообщение с числом отрезков); сверка с SolidWorks: состав параметров (диапазон, допуск, замыкание), единицы угла (мы — градусы), поведение замыкания (общая точка или отрезок), сообщение о неизменяемом уравнении; понятность текстов отказов; E5b: флажок `sketch-equation-link` и сообщение о связи с переменными (понятно ли, что число отрезков и допуск после смены переменной не пересчитываются), сверка поведения с SolidWorks (там уравнение хранится и кривая пересчитывается целиком) | — | `src/ui/modeling/sketch/SketchEquationPanel.tsx`, `sketchEquation.ts`; docs/modeling/SKETCH_EQUATION_CURVE.md | Н | PL | E5 |

## 7. Эталоны и примеры расчёта

### 7.1. Независимая проверка расчётов

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 7-1 | Воспроизвести примеры расчёта размерной цепи из стандарта (чисел стандарта в проекте нет) | ГОСТ 16320-80 | `tests/assembly_v2/`, `test_tolerance_chains` | В | PL | TOLERANCE_CHAINS §10; SV |
| 7-2 | Сверить расчёты генераторов с примерами из стандартов и методики | ГОСТ 1284.3, 13568, 13764, 16532, 21354, 19624, 19650; VDI 2230 | `tests/assembly_v2/test_generators_calc.cpp` | В | PL | GENERATORS §6 |
| 7-3 | Длина общей нормали: эталоны W = 7,6604 и 40,0584 сверить со справочником | ГОСТ 16532-70, справочник | `src/drawing_v2/annotations/gears.cpp` | С | PL | SV |
| 7-4 | Профиль кулачка на реальных деталях и формула кардана по справочнику | справочник (не назван) | docs/assembly/SOLVER.md | С | PL | PL, A2; V1 §3 |
| 7-5 | Масса, объём и зазоры эталонных деталей и сборок против сторонней CAD (допуск 0,1 %) | — | `tests/corpus/reference_parts/manifest.json` | В | PL | REFERENCE_PARTS; V1 §4 |

## 8. Лицензии, производство, инфраструктура

### 8.1. Решения и внешние проверки

| № | Что проверить | Источник | Где в проекте | Приоритет | Отметка | Основание |
|---|---|---|---|---|---|---|
| 8-1 | Лицензия OpenSubdiv (текст LICENSE выбранной ревизии, патентный пункт) — условие старта пакета F | Modified Apache 2.0 (по памяти) | docs/modeling/FREEFORM_DECISION.md | Н | PL | FREEFORM_DECISION |
| 8-2 | Лицензия Open3D (по памяти MIT; код не переносился) | MIT (по памяти) | `THIRD_PARTY_NOTICES.md` | Н | PL | MESH_TO_BREP; THIRD_PARTY_NOTICES |
| 8-3 | Изготовить хотя бы одну деталь и один узел по чертежам без перерисовки | критерий v1.0 | `examples/gearbox/` | В | PL | V1 §4 |
| 8-4 | Закрытая бета с 3–5 КБ, сценарий «изделие → чертежи → производство» | критерий фазы 5 | docs/ROADMAP_GENERAL_CAD.md | С | PL | V1 §4 |
| 8-5 | Запуск CI на GitHub Actions (первый прогон, кэш OCCT) | критерий фазы 0 | docs/qa/QA.md, «Только в CI» | Н | PL | V1 §4 |
| 8-6 | Сверить список команд SolidWorks в `docs/SOLIDWORKS_COMPARISON.md` с актуальной установленной версией SolidWorks: названия и состав вкладок, русская локализация, строки «источник не найден» (страницы справки читались через извлечения поиска, не напрямую), спорные соответствия «Частично» | официальная справка SolidWorks и сама программа | `docs/SOLIDWORKS_COMPARISON.md` | Н | PL | SOLIDWORKS_COMPARISON |

## Что не отнесено однозначно

- `data/bending_profiles.json` (профили гибки с названиями производителей): полей сверки и пометок
  о проверке человеком в нём нет, `STANDARD_DATA.md` (раздел 1) относит его вне этапа F5a. В перечень
  не включён; нужно решение, используются ли эти данные и требуют ли сверки
  (`src/bendcore/profile_manager.cpp`, `src/ui/NewTubeDialog.tsx` читают профили гибки). Старый
  `data/materials.json` удалён в F5b как не читаемый кодом.
- Место отметки «сверено» для таблиц стандартов и марок материалов после части 2 этапа F5a — только
  поля `verified`, `verifiedBy`, `verifiedAt`, `clause` в `data/standards/*.json` и `data/materials/*.json`
  (`STANDARD_DATA.md`, `FASTENERS.md`, раздел 1).
- Выбор папки через File System Access API реализован (этап F9, `projectFolder.ts`); настоящий диалог
  в Chrome и Edge проверяется человеком (пункт 6-13), поле `webkitdirectory` — пункт 6-4.
- Формулировки «проверка человеком» из записей `PROJECT_LOG.md` о внешнем виде объединены в
  несколько общих пунктов раздела 6.
- Пункты о пересечении разделов (строка SV одновременно о таблице из `data/standards` и о расчёте)
  учтены один раз; замечания SV по таблицам из `data/standards` включены в строки раздела 1.
