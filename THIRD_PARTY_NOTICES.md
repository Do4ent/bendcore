# Сторонние компоненты, лицензии которых требуют упоминания

Код bendcore — MIT (`LICENSE`). Правило допустимых лицензий и порядок заимствования —
`docs/modeling/PART_LEVEL2_PLAN.md`, «Правило лицензий». Здесь перечислены компоненты, чьи
исходные тексты лежат в репозитории или входят в сборку; их лицензии лежат рядом с исходными
текстами.

| Компонент | Лицензия | Где | Для чего |
|---|---|---|---|
| RapidJSON (Tencent, коммит `297637bc0a0f00dc504dbc1a47ebdaa577f8ae19`; заголовки `msinttypes` в составе — BSD-3) | MIT | `third_party/rapidjson/` (заголовки, `LICENSE.txt`) | запись glTF тулкитом OCCT `TKDEGLTF` (`RWGltf_CafWriter`); в код bendcore не включается, нужен только при сборке OCCT (`third_party/build_occt.sh`, `build_occt_wasm.sh`, `build_occt_extra.sh`) |
| Open CASCADE Technology 8.0.1 | LGPL-2.1 с исключением OCCT | `third_party/occt-8.0.1/` (исходные тексты, не в git), статические библиотеки `third_party/occt-install*` | геометрическое ядро; статическая линковка, исходные тексты и сценарии сборки приложены (`docs/kernel/OCCT_BUILD.md`) |
| PlaneGCS (FreeCAD) | LGPL-2.1 | `third_party/planegcs/` (`NOTICE.md`, `LICENSE-LGPL-2.1.txt`) | решатель ограничений эскиза |
| nlohmann/json | MIT | `third_party/nlohmann/` | JSON в ядре |
| build123d (gumyr/build123d) | Apache-2.0 | исходный текст не перенесён: образец алгоритма в комментариях `src/modeling/features/curves.cpp` (винтовая линия на поверхности, `Edge.make_helix`) и `src/modeling/features/modeled_thread.cpp` (винтовое движение сечения, `thread.py`) | образец приёмов построения винтовой линии и резьбы; код bendcore написан заново на OCCT |
| DejaVu Sans (Bitstream Vera + общественное достояние) | свободная лицензия Bitstream Vera/DejaVu (распространение разрешено, переименование изменённых версий) | в репозиторий не добавлен: `cmake/wasm_modeling.cmake` и `cmake/wasm_drawing.cmake` копируют `DejaVuSans.ttf` и `DejaVuSans-LICENSE.txt` из системы рядом с модулем | шрифт контуров текста эскиза (`docs/modeling/TEXT_WRAP.md`) и надписей чертежа |
| Open3D (isl-org/Open3D) | по памяти MIT; лицензия в этой среде не сверена с источником (нет доступа к сети) — требует человека | исходный текст не перенесён: образец идеи сегментации в `src/modeling/features/mesh_segment.cpp` (последовательный RANSAC по Schnabel, Wahl, Klein, 2007); код bendcore написан заново | сегментация сетки на плоскости, цилиндры, сферы, конусы (`docs/modeling/MESH_TO_BREP.md`); GPL-библиотеки (libigl, CGAL) не используются |

Код из Apache-2.0 проектов в bendcore не перенесён (build123d использован как образец алгоритма, строка таблицы
выше); при первом переносе источник указывается здесь и в комментарии файла.
