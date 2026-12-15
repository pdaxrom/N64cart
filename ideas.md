# Идеи для дальнейшего развития N64cart

## Уже реализовано

- [x] **Полная база типов сохранений N64** (`8df2fca`, `rom/src/core/rom_db.c`)
  - 402 коммерческие игры с 3-символьным ключом (бинарный поиск, ~1.6 КБ), включая правила по региону/ревизии (*Kirby 64*, *Castlevania 1/2*, *International Track & Field*, *Dark Rift*, *Wetrix*, *Shin Nihon Pro Wrestling 2 / Tony Hawk 3*, *Dezaemon 3D* 768K SRAM, *Doubutsu no Mori* FlashRAM 1Mbit).
- [x] **Проверка формата ROM (`.z64` / `.v64` / `.n64`) перед запуском** (`8df2fca`, `rom/src/core/rom_loader.c`)
  - Отклоняет byte-swapped `.v64` (`37 80 ...`) и little-endian `.n64` (`40 12 37 80`) с понятным сообщением об ошибке до записи `ROM_LOOKUP`; в `File Info` показываются формат, Game ID, ревизия и Save Type.
- [x] **Менеджер Controller Pak (`.mpk`)** (`8df2fca`, `rom/src/screens/screen_cpak.c`)
  - Поддержка портов P1–P4 с автоопределением, просмотр заметок, бэкап в `/saves/*.mpk`, восстановление с побайтной верификацией, `fsck` и форматирование с учётом `Protect Files`.
- [x] **Улучшения UI и защиты настроек** (`8df2fca`)
  - Попиксельный клиппинг шрифта в 320×240 и 640×480 (удалён устаревший `rom/libdragon-draw-character-clipping.patch`), бегущая строка (marquee) в модальных диалогах, скрытие `/n64cart.cfg` в браузере консоли при установленном `Settings PIN`.
- [x] **Индивидуальные настройки ROM (`ROM Options...`) — Save Type и TV Mode** (`cc6c6ac`, `rom/src/screens/screen_rom_opts.c`, `rom/src/core/config.c`, `rom/src/core/rom_loader.c`)
  - Переопределение Save Type (`Auto` / `None` / `SRAM` / `FlashRAM` / `EEPROM`) и TV Mode (`Auto` / `NTSC` / `PAL` / `M-PAL`, `osTvType`) на конкретный ROM из контекстного меню `Start`, хранение `rom_opt=` в `/n64cart.cfg` (до 32 записей, автообновление при переименовании/удалении), отображение в `File Info` и быстрый запуск `Run ROM Now`.
- [x] **Автопереключение региона CIC (NTSC / PAL)** (`f3e4f89`, `fw/n64_cic.c`, `fw/n64_pi.c`, `fw/flashrom.c`, `fw/main.c`)
  - Одна сборка прошивки для NTSC и PAL консолей: детекция отказа аутентификации CIC (таймаут 800 мс после импульсов `DCLK` без активности PI / `CompareMode` или команда `die`), сохранение нового региона в резервный 4 КБ сектор перед ROMFS (без затрагивания ROMFS), индикация на LED до перевключения питания, отображение активного региона и `CAP_CIC_AUTO` в `HW_CAPS` / `System Info`, ускоренный холодный старт через QSPI `romfs_start()` (~5 мс).
- [x] **Нативная поддержка N64cart в `libdragon` (`n64cart_support`)** (`1981fcb1d`)
  - Драйвер `n64cart.h` / `n64cart.c` (`HW_CAPS`, плата, версия/хэш прошивки, UART, LED/RGB LED, PI-RTC), интеграция в `libcart` (`CART_N64CART`), `debug_init_uartlog()` с автофоллбэком из `debug_init_usblog()`, `RTC_SOURCE_N64CART`, монтируемая ФС `romfs:/` (`n64cart_romfs.c`) и тестовый ROM `examples/n64carttest`.
