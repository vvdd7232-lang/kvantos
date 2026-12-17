# Windows-подобный API для KvantOS — адаптация схем Windows XP

*Статус: план. Работа ведётся по волнам, каждая закрывается кодом и тестами
(правила ROADMAP: без обещаний, без автоматической публикации).*

В KvantOS нет своего API в стиле Windows: приложение получает таблицу
`kv_api_t` с immediate-mode рисованием (`on_draw`/`on_click`) и само
содержит состояние интерфейса. Ниже — три классические схемы архитектуры
Windows XP, адаптированные под слои KvantOS, и план построения похожего
API. Схемы лежат в `docs/diagrams/`.

---

## Схема 1. Путь вызова: от щелчка до ядра

Windows XP: `kernel32!CreateFile` → `ntdll!NtCreateFile` → Syscall →
SSDT → `nt!NtCreateFile` → NTOSKRNL.exe.

KvantOS ([win32-analog-1-callpath.svg](diagrams/win32-analog-1-callpath.svg)):

```
   User space                                   User space
┌──────────────────────────────────────┐   ┌──────────────────────────┐
│ Двойной щелчок по файлу              │   │ kapp_guard / serial-лог  │
│        ↓                            │◄─►│ (аналог EDR-анализатора) │
│ readme.txt                           │   └──────────────────────────┘
│        ↓                            │
│ kvui!kv_file_read()                 │   ← аналог kernel32!CreateFile
│        ↓                            │
│ kapp.c: api_table → vfs_open()      │   ← аналог ntdll!NtCreateFile
└────────────────┬────────────────────┘
   Kernel space  │  Syscall: int 0x80 (ring3) / call (ring0)
                 ↓
┌──────────────────────────────────────┐
│ Таблица вызовов (аналог SSDT)        │   isr128 → ks_dispatch,
│                                     │   kapp-сервисы
└────────────────┬────────────────────┘
                 ↓
      vfs_open() / kvfs_read()        ← аналог nt!NtCreateFile
                 ↓
      Ядро KvantOS (аналог NTOSKRNL)
```

**Ключевое отличие:** у Windows два тонких слоя (kernel32 и ntdll) до
syscall. У KvantOS сегодня один слой — `kv_api_t` в ядре; syscall-гейт
(`int 0x80`, `kernel/idt.c:120`) уже есть, но используется в основном
изолированными приложениями ring3 (ABI4). План делает эти слои явными.

## Схема 2. Стек приложений: DLL и серверы

Windows XP: GUI/Console/Native App → User32/Gdi32 и Kernel32 →
Win32u/NtDll → граница режимов → Win32k.sys и ntoskrnl.

KvantOS ([win32-analog-2-layers.svg](diagrams/win32-analog-2-layers.svg)):

| Windows XP | KvantOS сейчас | KvantOS по плану |
|---|---|---|
| GUI App | `.kapp` с `kv_app_t` (on_draw…) | то же + слой kvui |
| Console App | команды kvsh | kvsh + kvcrt-функции |
| Native App | ring3 ABI4 (boxes/pixels) | то же, через ks-заглушки |
| **User32/Gdi32.dll** | **нет** (приложение рисует само) | **kvui** — окна, сообщения, контролы |
| **Kernel32/Advapi32.dll** | частично: файлы/время/строки в `kv_api_t` | **kvcrt** — обёртки над kv_api_t |
| Win32u.dll | `kv_api_t` (таблица в ядре) | kv_api_t + syscall-стабы |
| NtDll.dll | ks-заглушки `int 0x80` (ring3) | расширенные ks-заглушки |
| Win32k.sys | `kernel/gui.c` (композитор, hit-test) | gui.c + поддержка сообщений окон |
| ntoskrnl Executive | VFS, sched, PMM, драйверы | без изменений на первых волнах |

## Схема 3. Полный стек

Windows XP: подсистемы/процессы → NTDLL.DLL → System Service Dispatcher →
вызываемые из ядра интерфейсы (I/O Mgr, Virtual Memory, Process & Threads,
Object Mgr…) → Kernel → HAL → железо.

KvantOS ([win32-analog-3-stack.svg](diagrams/win32-analog-3-stack.svg)):

