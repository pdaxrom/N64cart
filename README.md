# N64cart - N64 flash cartridge

* [Intro](#intro)
* [Concept](#concept)
  * [Project files](#project-files)
  * [Features](#features)
  * [Memory mapping](#memory-mapping)
* [PCB](#pcb)
  * [Order notes](#order-notes)
  * [Assembly notes](#assembly-notes)
* [Build firmware](#build-firmware)
* [Build ROM Manager](#build-rom-manager)
* [ROM Manager](#rom-manager)
  * [Controls](#controls)
  * [Configuration](#configuration)
* [Cartridge utility](#cartridge-utility)
  * [Build](#build)
  * [How to use](#how-to-use)
  * [Remote access to the cartridge](#remote-access-to-the-cartridge)
* [ROMFS Manager](#romfs-manager)
* [Total cartridge cost (32 MB version)](#total-cartridge-cost-32-mb-version)
* [Photos of version 2](#photos-of-version-2)
* [Bill of materials for version 3](#bill-of-materials-for-version-3)
* [Photos of version 3](#photos-of-version-3)
* [Remote access from an SGI Indy](#remote-access-from-an-sgi-indy)

## Intro

N64cart is an inexpensive N64 flash cartridge you can build at home. The hardware and firmware started as a fork of Konrad Beckmann's [PicoCart64](https://github.com/kbeckmann/PicoCart64), which uses a Raspberry Pi Pico as a memory controller.

The N64 cartridge connector footprint for Eagle CAD comes from [SummerCart64](https://github.com/Polprzewodnikowy/SummerCollection).

The N64 ROM boot code is derived from [N64FlashcartMenu](https://github.com/Polprzewodnikowy/N64FlashcartMenu) and [N64 DreamOS ROM](https://github.com/khill25/Dreamdrive64/tree/main/sw/n64).

## Concept

To keep the cartridge simple and inexpensive, I used one SPI flash chip and one RP2040. Konrad's design used multiplexed PSRAM chips and two RP2040s. Flash chips rated for more than 100,000 erase/program cycles should last for many years of home use.

The RP2040's XIP interface directly addresses up to 16 MB of flash. The early design used the Extended Address (EA) register to switch between 16 MB banks on larger chips. This was slow: each bank switch required disabling XIP, switching to SPI mode to update the register, and then re-enabling XIP. N64cart now uses QSPI with 32-bit addressing, without XIP, to avoid bank switching.

The [romfs](fw/romfs) filesystem maps the sectors of stored files into a contiguous address space that the N64 accesses through the PI bus. Maximum flash capacity depends on the board version: 64 MB for version 2 with a SOIC-8 or 8 × 6 mm WSON-8 package, and 128 MB for version 3 with a SOIC-16 package.

### Project files

#### Cartridge board version 2 (SOIC-8 / WSON-8, 8 × 6 mm; 64 MB maximum)

[Schematic (PDF)](hw/n64cart-v2-soic-8.pdf)

[Schematic (Eagle CAD)](hw/n64cart-v2-soic-8.sch)

[PCB (Eagle CAD)](hw/n64cart-v2-soic-8.brd)

[Gerber files](hw/n64cart-v2-soic-8_2024-08-11.zip)

#### Cartridge board version 3 (SOIC-16; 128 MB maximum)

[Schematic (PDF)](hw/n64cart-v3-soic-16.pdf)

[Schematic (Eagle CAD)](hw/n64cart-v3-soic-16.sch)

[PCB (Eagle CAD)](hw/n64cart-v3-soic-16.brd)

[Gerber files](hw/n64cart-v3-soic-16_2024-08-11.zip)

### Features

- One LED controlled by the N64, with WS2812 RGB support on PCB version 3 (not available on PicoCart64-lite)
- A UART port accessible from the N64 (not available on PicoCart64-lite)
- USB passthrough to the N64
- Emulation of 4/16 Kbit EEPROM
- Emulation of 256 Kbit / 768 Kbit / 1 Mbit SRAM (with 32 KB address mirroring in 256 Kbit mode via `SYS_CTRL` `SRAM_256K`)
- Emulation of 1 Mbit FlashRAM (MX29L1100)
- Emulation of Joybus RTC (auto-synced from host via `usb-romfs` / `ROMFS Manager` or set manually in ROM Manager; persists across warm/watchdog reboots while powered and resets on full power-off)
- On-console ROM Manager (v2) with file/folder browser, built-in image and text viewers, autoboot, configurable resolution, window opacity, and RGB LED control
- A USB utility for accessing files on the cartridge's flash chip

### Memory mapping

#### Registers

Register|Address|Mode
--------|-------|----
UART_CTRL|0x1fd01000|RW
UART_RXTX|0x1fd01004|RW
LED_CTRL|0x1fd01008|-W
SYS_CTRL|0x1fd0100c|RW
SSI_SR|0x1fd01010|RW
SSI_DR0|0x1fd01014|RW
FW_SIZE|0x1fd01018|R-
USBCFG|0x1fd01020|RW
RTC|0x1fd01024|RW
FW_VER|0x1fd01028|R-
FW_HASH|0x1fd0102c|R-
CART_ID|0x1fd01030|R-
HW_CAPS|0x1fd01034|R-

#### UART_CTRL bits

Function|Bit mask|Mode|Note
--------|--------|----|---
UART_RX_AVAIL|0x0001|R-|RX FIFO not empty
UART_TX_FREE|0x0002|R-|TX buffer not full (4 KB SRAM ring buffer + 32-byte PL011 FIFO)
UART_QUIET|0x0100|RW|Suppress RP2040 firmware `stdio` prints on UART (for GDB RSP / raw protocols)
UART_IRQ_ENABLE|0x0200|RW|Route UART RX FIFO arrival (PL011 `RXIM`\|`RTIM`) to `N64_INT` (`CART_INT`)
UART_IRQ_PEND|0x8000|R-|UART RX interrupt pending on `N64_INT` (cleared by writing `UART_CTRL`)

#### UART_RXTX bits

Function|Bit mask|Mode
--------|--------|----
DATA|0xFF|RW

#### LED control bits

Function|Bit mask|Mode|Note
--------|--------|----|---
LED_ONOFF|0x01|-W|PCB v2 or PCB v3 without WS2812
LED_RGB|0x00ffffff|-W|PCB v3 only

#### SYS_CTRL bits

Function|Bit mask|Mode
--------|--------|----
EEPROM_16KBIT|0x1000|RW
SRAM_256K|0x400|RW
FRAM_MODE|0x200|RW
SRAM_UNLOCK|0x100|RW
FLASH_MODE_QUAD|0x10|RW
FLASH_CS_HIGH|0x01|RW

#### SSI_SR bits

Function|Bit mask|Mode
--------|--------|----
SSI_SR_TFNF_BITS|0x01|R-
SSI_SR_RFNE_BITS|0x02|R-

#### SSI_DR0 bits

Function|Bit mask|Mode
--------|--------|----
DATA|0xff|RW

#### CART_ID and HW_CAPS

`CART_ID` (`0x1fd01030`, read-only) returns the fixed ASCII signature `0x4E363443` (`"N64C"`), allowing N64 software to identify an N64cart non-destructively with a single PI read.

`HW_CAPS` (`0x1fd01034`, read-only) reports the board revision, CIC region, and hardware capabilities:

Field / Flag|Bit mask|Values / Meaning
------------|--------|-----------------
BOARD_ID|`0x0000000F`|`1`: `v2`, `2`: `v3`, `3`: `pico`, `4`: `pico-lite`
REGION|`0x000000F0`|`0x00`: NTSC, `0x10`: PAL
CAP_LED|`0x00000100`|Status LED available
CAP_RGB_LED|`0x00000200`|WS2812 RGB LED available
CAP_UART|`0x00000400`|UART available
CAP_USB|`0x00000800`|USB passthrough enabled
CAP_FLASH_ADDR32|`0x00001000`|32-bit flash addressing (>16 MB) supported
CAP_SI_EEPROM_RTC|`0x00002000`|Joybus SI pins wired (EEPROM & RTC)
CAP_SRAM_256K|`0x00004000`|`SYS_CTRL` `SRAM_256K` (`0x400`) mirroring supported
CAP_CIC_AUTO|`0x00008000`|Automatic NTSC/PAL CIC region switching enabled
CAP_UART_QUIET|`0x00010000`|`UART_CTRL` quiet mode (`0x0100`) supported
CAP_UART_IRQ|`0x00020000`|`UART_CTRL` RX -> `N64_INT` hardware interrupt (`0x0200` / `0x8000`) supported
CAP_UART_TX_BUF|`0x00040000`|4 KB RP2040 SRAM TX ring buffer with `TXIM` IRQ drain supported

## PCB

### Order notes

Use a PCB thickness of 1.2 mm.

A stencil makes it easier to apply solder paste, but adds to the order cost.

### Assembly notes

After soldering the processor and flash chip, thoroughly remove flux residue from the board. Residue can cause unstable memory operation or prevent the cartridge from working.

#### PCB version 2

Populate either D2 or Q1, but not both.

Leave R1 and R6 unpopulated.

#### PCB version 3

If LED3 is populated, leave R1 and D2 unpopulated.

## Build firmware

Install the Pico SDK before building the firmware.

The default configuration is `BOARD=v3` and `REGION=ntsc`. Pass one of these options to CMake to select a different board:

- `-DBOARD=v2`: cartridge version 2 with 32/64 MB flash.
- `-DBOARD=pico`: a generic Pico cartridge with up to 16 MB of flash, without the `SI_DAT`, `SI_CLK`, `NMI`, and `INT` signals.
- `-DBOARD=pico-lite`: a PicoCart64-lite cartridge with up to 16 MB of flash, with the `SI_DAT`, `SI_CLK`, `NMI`, and `INT` signals.

The firmware includes **automatic CIC region switching** (`CIC_AUTO_REGION=1` by default): a single firmware build works on NTSC, PAL, and PAL-M consoles. If the cartridge is inserted into a console of the other CIC region (e.g. a PAL console after being used on NTSC), it detects the CIC authentication timeout, switches and persists the region in a reserved flash sector before ROMFS (without touching ROMFS), and blinks the status LED — simply power-cycle the console once and the new region is remembered for all subsequent boots.

`-DREGION=ntsc|pal` (default: `ntsc`) only sets the initial CIC region on a fresh flash (pass `-DCIC_AUTO_REGION=0` to lock the CIC region at compile time):

| Console | Initial `-DREGION` (optional) | ROM Manager video mode |
|---|---|---|
| NTSC | `-DREGION=ntsc` (default) | NTSC |
| PAL | `-DREGION=pal` (or auto-switches from NTSC) | PAL |
| PAL-M / MPAL (Brazil) | `-DREGION=ntsc` (default) | MPAL |

PAL-M consoles use the NTSC CIC protocol. ROM Manager gets the console's TV type from libdragon and selects the video mode automatically.

From the repository root, build the default configuration:

```sh
cd fw
mkdir -p build
cd build
cmake ..
make -j
```

For example, use `cmake .. -DBOARD=v2 -DREGION=pal` to build for a version 2 cartridge and a PAL console.

Hold the cartridge's bootloader button while connecting it via USB, then copy `fw/build/n64cart.uf2` to the `RPI-RP2` drive.

## Build ROM Manager

Install an N64 toolchain with [libdragon](https://github.com/DragonMinded/libdragon) built from the `preview` branch (optionally install `rsvg-convert` and ImageMagick `magick` to embed the USB splash icon; CMake builds require both).

A single universal `n64cart-manager.z64` build automatically detects the cartridge board and hardware capabilities (`v2`, `v3`, `pico`, `pico-lite`, 24/32-bit flash addressing, UART, LED/RGB LED) at runtime via the firmware `HW_CAPS` register. No `REGION` option is needed either: video mode selection is automatic for NTSC, PAL, and PAL-M consoles.

### Using Make

From the repository root (`BOARD=v2|pico|pico-lite` is only needed as a compile-time fallback when running on older firmware without `HW_CAPS`):

```sh
cd rom
make -j
```

### Using CMake

From the repository root (`-DBOARD=v2|pico|pico-lite` is only needed as a fallback for older firmware without `HW_CAPS`):

```sh
cd rom
mkdir -p build
cd build
cmake ..
make -j
```

## ROM Manager

`n64cart-manager` (v2) runs on the N64 and provides an on-console interface for managing files and launching ROMs stored in ROMFS:

- **File & folder manager** with long-filename marquee scrolling, file/directory info (recursive size & item count), multi-select marking, Cut/Copy/Paste clipboard (instant O(1) metadata moves for files and folders, streaming recursive copy with progress bar, free-space check, cancellation, and overwrite/skip conflict resolution), folder creation, renaming, and batch / recursive deletion
- **Input support** for standard N64 controllers, **Randnet Keyboard (RND-001)** on any port (adaptive on-screen keyboard that hides automatically on keyboard typing, full cursor-based line editing, and file manager shortcuts), and **N64 Mouse (NUS-017 / `usb2n64-adapter`)** on any port (flicker-free software cursor, clickable window footer buttons, `< >` / `^ v` arrow clicks, scrollbar & RGB slider dragging, wheel scrolling, and a live **Mouse Settings** submenu)
- **ROM launcher** for N64 ROMs and supported emulator ROMs, with a full commercial N64 save-type database (402 titles with region/revision rules, IPL3 CIC auto-detection, and configurable default save fallback), per-ROM overrides (`Start` -> `ROM Options...`) for **Save Type** and **TV Mode** (`Auto` / `NTSC` / `PAL` / `M-PAL`), **GameShark cheat codes** (`Start` -> `Cheats...` or from `ROM Options...`), and pre-launch ROM byte-order validation (rejects byte-swapped `.v64` and little-endian `.n64` images with a clear error)
- **Controller Pak manager (`.mpk`)** accessible from the context menu (`Start` -> `Controller Pak...`) or by opening any `.mpk` file: live Controller Pak detection on Ports 1–4, note listing, backup to `/saves/*.mpk`, verified restore from `.mpk`, filesystem check/repair (`fsck`), and format
- **Image viewer** (JPEG, PNG, BMP, TGA, GIF) with direct **Set as Background** support
- **Plain text viewer & editor** for common text/config/code extensions (`.txt`, `.cfg`, `.ini`, `.md`, `.log`, `.nfo`, `.json`, `.csv`, `.xml`, `.yml`, `.yaml`, `.c`, `.h`, `.sh`, `.lst`, `.cht`) and *View as Text* for any file (up to 16 KB); when a Randnet keyboard is connected, the context menu also provides **New Text File** and **Open in Editor** (up to 64 KB, full line/cursor editing, mouse positioning/scrolling, unsaved prompt, and automatic reload when editing `/n64cart.cfg`)
- **Autoboot** with configurable delay (`500–5000 ms`) and power-on cancel countdown (console Reset always returns to the manager after saving game data)
- **Settings window** for Default Save Type, Display Resolution (`Auto`, `640x480`, `320x240`; `640x480` requires Expansion Pak), Window Opacity (`0–100%`), Background wallpaper, Screensaver timeout (`Off`, `1`–`30 min`) & mode (`Signal Off` / `Black Screen`), Autoboot ROM & delay, RTC Date & Time, LED/RGB brightness, **Mouse Settings** (active when an N64 mouse is connected: pointer speed and scroll wheel sensitivity), **Protect Files** (child-safe read-only mode), **Settings PIN** (optional 4-digit PIN to lock Settings), and System Information (manager version, cartridge firmware version/git hash, board/region, flash info, free space, RTC)
- **Built-in Controls & Help** overlay (`C-Up`) and live USB reload when files change from the host

### Controls

Context|Button|Action
-------|------|------
File Browser|`D-Pad Up/Down`|Move selection
File Browser|`L` / `R`|Page up / down
File Browser|`A`|Open folder, run ROM, restore `.mpk`, view image or text file
File Browser|`B`|Go to parent folder (or clear selection in root)
File Browser|`C-Right`|Mark / unmark item for batch Copy, Move, or Delete
File Browser|`Start` / `C-Down`|Open file & folder context menu (Copy, Move, Paste, Delete, Rename, etc.)
File Browser|`Z`|Open Settings
File Browser|`C-Up`|Show Controls & Help
File Browser|`C-Left`|Hide/show UI (view wallpaper)
Settings|`D-Pad Left/Right`|Adjust value (hold to accelerate on opacity/LED)
Settings|`A`|Edit / open sub-dialog (including Mouse Settings when mouse connected)
Settings|`B`|Save settings to `/n64cart.cfg` and return
Settings|`Z`|Cancel and exit without saving
Image Viewer|`A` / `Start`|Options (*Set as Background*)
Image Viewer|`C-Left` / `Z`|Toggle bottom hint bar
Image Viewer|`B`|Return to browser
Text Viewer|`D-Pad Up/Down`, `L` / `R`|Scroll line / page
Text Viewer|`B` / `A`|Close viewer
Text Editor|`Arrows`, `Shift+Arrows`, `Ctrl+A`|Move cursor, select text, select all
Text Editor|`Ctrl+C` / `Ctrl+X` / `Ctrl+V`|Copy, cut (selection or current line), paste
Text Editor|`Ctrl+Z` / `Ctrl+Y`|Undo / Redo (up to 64 edit steps)
Text Editor|`Ctrl+Left/Right`, `Ctrl+Up/Down`|Line start/end, page up/down (hold `Shift` to extend selection)
Text Editor|`Enter`, `Tab`, `Backspace`, `Ctrl+D`, `Ctrl+K`|Newline, spaces, delete left/right, cut line
Text Editor|`Ctrl+S` / `F2`, `Esc` / `Ctrl+Q`, `F1`|Save file, exit (prompts if modified), help
Cheats|`A` / `C-Right` / `Space` / `Left Click`|Toggle cheat on/off
Cheats|`Start`|Launch ROM with currently toggled cheats
Cheats|`C-Down` / `Tab` / `F2` / `Right Click`|Cheat actions (Add, View, Delete, All On/Off, Save, Edit `.cht`)
Cheats|`C-Up` / `F1`|Show Cheats Help & supported code types
Cheats|`B` / `Z`|Return (prompts to save modified defaults)
Autoboot|`B`|Cancel autoboot and open manager
Autoboot|`A`|Launch autoboot ROM immediately
Randnet Keyboard|`Arrows` / `Ctrl+Up,Down`|Navigate / Page up, down (any port)
Randnet Keyboard|`Enter` / `Esc`, `Backspace`|Open / Back (Cancel)
Randnet Keyboard|`Space` / `Ctrl+A`|Mark item / Select all
Randnet Keyboard|`Ctrl+C` / `Ctrl+X` / `Ctrl+V`|Copy / Cut (Move) / Paste
Randnet Keyboard|`Ctrl+D` / `F8`|Delete selected item(s)
Randnet Keyboard|`Tab` / `F2`, `F1`, `F10`, `F5`|Context menu, Help, Settings, Hide UI
N64 Mouse|`Left Click` / `Double Click`|Select item, click footer buttons & `< >` arrows, drag sliders / Open or run (any port)
N64 Mouse|`Right Click`|Context menu (on item or empty list area) / Back / Cancel
N64 Mouse|`Middle Click` / `Wheel`|Mark / unmark item in browser / Scroll lists and adjust values

### Configuration

Settings are stored in `/n64cart.cfg` on the cartridge flash (created automatically when saving from Settings, or editable on a PC and uploaded via `usb-romfs` / `ROMFS Manager`):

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

Key|Values|Description
---|------|-----------
`default_save`|`sram256k`, `sram768k`, `sram1m`, `fram1m`, `eep4k`, `eep16k`, `none`|Fallback save type for ROMs without a known save type (default: `sram256k`)
`background`|Path, empty, or `none`|Wallpaper image path; empty uses `/background.jpg` if present, `none` disables wallpaper
`autoboot`|Path or empty|ROM path to boot automatically on power-on
`autoboot_delay_ms`|`500`–`5000`|Autoboot cancel countdown in milliseconds (default: `1500`)
`resolution`|`auto`, `640x480`, `320x240`|UI resolution (`auto` selects `640x480` with Expansion Pak and `320x240` on 4 MB systems)
`ui_opacity`|`0`–`100`|UI window background opacity in percent (default: `70`)
`led_r`, `led_g`, `led_b`|`0`–`100`|Cartridge RGB LED channel brightness in percent (default: `0`)
`mouse_speed`|`1`–`10`|N64 mouse pointer speed from `0.125×` to `1.5×` (default: `5` = `0.5×`)
`mouse_wheel`|`1`–`10`|N64 mouse scroll wheel sensitivity / repeat rate (default: `5`)
`screensaver_min`|`0` (`off`), `1`, `3`, `5`, `10`, `15`, `30`|Idle timeout in minutes before turning off display output (default: `0` / Off)
`screensaver_mode`|`signal_off`, `black`|`signal_off` disables VI sync so monitors/TVs enter standby; `black` blanks the frame while keeping video sync (default: `signal_off`)
`protect_files`|`0`, `1`|When `1`, disables creating, renaming, and deleting files/folders and menu config changes (default: `0`)
`settings_pin`|4 digits or empty|Optional 4-digit PIN required to open Settings; when set, `/n64cart.cfg` is hidden in the on-console browser, while remaining accessible from a PC over USB to view or clear the PIN if forgotten (default: empty)
`rom_opt`|`<path>\|<save>\|<tv>`|Optional per-ROM override lines (repeatable, up to 32 entries) setting Save Type (`auto`, `none`, `sram256k`, `sram768k`, `sram1m`, `fram1m`, `eep4k`, `eep16k`) and TV Mode (`auto`, `ntsc`, `pal`, `mpal`) for a specific ROM path

### Cheats (GameShark)

`n64cart-manager` includes a built-in GameShark boot patcher and runtime MIPS code engine for commercial N64 ROMs (CIC-6101, 6102, 6103, 6105, and 6106 IPL3, supporting both 4 MB and 8 MB Expansion Pak consoles).

Cheat files are plain-text `.cht` files stored under `/cheats/` on the cartridge flash. When opening **Cheats...** (from a ROM's context menu or **ROM Options...**) or launching an N64 ROM directly with `A`, the manager searches in order:

1. `/cheats/<rom-filename-without-ext>.cht`
2. `/cheats/<GameID>.cht` (e.g. `/cheats/NSME.cht` for Super Mario 64 USA)
3. `/cheats/<GameID3>.cht` (region-independent 3-character ID, e.g. `/cheats/NSM.cht`)

Prefix a cheat section name with `*` (or `+`) to enable it by default whenever the ROM is launched normally with `A`. Both bracketed (`[Cheat Name]`) and EverDrive64-style plain headings are supported:

```ini
[*Infinite Lives]
8033B21D 0063

[Moon Jump (Hold L)]
D033AFA1 0020
8133B17C 4200
```

Supported GameShark code types:

- **In-game writes:** `80` / `A0` (8-bit cached/uncached), `81` / `A1` (16-bit cached/uncached)
- **Conditionals:** `D0` / `D1` (8/16-bit equal), `D2` / `D3` (8/16-bit not-equal)
- **Repeaters / Patch codes:** `5000CCII VVVV` followed by an `80`/`81`/`A0`/`A1` write
- **Boot-time codes:** `F0` / `F1` (one-shot 8/16-bit write before game start with cache sync), `EE` (disable Expansion Pak / force 4 MB `osMemSize`), `FF` (override permanent runtime code engine address)

From the on-console **Cheats** screen you can toggle cheats, launch immediately (`Start`), save default-enabled states back to `/cheats/`, add new cheats using the on-screen or Randnet keyboard, view full hex code lines, delete entries, or edit the `.cht` file directly in the built-in text editor (when a Randnet keyboard is connected). If only boot-time (`F0`/`F1`/`EE`) cheats are active, the runtime exception hook is skipped completely for zero in-game overhead.

### Emulators

`n64cart-manager` can launch 8-bit and 16-bit console ROMs directly through N64 emulator binaries placed in `/emuls/` on the cartridge flash. Each game ROM is mapped at offset `0x200000` in the cartridge address space, and battery saves are persisted under `/saves/<emulator>-<rom-name>.*` on console Reset.

System|Extensions|Emulator ROM in `/emuls/`|Save Type|Notes
------|----------|-------------------------|---------|-----
NES|`.nes`|`neon64bu.rom`|768 Kbit SRAM (96 KB)|Neon64
SNES|`.sfc`, `.smc`|`sodium64.z64`|256 Kbit SRAM (32 KB)|Headerless ROMs only (512-byte copier headers are rejected); recommended build: [pdaxrom/sodium64 (`n64cart_fixes`)](https://github.com/pdaxrom/sodium64/tree/n64cart_fixes)
Game Boy / Color|`.gb`, `.gbc`|`gb.v64` / `gbc.v64`|1 Mbit FlashRAM (128 KB)|GB64 v3.2; falls back between `gb.v64` and `gbc.v64` automatically
Master System / Game Gear / SG-1000|`.sms`, `.gg`, `.sg`|`smsPlus64.z64`|256 Kbit SRAM (32 KB) for SMS/GG, None for SG-1000|Recommended build: [pdaxrom/smsplus64 (`n64cart_fixes`)](https://github.com/pdaxrom/smsplus64/tree/n64cart_fixes) with native N64cart ROMFS & SRAM support

## Cartridge utility

The utility formats cartridge memory and reads and writes files. Use it to upload ROMs or change the background image.

### Build

For Linux and macOS, install the libusb development files. From the repository root:

```sh
cd utils
make
```

To build for Windows, install the MinGW toolchain. From the repository root:

```sh
cd utils
make SYSTEM=Windows
```

### How to use

Run the following commands from the `utils` directory. Before using a new cartridge, format it and upload ROM Manager:

```sh
./usb-romfs format
./usb-romfs push ../rom/n64cart-manager.z64
```

Upload a ROM, for example:

```sh
./usb-romfs push game.z64
```

To set the default background image over USB (you can also select any uploaded image directly inside ROM Manager via the context menu or image viewer):

```sh
./usb-romfs push picture.jpg background.jpg
```

Available commands (angle brackets indicate placeholders; square brackets indicate optional arguments):

```text
./usb-romfs help
./usb-romfs bootloader
./usb-romfs reboot
./usb-romfs format
./usb-romfs list [-h] [path]
./usb-romfs delete <remote path>
./usb-romfs mkdir <remote path>
./usb-romfs rmdir <remote path>
./usb-romfs rename <source> <destination> [--create-dirs]
./usb-romfs push [--fix-rom] [--fix-pi-bus-speed[=12..FF]] <local filename> [<remote path>]
./usb-romfs pull <remote path> [<local filename>]
./usb-romfs free
./usb-romfs rtc [sync|get]
```

### Remote access to the cartridge

If your computer cannot connect to the cartridge directly, you can access it through a USB-connected proxy computer. This is useful for older systems without USB, such as an SGI Indy. Build the remote-access utilities from the `utils` directory:

```sh
make remote
```

If the client and proxy use different architectures or operating systems, cross-compile `remote-romfs` for the client by specifying the compiler:

```sh
make CC="mips-sgi-irix6o32-gcc" remote-romfs
```

Copy `remote-romfs` to the client. On the proxy computer, connect the cartridge via USB and start the proxy:

```sh
./proxy-romfs
```

On the client, `remote-romfs` takes the same commands as `usb-romfs`. Add the proxy's IP address before the command:

```text
./remote-romfs <proxy IP address> <command ...>
```

[Photos of remote access from an SGI Indy](#remote-access-from-an-sgi-indy)

## ROMFS Manager

[ROMFS Manager](utils/romfs-gui) is a desktop application built with Qt. You can use it to browse, upload, and download files on N64cart over USB or through a remote proxy.

<img src="pics/romfs-manager.png" width="480" />

## Total cartridge cost (32 MB version)

The following is an example cost breakdown for the 32 MB version. Shipping can
cost more than the components when ordering only one or two of each item.
Larger orders may qualify for free shipping.

Seller|Delivery cost|Components
------|-------------|---
[Chicago Electronic Distributors](https://chicagodist.com/)|$6-$11|RP2040
[Arrow](https://www.arrow.com/)|Free for orders > $50|SPI flash, resistors, capacitors, etc.
[JLCPCB](https://jlcpcb.com/)|$22.40|PCB

In this example, five PCBs cost $2 for the first PCB design in an order, or $4 for each additional design.

The most expensive components:

Component|Quantity|Price
---------|---|-----
RP2040|1|$1
W25Q256JVEIQ|1|$4.24
ABLS-12.000MHZ-B4-T|1|$0.26
UJ2-MIBH-G-SMT-TR|1|$0.45
LDI1117-3.3U|1|$0.34
BAT60AE6327HTSA1|2|$0.93

The remaining components (LEDs, resistors, and capacitors) came from existing stock and cost less than $1 in total.

The estimated total cost of the PCB and components is approximately $9, excluding shipping.

## Photos of version 2

<img src="pics/jlpcb-order.png" width="480" />

<img src="pics/IMG_20220826_213224.jpg" width="480" />

<img src="pics/IMG_20220826_213239.jpg" width="480" />

<img src="pics/IMG_20220826_213410.jpg" width="480" />

<img src="pics/IMG_20220826_213738.jpg" width="480" />

<img src="pics/IMG_20220826_213840.jpg" width="480" />

<img src="pics/IMG_20220826_213833.jpg" width="480" />

<img src="pics/IMG_20240225_124908.jpg" width="480" />

## Bill of materials for version 3

Part|Value|Device|Package
----|-----|------|-------
C1|100n|C-EUC0402|C0402
C2|100n|C-EUC0402|C0402
C3|100n|C-EUC0402|C0402
C4|100n|C-EUC0603|C0603
C5|100n|C-EUC0402|C0402
C6|100n|C-EUC0402|C0402
C7|100n|C-EUC0603|C0603
C8|100n|C-EUC0402|C0402
C9|100n|C-EUC0402|C0402
C10|1uF|C-EUC0402|C0402
C11|100n|C-EUC0402|C0402
C12|100n|C-EUC0402|C0402
C13|1uF|C-EUC0402|C0402
C14|100n|C-EUC0402|C0402
C15|27pF|C-EUC0402|C0402
C16|27pF|C-EUC0402|C0402
C22|10u|C-EUC0805|C0805
D1|SL02-GS08|SL02-GS08|SOD-123
D2|GREEN|LED0603|0603
D3|RED|LED0603|0603
IC1|RP2040-QFN56|RP2040-QFN56|QFN-56
LED3|XL-5050RGBC-WS2812B|XL-5050RGBC-WS2812B|XL5050RGBCWS2812B
Q1|BSS84|BSS84|SOT23
R1|1K|R-EU_R0603|R0603
R2|1K|R-EU_R0402|R0402
R3|1K|R-EU_R0402|R0402
R4|27|R-EU_R0402|R0402
R5|27|R-EU_R0402|R0402
R12|1K|R-EU_R0603|R0603
S1||10-XX|B3F-10XX
U$1|LDI1117-3.3U|LDI1117-3.3U|LDI1117-3.3U
U2||USB|USB-MICRO-SMD
U4|MX66L1G45GMI-08G|MX66L1G45GMI-08G|SOP_16
XTAL1|ABLS-12.000MHZ-B4-T|ABLS-12.000MHZ-B4-T|XTAL_ABLS_ABR

## Photos of version 3

<img src="pics/IMG_20240805_201003.jpg" width="480" />

<img src="pics/IMG_20240806_203455.jpg" width="480" />

<img src="pics/IMG_20240806_203527.jpg" width="480" />

<img src="pics/IMG_20240811_110152.jpg" width="480" />

## Remote access from an SGI Indy

<img src="pics/20250705_142513.jpg" width="480" />

<img src="pics/20250705_150633.jpg" width="480" />

<img src="pics/20250705_150648.jpg" width="480" />
