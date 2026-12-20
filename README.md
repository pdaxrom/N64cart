# N64cart - N64 flash cartridge

* [Intro](#intro)
* [Documentation](#documentation)
* [Concept](#concept)
  * [Project files](#project-files)
  * [Features](#features)
  * [Memory mapping](#memory-mapping)
* [PCB](#pcb)
  * [Order notes](#order-notes)
  * [Assembly notes](#assembly-notes)
* [Build firmware](#build-firmware)
* [Build ROM Manager](#build-rom-manager)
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

## Documentation

- **[ROM Manager User Guide](docs/ROM_MANAGER.md)** — complete `n64cart-manager` reference: controls (controller, Randnet keyboard, N64 mouse), file manager, ROM options, GameShark cheats, emulators, Controller Pak manager, image/text viewers & editor, settings, and `/n64cart.cfg`.
- **[libdragon & Hardware GDB Guide](docs/LIBDRAGON_GDB.md)** — building and using the N64cart-adapted [libdragon (`n64cart_support`)](https://github.com/pdaxrom/libdragon/tree/n64cart_support) fork, native hardware & `romfs:/` APIs, UART logging, and live hardware debugging with `mips64-elf-gdb`.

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
- A 115200 8N1 UART port accessible from the N64 with a 4 KB RP2040 SRAM TX ring buffer, quiet mode, and hardware RX -> `N64_INT` interrupt (not available on PicoCart64-lite)
- USB passthrough to the N64
- Automatic NTSC / PAL CIC region switching (one firmware build works on NTSC, PAL, and PAL-M consoles)
- Emulation of 4/16 Kbit EEPROM
- Emulation of 256 Kbit / 768 Kbit / 1 Mbit SRAM (with 32 KB address mirroring in 256 Kbit mode via `SYS_CTRL` `SRAM_256K`)
- Emulation of 1 Mbit FlashRAM (MX29L1100)
- Emulation of Joybus RTC & PI-RTC (auto-synced from host via `usb-romfs` / `ROMFS Manager` or set manually in ROM Manager; persists across warm/watchdog reboots while powered and resets on full power-off)
- On-console [ROM Manager (`n64cart-manager`)](docs/ROM_MANAGER.md) with file manager, GameShark cheats, 8/16-bit emulators, Controller Pak manager, image/text viewers & editor, and gamepad/keyboard/mouse support
- Native [libdragon support & hardware GDB server stub](docs/LIBDRAGON_GDB.md) over UART
- Host USB CLI (`usb-romfs`) and Qt GUI (`ROMFS Manager`) utilities for managing files on flash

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

For `Q1`, a low-`R_DS(on)` logic-level P-MOSFET such as `AO3401A` or `SI2301` (SOT-23, pin-compatible with `BSS84`) is recommended instead of `BSS84` to minimize voltage drop on `+3V3` when the cartridge is powered from the N64 without USB.

### Power & peripheral recommendations

- **Avoid backpowering the console through controller ports:** externally powered USB-to-N64 adapters (e.g., Raspberry Pi Pico keyboard/mouse/gamepad adapters fed from an external 5 V USB Y-cable) remain live when the N64 is switched off. Even if the controller port `3.3V` pin is not wired, a `3.3V` pull-up or active-high `DATA` line can backpower the N64's `+3.3V` rail through PIF input ESD diodes, preventing a clean Power-On Reset and causing failed cold boots when N64cart runs without USB power. Either power the adapter only when the console is on, or isolate it (do not backfeed the port `3.3V` pin and drive `DATA` as true open-drain with its pull-up referenced to the console's own `+3.3V`).
- **Aging console capacitors:** if cold boots without USB are still intermittent on an older N64 even with all external adapters unplugged, check the console's `+3.3V` SMD electrolytic filter capacitors (`C15`/`C16` `220 uF` and the `68 uF` rail caps around RCP/PIF/cartridge slot).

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

For controls, file manager features, GameShark cheats, emulators, Controller Pak tools, settings, and `/n64cart.cfg` options, see the **[ROM Manager User Guide](docs/ROM_MANAGER.md)**.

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