| Слой Windows XP | Аналог в KvantOS |
|---|---|
| Системные процессы/сервисы | kvsh, panel, filemgr, settings, procfs, WAL |
| Приложения | 11 GUI-приложений, Workshop, ring3 ABI4 |
| Подсистемы окружения | i18n EN/RU, C-мастерская (mcc), USB-импорт |
| NTDLL.DLL | `kv_api_t` + ks-заглушки `int 0x80` |
| System Service Dispatcher | `isr128` → `ks_dispatch` / `kapp_dispatch` |
| I/O Mgr + File Systems | `vfs.c`, `kvfs`, `fat`, `ntfs`, `ramfs`, `procfs` |
| USER/GDI + Graphics drivers | `gui.c`, `fb.c`, dirty rectangles, VBE/Bochs/SVGA |
| Process & Threads | `sched.c`, irq-guard, kapp guard, `ku_space` |
| Virtual Memory | `pmm.c`, `paging.c`, `heap.c`, кольцо CPL3 |
| Object Mgr (частично) | `charset`, `i18n`, `textedit`, `rtc`/`timer` |
| Kernel | GDT, IDT, PIC, PIT, syscall gate, panic |
| HAL | порты I/O, MMIO, DMA-пути (без отдельного файла) |
| Hardware | x86: BIOS/i386 + UEFI/x86-64 |

---

## План: строим «свою Windows API» по тихоньку

Принципы (из ROADMAP): BIOS/i386 и UEFI/x86-64 на каждом шаге; новая
возможность = host-тесты и/или QEMU-проверка; успех в QEMU не выдаём за
проверку железа; релиз — отдельное действие после проверок.

### Волна 0 — каркас API ✅ сделано

Реализация по факту (план ниже уточнён под то, что сделано):

- Заголовок `include/kvui.h` — пользовательский API в стиле Win32
  поверх существующего `kv_api_t`; ядро почти не трогаем:
  - `kvui_init(api, wndproc, title, w, h)` возвращает готовый
    `kv_app_t*` (окно по-прежнему описывается им — отдельных
    `kvui_create_window/show/destroy` не понадобилось: у нас одно
    окно на приложение, это и есть `kv_app_t`);
  - типичные контролы с состоянием внутри слоя: `kvui_button`,
    `kvui_label`, `kvui_edit`, `kvui_checkbox` (+ `kvui_enable`,
    `kvui_set_focus`, геттеры/сеттеры текста и флажка);
  - событийная модель — оконная процедура `kvui_wndproc_t`
    получает сообщения `KVUI_MSG_*` (CREATE, PAINT, KEYDOWN,
    COMMAND, LBUTTONDOWN, CLOSE, TIMER — аналоги WM_*), а не
    очередь `kvui_get_message()`: callbacks ядра и есть цикл.
- Реализация — один файл `sdk/kvui.c` (статическая библиотека не
  понадобилась), линкуется в `.kapp` через правило `KVUI_APPS`
  в `sdk/Makefile`.
- Демо `sdk/apps/kvuidemo.c`: кнопка-счётчик, поле ввода + кнопка
  «Say» (Enter → `KVUI_EN_ENTER`), флажок UPPER CASE, вывод кода
  последней клавиши, статусная строка.
- Фикс бага клавиш: `kapp_key()` применяет `KV_KEY_FROM_RAW()`
  (kvapp.h) — keymap `0x81..0x9F` → ABI `0x100..0x11E`; добавлены
  `KV_KEY_HOME/END/PGUP/PGDN/DEL/INS`, `KV_KEY_F1..F10`.
- Тесты: `tests/kvui` — host-тест сообщений, hit-test, редактирования
  с UTF-8, циклического фокуса и трансляции ключей против реального
  `keymap.h` (ASan/UBSan); строка в CI после tests/gui.
- Счётчики boot-тестов 11 → 12 приложений (`gui-smoke.py`,
  `check-images.py`).

Что осталось от исходного плана и не понадобилось: отдельные
`kvui_create_window/show/destroy`, очередь `kvui_translate()`/
`kvui_get_message()`, каталог `sdk/kvui/*.c` — см. выше.

### Волна 1 — расширение kv_api_t (ABI 4) ✅ сделано

Реализация по факту (план ниже уточнён под то, что сделано):