- [x] **GDB server stub (RSP) поверх аппаратного UART картриджа в `libdragon` (`n64cart_support`)** (`33c0bafd0`, `src/n64cart_gdb.c`, `src/inthandler.S`, `src/timer.c`, `src/debug.c`, `examples/gdbtest`)
  - Подключение из `mips64-elf-gdb` (`target remote` на 115200 8N1) с `QStartNoAckMode+` и `vCont`: до 32 программных брейкпоинтов (`Z0` с I/D-cache flush), аппаратный watchpoint VR4300 (`Z2`/`Z3`/`Z4` с локальной фильтрацией соседних переменных в 8-байтном слоте `WatchLo`), атомарный single-step (`s`/`n`) с декодированием переходов MIPS, асинхронный `Ctrl+C` и позднее подключение, чтение/запись всех 90 регистров и памяти (`m`/`M`/`X`), перенаправление `debugf()`/`stderr` в `$O`-консоль GDB, команды `monitor info` / `monitor led RRGGBB` и пример `examples/gdbtest`.
- [x] **Режим тишины UART (`UART_CTRL_QUIET`) и аппаратное прерывание RX → `N64_INT` (`CART_INT`) в `fw/` и `libdragon`**
  - В `UART_CTRL` (`0x1FD01000`, `RW`) добавлены биты `0x0100` (отключение вывода `stdio` прошивки на UART), `0x0200` (прерывание PL011 `RXIM|RTIM` на Core 0 → `N64_INT` с аппаратным spinlock-арбитражем совместно с USB) и `0x8000` (флаг pending), флаги `CAP_UART_QUIET` (`0x00010000`) и `CAP_UART_IRQ` (`0x00020000`) в `HW_CAPS`.
  - В `libdragon` (`n64cart_gdb.c`) стаб автоматически использует аппаратный `CART_INT` и `UART_CTRL_QUIET` с нулевым оверхедом опроса и автоматическим fallback на 2-мс CP0-таймер на старых прошивках и плате `pico`.
