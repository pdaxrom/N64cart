# N64cart ROM Manager (`n64cart-manager`) User Guide

`n64cart-manager` (v2) is the on-console launcher and file manager for N64cart. A single universal `n64cart-manager.z64` binary works across all N64cart board revisions (`v2`, `v3`, `pico`, `pico-lite`) and console TV standards (`NTSC`, `PAL`, `PAL-M`), automatically detecting cartridge capabilities at runtime via `HW_CAPS` and console TV type via libdragon.

For cartridge hardware setup, firmware flashing, and initial upload via `usb-romfs`, see the main [README](../README.md).

## Contents

- [Features](#features)
- [Input Devices](#input-devices)
- [Controls](#controls)
- [File & Folder Manager](#file--folder-manager)
- [Launching N64 ROMs & ROM Options](#launching-n64-roms--rom-options)
- [IP64 / IRIX Boot Environment](#ip64--irix-boot-environment)
- [GameShark Cheats](#gameshark-cheats)
- [Emulators](#emulators)
- [Controller Pak Manager](#controller-pak-manager)
- [Image Viewer & Wallpapers](#image-viewer--wallpapers)
- [Text Viewer & Text Editor](#text-viewer--text-editor)
- [Settings, Autoboot & Protection](#settings-autoboot--protection)
- [Configuration File (`/n64cart.cfg`)](#configuration-file-n64cartcfg)
- [Building ROM Manager](#building-rom-manager)

---

## Features

- **Universal hardware detection:** automatically detects board revision, flash chip size (up to 128 MB), LED / WS2812 RGB LED, UART, RTC, and 4 MB vs 8 MB Expansion Pak (`320x240` or `640x480` UI).
- **Full on-console file manager:** multi-select, Cut/Copy/Paste clipboard (instant O(1) metadata moves and streaming recursive copy with progress bar & conflict resolution), folder creation, renaming, batch/recursive delete, and detailed file/folder info.
- **N64 ROM launcher:** built-in save-type database for 402 commercial N64 titles (with region/revision rules), automatic IPL3 CIC detection, ROM byte-order validation, per-ROM overrides (`Save Type`, assigned `Save File`, `IP64 Boot Env`, and `TV Mode`), and clean RCP/VI reset on warm reboot.
- **IP64 / IRIX boot environment:** full `IP64ENV1` variable editor (with CRC-32 validation and `kernname=/unix` preset), per-ROM `/saves/<rom>.env` in-memory overrides, direct 128 KiB `.sra` header editing, and custom `.sra` save file assignment for sharing or switching `vardisk` images across kernel ROMs.
- **GameShark cheat engine:** built-in IPL3 boot patcher and runtime MIPS code engine supporting `.cht` files in `/cheats/`, default-enabled auto-run cheats, and an on-console cheat editor.
- **8-bit / 16-bit emulator launching:** direct launch of NES, SNES, GB/GBC, and SMS/GG/SG-1000 ROMs via emulator cores in `/emuls/`.
- **Controller Pak (`.mpk`) manager:** live detection on Ports 1–4, note viewer, backup to `/saves/*.mpk`, byte-verified restore, filesystem check/repair (`fsck`), and format.
- **USB2N64 adapter info & Joybus OTA:** detects connected `usb2n64-adapter` units across Ports 1–4 in **System Info** (firmware version and git build hash) and updates them over Joybus from raw `.bin` images stored on the cartridge flash with full header/CRC-32 verification.
- **Built-in viewers & editor:** image viewer (JPEG, PNG, BMP, TGA, GIF) with direct wallpaper selection, plain-text viewer, and full-featured on-console text editor with selection, clipboard, and Undo/Redo.
- **Live USB reload:** automatically refreshes the file list when files are modified over USB from a host PC.
- **Built-in help:** press `C-Up` (or `F1` on a keyboard) at any time for an interactive controls reference.

---

## Input Devices

All supported input devices are auto-detected across **Ports 1–4** and can be used simultaneously:

- **N64 Controller:** primary navigation, context menus, and on-screen keyboard.
- **Randnet Keyboard (`RND-001` or compatible `usb2n64-adapter`):** full typing in text inputs, adaptive on-screen keyboard (hides automatically when typing on the physical keyboard and reappears if gamepad buttons are pressed), cursor-based line editing, file manager hotkeys, and unlocks the built-in **Text Editor**.
- **N64 Mouse (`NUS-017` or compatible `usb2n64-adapter`):** flicker-free software cursor, single-click selection, double-click open/launch, right-click context menu / back, middle-click multi-select, scroll wheel navigation, clickable window footer buttons, clickable `< >` / `^ v` value arrows, and scrollbar / RGB slider dragging. Pointer speed and wheel sensitivity can be tuned live in **Settings -> Mouse Settings**.

> **Power note for externally powered adapters:** if you use an externally powered USB-to-N64 adapter (for example, a Raspberry Pi Pico powered from a 5 V USB Y-cable), avoid leaving it powered while the N64 is off unless its `DATA` line is true open-drain (with pull-up referenced to the N64's own `+3.3V`) and it does not backfeed the controller port `3.3V` pin. Backpowering the console's `+3.3V` rail through the controller port can prevent a clean Power-On Reset and cause failed cold boots when the cartridge is not connected to USB.

---

## Controls

| Context | Input | Action |
|---|---|---|
| **File Browser** | `D-Pad Up/Down` | Move selection |
| | `L` / `R` | Page up / down |
| | `A` | Open folder, run ROM, restore `.mpk`, view image or text file |
| | `B` | Go to parent folder (or clear selection in root) |
| | `C-Right` | Mark / unmark item for batch Copy, Move, or Delete |
| | `Start` / `C-Down` | Open file & folder context menu |
| | `Z` | Open Settings |
| | `C-Up` | Show Controls & Help |
| | `C-Left` | Hide / show UI (view wallpaper) |
| **Settings** | `D-Pad Left/Right` | Adjust value (hold to accelerate on opacity / LED sliders) |
| | `A` | Edit / open sub-dialog (Date/Time, RGB LED, Mouse, System Info) |
| | `B` | Save settings to `/n64cart.cfg` and return |
| | `Z` | Cancel and exit without saving |
| **System Info** | `A` | Launch Joybus OTA firmware update for a connected `usb2n64-adapter` (`.bin`) |
| | `C-Up` / `F5` | Refresh RTC clock and re-probe Ports 1–4 for adapters |
| | `B` / `Z` | Close System Information |
| **ROM Options** | `D-Pad Left/Right` / `A` | Change Save Type / TV Mode / IP64 Boot Env, assign Save File, open Cheats, Reset, or Run ROM Now |
| | `B` / `Z` | Save overrides & return / Cancel |
| **Cheats** | `A` / `C-Right` / `Space` / `Left Click` | Toggle cheat on/off |
| | `Start` | Launch ROM with currently toggled cheats |
| | `C-Down` / `Tab` / `F2` / `Right Click` | Cheat actions (Add, View, Delete, All On/Off, Save, Edit `.cht`) |
| | `C-Up` / `F1` | Show Cheats Help & supported code types |
| | `B` / `Z` | Return (prompts to save modified defaults) |
| **Image Viewer** | `A` / `Start` | Options (*Set as Background*) |
| | `C-Left` / `Z` | Toggle bottom hint bar |
| | `B` | Return to browser |
| **Text Viewer** | `D-Pad Up/Down`, `L` / `R` | Scroll line / page |
| | `B` / `A` | Close viewer |
| **Text Editor** | `Arrows`, `Shift+Arrows`, `Ctrl+A` | Move cursor, select text, select all |
| | `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy, cut (selection or current line), paste |
| | `Ctrl+Z` / `Ctrl+Y` | Undo / Redo (up to 64 edit steps) |
| | `Ctrl+Left/Right`, `Ctrl+Up/Down` | Line start/end, page up/down (hold `Shift` to extend selection) |
| | `Enter`, `Tab`, `Backspace`, `Ctrl+D`, `Ctrl+K` | Newline, spaces, delete left/right, cut line |
| | `Ctrl+S` / `F2`, `Esc` / `Ctrl+Q`, `F1` | Save file, exit (prompts if modified), help |
| **Autoboot** | `B` | Cancel autoboot and open manager |
| | `A` | Launch autoboot ROM immediately |
| **Randnet Keyboard** | `Arrows` / `Ctrl+Up,Down` | Navigate / Page up, down |
| | `Enter` / `Esc`, `Backspace` | Open / Back (Cancel) |
| | `Space` / `Ctrl+A` | Mark item / Select all |
| | `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy / Cut (Move) / Paste |
| | `Ctrl+D` / `F8` | Delete selected item(s) |
| | `Tab` / `F2`, `F1`, `F10`, `F5` | Context menu, Help, Settings, Hide UI |
| | `A-Z`, `0-9`, `Home`, `End` | Jump to matching entry / top / bottom |
| **N64 Mouse** | `Left Click` / `Double Click` | Select item, click footer buttons & `< >` arrows, drag sliders / Open or run |
| | `Right Click` | Context menu (on item or empty list area) / Back / Cancel |
| | `Middle Click` / `Wheel` | Mark / unmark item in browser / Scroll lists and adjust values |

---

## File & Folder Manager

- **Long filenames:** automatically scroll horizontally (marquee) when highlighted.
- **Multi-select:** press `C-Right`, `Space`, or `Middle Click` to mark items (header shows selected count and total size). Use `Select All` / `Clear Selection` (`Ctrl+A`) from the context menu.
- **Clipboard (`Copy`, `Move`, `Paste`):**
  - **Move (Cut):** instant O(1) ROMFS metadata move for both files and non-empty folders.
  - **Copy:** streaming recursive copy with free-space pre-check, live progress bar, cancel button, and interactive overwrite/skip conflict resolution (`Overwrite`, `Skip`, `Overwrite All`, `Skip All`, `Cancel`).
- **Delete:** supports single files, batch selections, and recursive deletion of non-empty folders (with confirmation showing item count and total size).
- **Rename & New Folder:** uses the adaptive on-screen keyboard or Randnet keyboard; renaming or moving a ROM/wallpaper automatically updates references in `/n64cart.cfg`.
- **File Info:** displays path, type, size (recursive file/folder count for directories), and for N64 ROMs shows format, Game ID, revision, detected or custom Save Type, and custom TV Mode.

---

## Launching N64 ROMs & ROM Options

### Format & Save Detection

- **Byte order:** N64cart executes `.z64` (big-endian) images directly from flash. Byte-swapped `.v64` and little-endian `.n64` files are detected before launch and rejected with a clear error message. (Use `./usb-romfs push --fix-rom ...` when uploading from a host PC to convert automatically.)
- **Save database:** 402 commercial N64 titles are matched by Game ID, region, and revision, plus EverDrive64 header save types. Unknown/homebrew ROMs fall back to **Default Save Type** in Settings.
- **Save persistence:** saves are loaded into cartridge SRAM/EEPROM/FlashRAM on launch and written back to `/saves/` on flash automatically when you press the console **Reset** button (only if the save data MD5 changed). Always press **Reset** before turning off console power after saving in a game.
- **CIC detection:** IPL3 CIC type (`6101`, `6102`, `6103`, `6105`, `6106`) is detected automatically from the ROM header before boot.

### Per-ROM Options (`ROM Options...`)

Open the context menu (`Start` / `C-Down` / `Right Click`) on any N64 ROM and choose **ROM Options...** to configure per-ROM overrides stored in `/n64cart.cfg` (up to 32 ROMs):

- **Save Type:** `Auto`, `None`, `SRAM 256K`, `SRAM 768K`, `SRAM 1M`, `FlashRAM 1M`, `EEPROM 4K`, `EEPROM 16K`
- **Save File:** `Auto` (default derived save path) or assign a specific `.sra`/`.fla`/`.eep` file from `/saves/` or any folder (including `+ New 128KB .sra...` to create a blank 128 KiB SRAM file). Picking a save file with `Save Type: Auto` automatically selects the matching save type by file size.
- **IP64 Boot Env:** configure IRIX/IP64 boot environment variables (`IP64ENV1` in SRAM bytes `0..511`, requires `SRAM 1M`). Supports `Off (.sra)` (pass-through), `Override (.env)` (inject `/saves/<rom>.env` into SRAM in memory on every launch without modifying the `.sra`), and `Clear (0..511)` (zero bytes `0..511` at launch to suppress an existing header in a shared `.sra`).
- **TV Mode:** `Auto`, `NTSC`, `PAL`, `M-PAL` (overrides `osTvType` passed to the game)
- **GameShark Cheats:** displays active/total cheat count and opens the Cheats screen directly
- **Reset to Auto:** clears custom overrides for this ROM
- **Run ROM Now:** saves overrides and launches immediately

---

## IP64 / IRIX Boot Environment

`n64cart-manager` supports the **N64cart boot environment v1 (`IP64ENV1`)** protocol for booting IP64/IRIX kernels using 1 Mbit SRAM (`131072` bytes at PI `0x08000000`, bytes `0..511` reserved for `IP64ENV1` and bytes `512..131071` preserved untouched):

- **Shared or dedicated `.sra` assignment:** assign any 128 KiB `.sra` file (e.g. a shared `vardisk` image) to one or more kernel ROMs via **ROM Options -> Save File**.
- **Per-ROM `.env` override:** open **ROM Options -> IP64 Boot Env** to edit variables stored in `/saves/<rom-name>.env` (plain `name=value` lines). On launch, the manager encodes the variables with big-endian length and CRC-32/ISO-HDLC into bytes `0..511` of SRAM in N64 memory byte order (after loading `.sra` and byte-swapping, before MD5 and PI SRAM writes). Because the kernel never writes SRAM, the `.sra` file on flash is never modified on Reset.
- **Direct `.sra` header editing:** open the context menu on any 128 KiB `.sra` file in the browser (or choose **Edit Assigned .sra...** inside the BootEnv menu) to edit or clear bytes `0..511` directly inside the `.sra` file with proper 4-byte disk byte-swap (compatible with both N64cart and `ares`).
- **Validation:** enforces printable ASCII `name=value` records, 496-byte payload limit (including `\0\0`), duplicate checks, and `kernname=/unix...` (max 99 characters).

---

## GameShark Cheats

`n64cart-manager` includes a built-in GameShark IPL3 boot patcher and runtime MIPS code engine for commercial N64 ROMs using official Nintendo IPL3 (`CIC-6101`, `6102`, `6103`, `6105`, `6106`) on both 4 MB and 8 MB Expansion Pak consoles.

### Cheat File Lookup

Cheat files are plain-text `.cht` files stored under `/cheats/` on the cartridge flash. When opening **Cheats...** (from a ROM's context menu or **ROM Options...**) or launching an N64 ROM directly with `A`, the manager searches in order:

1. `/cheats/<rom-filename-without-ext>.cht`
2. `/cheats/<GameID>.cht` (e.g. `/cheats/NSME.cht` for *Super Mario 64* USA)
3. `/cheats/<GameID3>.cht` (region-independent 3-character ID, e.g. `/cheats/NSM.cht`)

### `.cht` File Format

Prefix a cheat section name with `*` (or `+`) to enable it by default whenever the ROM is launched normally with `A`. Both bracketed (`[Cheat Name]`) and EverDrive64-style plain headings are supported; comments starting with `#`, `;`, or `//` are ignored; codes may be written as `XXXXXXXX YYYY` or `XXXXXXXXYYYY`:

```ini
# Super Mario 64 (USA)
[*Infinite Lives]
8033B21D 0063

[Moon Jump (Hold L)]
D033AFA1 0020
8133B17C 4200
```

### Supported Code Types

| Code | Type | Description |
|---|---|---|
| `80` / `A0` | In-game 8-bit write | Constant cached (`80`) / uncached (`A0`) 8-bit RAM write |
| `81` / `A1` | In-game 16-bit write | Constant cached (`81`) / uncached (`A1`) 16-bit RAM write |
| `D0` / `D1` | Conditional (equal) | Execute next code (or `50` repeater) if 8-bit (`D0`) / 16-bit (`D1`) RAM equals value |
| `D2` / `D3` | Conditional (not equal) | Execute next code (or `50` repeater) if 8-bit (`D2`) / 16-bit (`D3`) RAM does not equal value |
| `5000CCII VVVV` | Repeater / Patch | Repeat the following `80`/`81`/`A0`/`A1` write `CC` times, stepping address by `II` and value by `VVVV` |
| `F0` / `F1` | Boot-time write | One-shot 8-bit (`F0`) / 16-bit (`F1`) write before game entry with I/D-cache sync |
| `EE` | Disable Expansion Pak | Force 4 MB `osMemSize` at boot |
| `FF` | Code engine address | Override permanent runtime code engine address in RDRAM |

If only boot-time (`F0`/`F1`/`EE`) codes are active, the runtime exception hook is skipped completely for zero in-game overhead.

### On-Console Cheats Screen

From **Cheats...** you can:
- Toggle cheats on/off (`A`, `C-Right`, `Space`, or `Left Click`) and launch immediately with `Start`.
- Open the actions menu (`C-Down`, `Tab`, `F2`, or `Right Click`) to **Add Cheat...** (via on-screen or Randnet keyboard), **View Codes**, **Delete Cheat**, **Enable/Disable All**, **Save Defaults**, or **Edit .cht File** directly in the built-in text editor (when a keyboard is connected).
- Press `B` or `Z` to return (prompts to save modified defaults back to `/cheats/`, respecting **Protect Files**).

---

## Emulators

`n64cart-manager` can launch 8-bit and 16-bit console ROMs directly through N64 emulator binaries placed in `/emuls/` on the cartridge flash. Each game ROM is mapped at offset `0x200000` in the cartridge PI address space, and battery saves are persisted under `/saves/<emulator>-<rom-name>.*` on console Reset.

| System | Extensions | Emulator ROM in `/emuls/` | Save Type | Notes |
|---|---|---|---|---|
| **NES** | `.nes` | `neon64bu.rom` | 768 Kbit SRAM (96 KB) | Neon64 |
| **SNES** | `.sfc`, `.smc` | `sodium64.z64` | 256 Kbit SRAM (32 KB) | Headerless ROMs only (512-byte copier headers are rejected); recommended build: [pdaxrom/sodium64 (`n64cart_fixes`)](https://github.com/pdaxrom/sodium64/tree/n64cart_fixes) |
| **Game Boy / Color** | `.gb`, `.gbc` | `gb.v64` / `gbc.v64` | 1 Mbit FlashRAM (128 KB) | GB64 v3.2; falls back between `gb.v64` and `gbc.v64` automatically |
| **Master System / Game Gear / SG-1000** | `.sms`, `.gg`, `.sg` | `smsPlus64.z64` | 256 Kbit SRAM (32 KB) for SMS/GG, None for SG-1000 | Recommended build: [pdaxrom/smsplus64 (`n64cart_fixes`)](https://github.com/pdaxrom/smsplus64/tree/n64cart_fixes) with native N64cart ROMFS & SRAM support |

---

## Controller Pak Manager

Open **Controller Pak...** from the browser context menu (`Start`), or press `A` directly on any `.mpk` file:

- Live Controller Pak detection across **Ports 1–4**.
- Lists all saved game notes (game title, publisher/game code, page count) and free pages.
- **Backup to Flash:** dumps the entire 32 KB pak to `/saves/<name>.mpk`.
- **Restore from `.mpk`:** writes a `.mpk` image back to the Controller Pak with full byte-by-byte verification.
- **Filesystem Check (`fsck`):** checks and repairs corrupted inode/note tables.
- **Format Pak:** initializes a clean Controller Pak filesystem (respects **Protect Files**).

---

## Image Viewer & Wallpapers

- Opening any `.jpg`, `.jpeg`, `.png`, `.bmp`, `.tga`, or `.gif` file displays it full-screen, scaled to the current UI resolution (`320x240` or `640x480`).
- Press `A` or `Start` inside the viewer (or choose **Set as Background** from the browser context menu) to set the image as the manager wallpaper.
- Press `C-Left` in the browser to hide the UI and admire the wallpaper.

---

## Text Viewer & Text Editor

- **Plain Text Viewer:** opens common text/config/code files (`.txt`, `.cfg`, `.ini`, `.md`, `.log`, `.nfo`, `.json`, `.csv`, `.xml`, `.yml`, `.yaml`, `.c`, `.h`, `.sh`, `.lst`, `.cht`, `.env`) up to 16 KB, or any file via **View as Text** in the context menu.
- **On-Console Text Editor:** available whenever a Randnet keyboard is connected via **New Text File** or **Open in Editor** in the context menu (and **Edit .cht File** from the Cheats screen). Supports files up to 64 KB, text selection (`Shift+Arrows`, `Ctrl+A`), clipboard (`Ctrl+C/X/V`), 64-step Undo/Redo (`Ctrl+Z`/`Ctrl+Y`), mouse cursor positioning and scrolling, unsaved-changes prompt on exit, and automatic config reload when saving `/n64cart.cfg`.

---

## Settings, Autoboot & Protection

Press `Z` (or `F10` / click `Z:Settings`) in the browser to open **Settings**:

- **Default Save Type:** fallback save type for unrecognized/homebrew ROMs.
- **Display Resolution:** `Auto` (`640x480` with Expansion Pak, `320x240` on 4 MB systems), `640x480`, or `320x240`.
- **Window Opacity:** `0%–100%` translucency over the wallpaper.
- **Background:** choose a wallpaper or disable it (`none`).
- **Screensaver:** idle timeout (`Off`, `1`–`30 min`) and mode (`Signal Off` puts TV/monitor into standby by turning off VI sync; `Black Screen` blanks the framebuffer while keeping video sync).
- **Autoboot:** configure an autoboot ROM and countdown delay (`500–5000 ms`). Runs on both power-on and console **Reset** (after flushing game save data to flash). Hold or press `B` during countdown to cancel and open the manager (prompts for the 4-digit Settings PIN if one is configured), or press `A` to launch immediately.
- **RTC Date & Time:** manually view and set the cartridge's Joybus/PI RTC.
- **LED / RGB LED:** adjust status LED or 24-bit WS2812 RGB channel brightness (`0–100%`).
- **Mouse Settings:** enabled when an N64 mouse is connected; adjusts pointer speed (`1–10`) and scroll wheel sensitivity (`1–10`).
- **Protect Files:** child-safe read-only mode that disables creating, renaming, moving, copying, editing, and deleting files/folders as well as config writes.
- **Settings PIN:** optional 4-digit PIN to lock access to Settings and cancelling Autoboot. When a PIN is set, `/n64cart.cfg` is hidden from the on-console file browser (it remains accessible from a host PC over USB via `usb-romfs` if you ever need to view or clear the PIN).
- **System Information:** displays manager version, cartridge firmware version & git hash, board/region, UART capabilities, flash chip & free space, RAM size, RTC clock, and any connected `usb2n64-adapter` units across Ports 1–4 (firmware version & git build hash). When an OTA-capable adapter is detected, press `A` (**Update OTA**) to pick a raw `usb2n64_adapter.bin` image from the cartridge flash, validate its RP2040 `boot2`/vector header and CRC-32, flash it over Joybus, and automatically verify the new version after reboot.

---

## Configuration File (`/n64cart.cfg`)

Settings are saved in `/n64cart.cfg` on the cartridge flash (created automatically when saving from Settings, or editable on a PC and uploaded with `usb-romfs` / `ROMFS Manager`):

```ini
# n64cart-manager configuration
default_save=sram256k
background=
autoboot=
autoboot_delay_ms=1500
resolution=auto
ui_opacity=70
led_r=0
led_g=0
led_b=0
mouse_speed=5
mouse_wheel=5
screensaver_min=0
screensaver_mode=signal_off
protect_files=0
settings_pin=
```

| Key | Values | Description |
|---|---|---|
| `default_save` | `sram256k`, `sram768k`, `sram1m`, `fram1m`, `eep4k`, `eep16k`, `none` | Fallback save type for ROMs without a known save type (default: `sram256k`) |
| `background` | Path, empty, or `none` | Wallpaper image path; empty uses `/background.jpg` if present, `none` disables wallpaper |
| `autoboot` | Path or empty | ROM path to boot automatically on power-on |
| `autoboot_delay_ms` | `500`–`5000` | Autoboot cancel countdown in milliseconds (default: `1500`) |
| `resolution` | `auto`, `640x480`, `320x240` | UI resolution (`auto` selects `640x480` with Expansion Pak and `320x240` on 4 MB systems) |
| `ui_opacity` | `0`–`100` | UI window background opacity in percent (default: `70`) |
| `led_r`, `led_g`, `led_b` | `0`–`100` | Cartridge RGB LED channel brightness in percent (default: `0`) |
| `mouse_speed` | `1`–`10` | N64 mouse pointer speed from `0.125x` to `1.5x` (default: `5` = `0.5x`) |
| `mouse_wheel` | `1`–`10` | N64 mouse scroll wheel sensitivity / repeat rate (default: `5`) |
| `screensaver_min` | `0` (`off`), `1`, `3`, `5`, `10`, `15`, `30` | Idle timeout in minutes before turning off display output (default: `0` / Off) |
| `screensaver_mode` | `signal_off`, `black` | `signal_off` disables VI sync; `black` blanks the frame while keeping sync (default: `signal_off`) |
| `protect_files` | `0`, `1` | When `1`, disables file/folder writes, editing, deletion, and config changes (default: `0`) |
| `settings_pin` | 4 digits or empty | Optional 4-digit PIN required to open Settings and cancel Autoboot (hides `/n64cart.cfg` on-console when set) |
| `rom_opt` | `<path>\|<save>\|<tv>[\|<save_file>\|<bootenv>]` | Optional per-ROM override lines (repeatable, up to 32 entries) for Save Type, TV Mode (`auto`, `ntsc`, `pal`, `mpal`), optional assigned save file path, and IP64 BootEnv mode (`off`, `env`, `clear`) |

---

## Building ROM Manager

Install an N64 toolchain with [libdragon](https://github.com/DragonMinded/libdragon) built from the `preview` branch (or the N64cart-adapted fork described in [LIBDRAGON_GDB.md](LIBDRAGON_GDB.md)). Optionally install `rsvg-convert` and ImageMagick `magick` to regenerate the embedded USB splash icon (CMake builds require both).

### Using Make

```sh
cd rom
make -j
```

### Using CMake

```sh
cd rom
mkdir -p build
cd build
cmake ..
make -j
```

`BOARD=v2|pico|pico-lite` (Make) or `-DBOARD=...` (CMake) is only needed as a compile-time fallback for older firmware builds that lack the `HW_CAPS` register.