- `include/kvapp.h`: `KV_API_VERSION` 3 → 4, константы `KV_CURSOR_ARROW`
  (0) / `KV_CURSOR_WAIT` (1) и четыре новых поля **в конце** `kv_api_t`
  после `delta_ms` — раскладка ABI 2/3 не сдвинулась:
  - `inset()` — границы клиентской области (паттерн `AdjustWindowRectEx`);
  - `invalidate(x,y,w,h)` — запрос перерисовки области (dirty-rect из
    приложения, обрезается по клиенту);
  - `set_title()` — смена заголовка во время работы (подпись, панель
    задач, строка статуса);
  - `set_cursor()` — `KV_CURSOR_ARROW`/`KV_CURSOR_WAIT`, неизвестные
    значения откатываются к стрелке.
- Ядро `kernel/kapp.c`: `check_header` принимает диапазон ABI 2..4;
  **важный фикс роутинга**: изолированные образы определяются теперь по
  `header_size == 96` (и `version == 2`), а не по `api_version == 4` —
  иначе легитимный ABI-4 образ ушёл бы в изолированный загрузчик;
  гейты при загрузке: `delta_ms` — с ABI 3, четыре новых поля — с ABI 4
  (для старых приложений остаются `NULL`); `kapp_unload()` возвращает
  курсор к стрелке.
- Оболочка `kernel/gui.c`: `gui_client_borders()`, `gui_damage()`,
  `gui_set_app_title()`, `gui_set_cursor()`; `draw_cursor()` рисует
  битмап стрелки (17 строк) или песочных часов (12 строк) по текущей
  форме.
- Сборка: `sdk/mkkapp.py` — `API_VERSION = 4`; обычный target
  `kernel/mcc.c` пишет `api_version = 4` (изолированный формат не
  тронут — его `4` это маркер формата, а `kv_api_t` изолированного
  рантайма остаётся ABI 3 с `NULL`-хвостом).
- Демо `sdk/apps/kvuidemo.c`: `set_title` со счётчиком кликов и
  `invalidate` по кнопке, `set_cursor(WAIT)` на «Say» с возвратом к
  стрелке по таймеру — всё под проверкой указателя (совместимо с
  ABI-2/3 таблицами).
- Тесты: `tests/kvui` — статические проверки приложения полей
  (`delta_ms < inset < invalidate < set_title < set_cursor`,
  `KV_API_VERSION == 4`); `tests/mcc` — заголовок обычного образа
  проверяется на `abi == 4`; `tests/mcc isolated` — изолированный
  заголовок (`2,96,4`) не менялся.
- Документация: `APPS.md`/`APPS.ru.md` — версия ABI 4, диапазон
  принятия и раздел «Window and cursor (ABI 4)» / «Окно и курсор
  (ABI 4)»; README — счётчики таблицы 37 указателей (33 в ABI 3).
- Осталось (M7): решение по shared surface 420×300 — либо
  resize-handshake, либо честное «поверхность растягивается» —
  отдельный milestone.

### Волна 2 — сообщения от ядра (оконный сервер) ✅ сделано

Реализация по факту (план ниже уточнён под то, что сделано):

- **Очередь сообщений (очередь)** — `include/kmsg.h` + `kernel/kmsg.c`:
  фиксированное кольцо на 32 `kv_msg_t` с явным счётчиком заполнения
  (голое «head == tail» не различает пусто/полно — поймано host-тестом),
  FIFO, отказ при переполнении, сброс при выгрузке приложения.
- **`kv_app_t.on_msg`** — в конце структуры (раскладка ABI 2/3 не
  сдвинулась): когда указатель задан, ядро доставляет каждое событие
  как `kv_msg_t` (`KV_MSG_OPEN/PAINT/TICK/KEYDOWN/MOUSEDOWN/CLOSE`),
  иначе — классические `on_*`-колбэки. Обёртки `kapp_draw/tick/key/
  click/opened` постят в кольцо и разбирают его через guard-защиту;
  `kapp_unload` шлёт `CLOSE` через очередь и сбрасывает кольцо.
  Существующие 12 приложений остаются на `on_*` — поведение не меняется.
- **kvui перешёл на `on_msg`** (`ui_msg`) — ровно один путь диспетчеризации;
  host-тест `tests/kvui` кормит `KV_MSG_*` и проверяет контракт очереди.