- [x] **Исправление USB-энумерации под Windows 10/11 (Issue #15)** (`715ea6b`, `fw/usb/`, `rom/src/usb/`)
  - Аппаратный `EP0 STALL`, MS OS 1.0 Extended Properties (`DeviceInterfaceGUID`), многопакетные ответы EP0 IN (>64 B), стандартные USB-запросы (`GET_STATUS`, `GET_CONFIGURATION`, `GET_INTERFACE`, `SET_INTERFACE`, `CLEAR_FEATURE`).
- [x] **Поддержка клавиатуры N64 Randnet (RND-001) и мыши N64 Mouse (NUS-017 / `usb2n64-adapter`)** (`aa88e73`, `c52ca8e`, `rom/src/core/keyboard.{h,c}`, `rom/src/core/mouse.{h,c}`)
  - Автообнаружение на портах 1–4, адаптивная экранная клавиатура с полноценным редактированием строки, программный курсор с per-FB save-under без мерцания, подменю **Mouse Settings** (скорость курсора и чувствительность колеса в `/n64cart.cfg`), унифицированные клики по `< >` / `^ v` и кликабельные кнопки нижней строки окон (`ui_footer_btn_t`).
- [x] **Базовый файловый менеджер в `n64cart-manager`** (`af6c24e`, `rom/src/core/file_ops.{h,c}`, `rom/src/screens/screen_browser.c`, `rom/src/ui/ui_window.{h,c}`, `rom/src/ui/ui_msgbox.{h,c}`)
  - Множественное выделение (`C-Right`, `Space`, СКМ, `Ctrl+A`), буфер обмена (`Copy`/`Move`/`Paste`, `Ctrl+C/X/V`), мгновенный O(1) перенос файлов и непустых папок, рекурсивное потоковое копирование с прогресс-баром, отменой и разрешением конфликтов имён, групповое и рекурсивное удаление (`Ctrl+D` / `F8`), префиксное обновление `/n64cart.cfg`.
- [x] **Текстовый редактор в `n64cart-manager`** (`26a57c4`, `2a6070b`, `rom/src/screens/screen_editor.{h,c}`, `rom/src/screens/screen_browser.c`)
  - Вызов через `New Text File` и `Open in Editor` (на текстовых файлах) при подключённой клавиатуре Randnet, редактирование файлов до 64 КБ, выделение (`Shift+Arrows`, `Ctrl+A`) с отдельной подсветкой, буфер обмена (`Ctrl+C/X/V`), отмена и повтор (`Ctrl+Z`/`Ctrl+Y`, до 64 шагов), навигация и правка (`Ctrl+S`/`F2`, `Ctrl+D`, `Ctrl+K`, `Ctrl+Left/Right/Up/Down`, `Home`/`End`, `Esc`/`Ctrl+Q`) и мышь (позиционирование курсора кликом, скроллбар, колесо, кликабельный футер), запрос при несохранённых изменениях и автоперезагрузка `/n64cart.cfg`.
- [x] **Поддержка эмуляторов и чистый сброс RCP/VI при тёплом рестарте** (`b878ef2`, `rom/src/core/rom_loader.c`, `rom/src/ext/shell_utils.{h,c}`, `rom/src/main.c`)
  - Аудит и правка запуска эмуляторов из `/emuls/` (`neon64bu.rom`, `sodium64.z64` с 256K SRAM и проверкой 512-байтового copier header, `gb.v64`/`gbc.v64` с автофоллбэком, `smsPlus64.z64`), атомарная сборка `rom_lookup` с очисткой хвоста, безопасное формирование имени save-файла.
  - Порт `smsPlus64` на N64cart (`pdaxrom/smsplus64`, ветка `n64cart_fixes`: ROMFS `sd:/`, детекция injected ROM, 32 КБ PI SRAM сохранения) и исправления `sodium64` для реального железа (`pdaxrom/sodium64`, ветка `n64cart_fixes`: синхронный `break` в `next_frame` вместо `mtc0` в delay slot, безопасный `rdp_send` без `DP_START` в delay slot, чистый `reset_interrupt` со сбросом грязного SRAM и корректный порядок инициализации VI + `PRENMI`).
  - Полный сброс RSP/RDP (`reset_rcp()`: `SP_SEMAPHORE`, `SP_PC`, закрытие повисшего `START_VALID`, сброс `DP_STATUS_BUSY`/`PIPE_BUSY` через `NOP` + `SYNC_FULL`) при старте менеджера и перед запуском ROM, а также чистое отключение VI (`vi_close()` + обнуление регистров VI) для исключения интерлейсных артефактов при переходе из 640×480i в 240p.

- [x] **Поддержка чит-кодов (GameShark)** (`rom/src/ext/cheats_engine.S`, `rom/src/ext/shell_utils.c`, `rom/src/core/cheats.{h,c}`, `rom/src/core/rom_loader.c`, `rom/src/screens/screen_cheats.{h,c}`, `rom/src/screens/screen_rom_opts.c`, `rom/src/screens/screen_browser.c`)
  - Релоцируемый MIPS-патчер IPL3 (CIC 6101/6102/6103/6105/6106) и runtime-движок кодов (4 МБ и 8 МБ, автоматический пропуск GEH-хука если активны только boot-коды): поддержка `80`/`81`/`A0`/`A1`, условных `D0`–`D3`, репитеров `50` и boot-кодов `F0`/`F1`/`EE`/`FF`, перехват `WatchLo` с обработкой delay slot и `addiu -0x60` (KSEG0/KSEG1) + сброс `WatchLo` по Pre-NMI.
  - Загрузка `.cht` из `/cheats/<rom>.cht` (с фоллбэком на `<GameID>.cht` и `<GameID3>.cht`), автоприменение помеченных `[*Name]` при обычном запуске по `A`, экран управления **Cheats...** (из контекстного меню ROM и `ROM Options...`) с переключением, добавлением с экранной/Randnet-клавиатуры, просмотром кодов, удалением, сохранением и редактированием `.cht` во встроенном редакторе.

## В планах — прошивка и devcart-функции

- [ ] **Буферизация TX UART в RAM RP2040 (опционально)**
  - Кольцевой буфер 2–4 КБ в SRAM RP2040 с выгрузкой по `TXIM` на Core 0, чтобы `debugf()` и длинные ответы GDB (`g`-пакет) записывались с N64 на скорости PI-шины без ожидания 115200 бод.

## Аппаратные особенности (рамки текущей ревизии)

- Сохранение игровых данных на флеш происходит при нажатии кнопки Reset (без батарейки/суперконденсатора при резком отключении питания текущий сейв в RAM RP2040 не сохраняется).
- Joybus RTC не имеет резервной батарейки и сбрасывается при полном отключении питания (но сохраняется при тёплом/watchdog перезапуске).
- Хранилище ограничено объёмом встроенной SPI Flash (16–128 МБ вместо SD-карты) ради минимальной себестоимости и простоты схемы.
