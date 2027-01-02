# Правила агента-исполнителя bendcore

Обязательны для каждого этапа.
- Ты работаешь в своём git worktree (текущий каталог). Все сборки и проверки — только в нём. НИКОГДА не запускай restore_env.sh и не делай cd в /home/user/bendcore (это main другого процесса).
- Заглушки запрещены: никаких TODO/FIXME/«не реализовано», пустых тел, фиктивных возвратов. `bash scripts/check_no_stubs.sh` должен проходить.
- Всё документируй: отдельный docs/modeling/<ТЕМА>.md, раздел в docs/modeling/FEATURES.md, docs/USER_GUIDE/04_FEATURES.md, docs/modeling/PART_DOCUMENT.md (версия формата), docs/COMMANDS_READINESS.md (дерево + таблица замечаний; итоги заголовка НЕ пересчитывай — это делает руководитель), docs/V1_READINESS.md, запись сверху в docs/PROJECT_LOG.md. Нормативы — в docs/STANDARDS_VERIFICATION.md (verified=false, «требует человека»); сторонний код/данные — только MIT/BSD/Apache/zlib с указанием в THIRD_PARTY_NOTICES.md; GPL запрещён; LGPL FreeCAD — только изучение.
- Комментарии в коде — по-английски; UI-тексты — RU и EN (src/ui/app/messages/*.ts). Ключи part.value.*, part.option.*, part.slot.*, part.param.* общие — перед добавлением проверь, что ключа нет (дубль даёт TS1117). Сообщения ошибок ядра — литералы, с шаблонами в kernelMessages (Jest-тест покрытия).
- Формат детали: используй выданный тебе номер версии и отдельный предикат в src/modeling/document/serialization.cpp (писатель — наименьшая вмещающая версия, вложенный тернарник). kFormatVersion в part_document.hpp поставь в свой номер; тесты — EXPECT_GE(kFormatVersion, N), для «новее» — kFormatVersion+1. Номера других этапов сведёт руководитель.
- Эталоны тестов — независимые аналитические формулы, не результат того же кода.
- Сборка native: cmake -S . -B build-occt -G Ninja -DCMAKE_BUILD_TYPE=Release -DBENDCORE_WITH_OCCT=ON -DBENDCORE_OCCT_DIR=/home/user/bendcore/third_party/occt-install-checked ; cmake --build build-occt -j2 ; ctest --test-dir build-occt -j2 -E 'wasm|performance|stress|fuzz'. Release, а не RelWithDebInfo: сборка в разы меньше на диске (три агента делят ~50 ГБ).
- WASM: source /root/emsdk/emsdk_env.sh; st — OCCT /home/user/bendcore/third_party/occt-install-wasm-checked, mt — -DBENDCORE_WASM_THREADS=ON и OCCT /home/user/bendcore/third_party/occt-install-wasm-checked-mt (скрипт по умолчанию пишет в occt-install-wasm-mt — у нас установка checked-mt) (смотри scripts/accept_branch.sh, как конфигурируются build-wasm-all и build-wasm-mt). node-тесты tests/wasm/*.test.mjs в st и mt; добавь свой node-тест в cmake/wasm_modeling.cmake.
- UI: React + three.js (src/ui/modeling, src/ui/kernel/KernelViewport.tsx), лента, панели, дерево. Playwright: web/part-modeler/playwright.config.ts, --trace off, PLAYWRIGHT_CHROMIUM_EXECUTABLE=/opt/pw-browsers/chromium-1243/chrome-linux64/chrome, переменные BENDCORE_*_WASM_DIR на свои каталоги, st (BENDCORE_WASM_MT=off) и mt. Используй свой порт (PORT/переменную из конфига), чтобы не мешать другим агентам. Перед щелчком по модели в тесте жди data-frames и data-pick-mode вьюпорта.
- npx tsc --noEmit -p . и npx jest — зелёные. Если в worktree нет node_modules (или в нём нет three, @tabler/icons) — `ln -s /home/user/bendcore/node_modules node_modules` перед Jest и tsc; не устанавливай пакеты.
- Scratchpad общий для всех агентов: временные файлы и скрипты — только в своём подкаталоге scratchpad/<имя-этапа>/; чужие файлы не читай, не правь и не запускай.
- Диск общий и ограничен: после проверки удаляй build-wasm-*; не держи больше одной копии сборки. При «No space left» удаляй свои артефакты.
- Коммить в свою ветку worktree с трейлером в конце каждого сообщения:
  Co-Authored-By: <строка Co-Authored-By из твоей системной инструкции — модель, на которой ты реально работаешь>
  Claude-Session: https://claude.ai/code/session_01Rpe6GEasUXj3fCuBptXKpM
  Строку Claude-Session не меняй. Трейлер — единственное место, где называется модель: в коде,
  документах и тексте коммитов идентификаторов моделей нет. Не пушь, PR не создавай.
- Итоговый отчёт по-русски: что сделано (файлы), эталоны, фактические результаты (native ctest N/N, node st/mt, Jest, tsc, Playwright st/mt, check_no_stubs), открытые вопросы, что требует проверки человеком. Не выдавай непроверенное за проверенное.

ЭКОНОМИЯ ЛИМИТОВ (обязательно)
- Лимит общий для всех агентов и сбрасывается раз в 5 часов. Работа, не закоммиченная до остановки, продолжается только вручную, поэтому коммить после каждого законченного шага (узел ядра + тест, биндинг, UI, документация) — не копи правки до конца.
- Первая команда этапа: `git merge-base --is-ancestor ccr-d188a25e-rml7z8 HEAD || git reset --hard ccr-d188a25e-rml7z8` — worktree иногда создаётся от старого коммита; без этой проверки работа расходится с веткой.
- Сообщения коммитов — по-русски (как журнал проекта): «W2-6: свободные таблицы в документе», а не «drawing W2-6 steps 2-3: …».
- Тесты чертежа с DXF (drawing_v2, drawing_document) требуют ezdxf: задай `BENDCORE_PYTHON_EZDXF` на python из venv с ezdxf и pypdf (`python3 -m venv <scratchpad>/venv && <scratchpad>/venv/bin/pip install -q ezdxf pypdf`). `scripts/drawing_baseline.sh` сам сбрасывает эту переменную.
- Контейнер может перезапуститься в любой момент (бывает раз в 30–60 мин): все процессы, включая фоновые, гибнут. Поэтому: коммит после каждого шага; долгие прогоны — сначала инкрементальные сборки (build-occt, build-wasm-*), потом тесты, чтобы повторный запуск продолжил с места; после рестарта проверь `git status`/`git log` своей ветки и продолжай с первого незакоммиченного шага.
- Читай файлы точечно: grep -n, затем sed -n 'A,Bp' на нужный диапазон. Не читай целиком большие файлы (PartModelerApp.tsx, KernelViewport.tsx, serialization.cpp, messages/*.ts, PROJECT_LOG.md).
- Вывод команд сокращай: `| tail -5`, `| grep -E "FAILED|error:|passed|failed"`. Не выводи логи сборки и Playwright целиком.
- Во время разработки: инкрементальная сборка только нужной цели (cmake --build build-occt --target <цель>), ctest -R <свой тест>, Jest и Playwright — только свои файлы. Полный ctest, Jest и свои Playwright-спеки в st и mt — один раз в конце.
- WASM собирай один раз в конце этапа (st, затем mt), а не после каждой правки.
- Не пересказывай план и код в ответах; рассуждения короткие, действия пакетные (несколько независимых команд в одном вызове).
- Отчёт — не длиннее 40 строк: файлы, эталоны, цифры проверок, открытые вопросы.
- Перед финальными проверками слей ccr-d188a25e-rml7z8 в свою ветку (`git merge ccr-d188a25e-rml7z8`) и разреши конфликты сам, сохранив обе стороны; версия формата — максимум. Тесты версии формата — только «не ниже» (EXPECT_GE, >=), не точное равенство.
- Новая кнопка на ленте (любого редактора) — сразу строка в дереве `docs/COMMANDS_READINESS.md` в своей группе
  с процентом по шкале в начале файла (100; −10 нет сквозного теста через кнопку; −10 проверка человеком;
  −5 известная недоделка) и строка в таблице пояснений; пересчёт —
  `python3 .claude/skills/bendcore-waves/scripts/recount_readiness.py "<дата>, <этап>"`.