- **Модальные диалоги (analog DialogBox)** — только в слое kvui:
  `kvui_dialog_begin/end/active` + `KVUI_MSG_DIALOG` (result). Контролы,
  созданные при открытом диалоге, относятся к его клиентской области
  (координаты от диалога), ввод идёт только в слой диалога, клики вне и
  клавиши «замороженного» главного окна поглощаются, `end` удаляет слой,
  восстанавливает фокус и отдаёт результат сообщением.
- **Несколько окон на приложение (ABI 5)** — `KV_API_VERSION` 5,
  `kv_api_t::create_window/destroy_window` (в конце таблицы, `NULL` для
  ABI-2..4): `window_t.kwin` (0 = главное окно, слот+1 = вторичное),
  события несут `kv_msg_t.window`; рисование вторичного окна — отдельный
  `KV_MSG_PAINT` с его handle (kvui рисует контролов только в главном),
  закрытие крестиком или `destroy_window` → `KV_MSG_DESTROY`. Клик и
  клавиши маршрутизируются по окну под фокусом; tick — только для
  главного окна. Проверка изоляции слоёв kvui — в host-тесте.
- **Тесты**: `tests/kmsg` (FIFO/wrap/переполнение/сброс, строка в CI),
  `tests/kvui` (очередь + модалка + вторичное окно), `tests/mcc`
  (заголовок `abi == 5`; изолированный формат `2,96,4` не тронут),
  `sdk/mkkapp.py` = 5.
- **Демо `kvuidemo`**: About-диалог (модалка), клавиши `N`/`M`
  создают/закрывают вторичное окно со своей отрисовкой, счётчик кликов
  меняет заголовок, Say показывает курсор «часы».
- **Документация**: `APPS.md`/`APPS.ru.md` — ABI 5, диапазон приёма,
  разделы «Window and cursor (ABI 4)» и «Secondary windows (ABI 5)»;
  README — 39 указателей в таблице.
- QEMU-матрица на обеих архитектурах — CI (`gui-smoke`, `qemu-smoke`,
  boot-тесты на i386 и x86-64); локально qemu отсутствует.

### Волна 3 — расширенный kvcrt ✅ сделано

- `include/kvcrt.h` + `sdk/kvcrt.c` (CRT_APPS: kvuidemo):
  строки (`kv_strstr`, `kv_snprintf` — те же спецификаторы, что в
  kernel/printf.c, **без `%f`**: float в `.kapp` не тянем — нет libgcc);
  файлы (`kv_fopen`/`kv_fclose`/`kv_fread`/`kv_fwrite`/`kv_fgets` —
  весь файл в буфере 64 КБ; «r» требует существования, «w» обрезает,
  «a» хранит старое, записи доходят до диска в fclose);
  таймеры (`kv_set_timer`/`kv_kill_timer`/`kv_timer_poll` — poll-модель,
  8 слотов, аналог SetTimer/KillTimer).
- Диалоги выбора файла поверх filemgr: `kvui_list` (список строк с
  пропорциональной прокруткой, клик = выделение, повторный клик =
  выбор в filemgr-стиле) + `kvui_file_dialog(title)` — модальный
  список поверх `kv_api_t::file_list`; команды его кнопок/списка
  перехватываются внутри kvui и не доходят до оконной процедуры
  приложения (аналог DialogBox). Результат: `KVUI_MSG_DIALOG code==1`
  + `kvui_file_dialog_result()`.
- Демо (kvuidemo): кнопка Open... → выбор файла → первая строка
  читается через kv_fopen/kv_fgets и показывается в статусе.
- Тесты: tests/kvcrt (fake api с in-memory FS: strstr, snprintf
  с width/zero/INT_MIN/обрезкой, файлы r/w/a/fgets, таймеры);
  сценарий файлового диалога в tests/kvui; строка в CI.

### Что НЕ делаем

- Win32-совместимость на уровне бинарников (PE, импорт из kernel32) —
  несовместимо с freestanding-моделью `.kapp`;
- динамические DLL — модули ядра не реализованы (см. 3.5.2 release notes);
- изменение политики записи FAT/WAL и изоляции ABI4 — не трогаем.

---

*Английская версия схем: заголовки на диаграммах частично на русском —
это рабочие диаграммы плана, не release-материалы.*
