# N64cart Developer Guide: `libdragon` Support & Hardware GDB Debugging

An N64cart-adapted fork of **libdragon** is maintained at [pdaxrom/libdragon (`n64cart_support` branch)](https://github.com/pdaxrom/libdragon/tree/n64cart_support). It adds native hardware detection, UART logging, LED/RGB LED control, PI-RTC integration, a mountable `romfs:/` filesystem, and a live **GDB Remote Serial Protocol (RSP)** hardware debugging stub over the cartridge UART.

All N64cart hooks perform a safe, read-only probe of `CART_ID` (`0x1FD01030 == "N64C"`), so ROMs built with this fork remain 100% compatible with EverDrive, SummerCart64, 64drive, retail cartridges, and emulators.

## Contents

- [Building the Toolchain, `libdragon`, and `mips64-elf-gdb`](#building-the-toolchain-libdragon-and-mips64-elf-gdb)
- [Native N64cart Hardware & ROMFS API (`<n64cart.h>`)](#native-n64cart-hardware--romfs-api-n64carth)
  - [Hardware Detection, LED, and PI-RTC](#hardware-detection-led-and-pi-rtc)
  - [UART Logging & 4 KB TX Buffer](#uart-logging--4-kb-tx-buffer)
  - [Mounting `romfs:/` in Your ROM](#mounting-romfs-in-your-rom)
  - [Hardware Self-Test Example (`examples/n64carttest`)](#hardware-self-test-example-examplesn64carttest)
- [Hardware GDB Debugging (`n64cart_gdb`)](#hardware-gdb-debugging-n64cart_gdb)
  - [Requirements](#requirements)
  - [Building & Running `examples/gdbtest`](#building--running-examplesgdbtest)
  - [Connecting with `mips64-elf-gdb`](#connecting-with-mips64-elf-gdb)
  - [Interactive Walkthrough](#interactive-walkthrough)
  - [Integrating GDB Into Your Own ROM](#integrating-gdb-into-your-own-rom)
  - [Supported GDB Features](#supported-gdb-features)
  - [Notes & Troubleshooting](#notes--troubleshooting)

---

## Building the Toolchain, `libdragon`, and `mips64-elf-gdb`

1. Clone the N64cart branch of `libdragon`:
   ```sh
   git clone -b n64cart_support https://github.com/pdaxrom/libdragon.git
   cd libdragon
   ```
2. Set `N64_INST` to your toolchain installation prefix (for example `/opt/n64` or `$HOME/Library/n64-toolchain`) and build the MIPS64 GCC toolchain if not already installed:
   ```sh
   export N64_INST=/path/to/n64-toolchain
   ./tools/build-toolchain.sh
   ```
3. Build and install `libdragon` and its tools:
   ```sh
   make -j
   make install
   make tools
   make tools-install
   ```
4. To enable live hardware debugging, also build `mips64-elf-gdb` into `$N64_INST/bin`:
   ```sh
   ./tools/build-gdb.sh
   ```

---

## Native N64cart Hardware & ROMFS API (`<n64cart.h>`)

Include `<libdragon.h>` (which pulls in `<n64cart.h>` when `LIBDRAGON_PREVIEW = 2` is enabled, or include `<n64cart.h>` directly).

### Hardware Detection, LED, and PI-RTC

| Function | Description |
|---|---|
| `bool n64cart_is_present(void)` | Read-only probe of `CART_ID` (`0x1FD01030 == "N64C"`), cached after first call |
| `uint32_t n64cart_get_hw_caps(void)` | Return cached `HW_CAPS` bitmask (`0x1FD01034`) |
| `n64cart_board_t n64cart_get_board(void)` | Return board ID (`V2`, `V3`, `PICO`, `PICO_LITE`, `UNKNOWN`) |
| `const char *n64cart_get_board_name(n64cart_board_t)` | Human-readable board name (`"v2"`, `"v3"`, `"pico"`, `"pico-lite"`) |
| `uint32_t n64cart_get_fw_version(void)` | Firmware version (`0x010D` = v1.13) |
| `uint32_t n64cart_get_fw_hash(void)` | Firmware short git commit hash |
| `uint32_t n64cart_get_fw_size(void)` | Firmware binary size in bytes |
| `bool n64cart_led_set(uint32_t value)` | Set single LED (bit 0 on `v2`/`pico`) or 24-bit `0xRRGGBB` WS2812 RGB LED on `v3` |
| `int n64cart_rtc_get_time(time_t *out)` | Read Unix epoch seconds from PI-RTC (`0x1FD01024`) |
| `int n64cart_rtc_set_time(time_t new_time)` | Write Unix epoch seconds to PI-RTC (`0x1FD01024`) |
| `bool n64cart_flash_get_info(n64cart_flash_info_t *info)` | Probe SPI NOR flash chip JEDEC ID, capacity, and ROMFS start offset |

- **`libcart` integration:** `CART_N64CART` is registered automatically in `libcart`.
- **RTC integration:** `rtc_init()` automatically falls back to `RTC_SOURCE_N64CART` (PI-RTC) on boards without Joybus SI wiring (such as `pico`), and works seamlessly with standard `rtc_get()` / `rtc_set()`.

### UART Logging & 4 KB TX Buffer

N64cart exposes a 115200 8N1 hardware UART on `v2`, `v3`, and `pico`:

- Calling `debug_init_usblog()` automatically falls back to N64cart UART when running on N64cart (or call `debug_init_uartlog()` directly), routing all `debugf()` / `stderr` output to your USB-UART adapter.
- Low-level byte/buffer I/O is available via `n64cart_uart_available()`, `n64cart_uart_rx_ready()`, `n64cart_uart_read_byte()`, `n64cart_uart_write_byte()`, and `n64cart_uart_write()`.
- Firmware builds advertising `CAP_UART_TX_BUF` (`0x00040000`) back `UART_CTRL_TX_FREE` with a **4 KB SRAM ring buffer** in the RP2040 drained by `TXIM` IRQ on Core 0. Bursts up to 4 KB (including `debugf()` logs and full GDB `g` register packets) are accepted at PI bus speed without stalling the N64 CPU on 115200 baud.

### Mounting `romfs:/` in Your ROM

You can mount the cartridge's ROMFS flash filesystem directly into newlib and use standard C/POSIX I/O (`fopen`, `fread`, `fwrite`, `fseek`, `stat`, `unlink`, `mkdir`, `dir_findfirst`, `dir_findnext`):

```c
#include <stdio.h>
#include <libdragon.h>

if (n64cart_romfs_init("romfs:/") == 0) {
    uint32_t free_bytes = n64cart_romfs_free_bytes();
    FILE *f = fopen("romfs:/my_save.bin", "wb");
    if (f) {
        fwrite(buf, 1, sizeof(buf), f);
        fclose(f);
    }
    n64cart_romfs_sync();
    n64cart_romfs_close();
}
```

Additional helpers: `n64cart_romfs_rename(oldpath, newpath)` and `n64cart_romfs_rmdir(path)`.

### Hardware Self-Test Example (`examples/n64carttest`)

Build and upload `examples/n64carttest/n64carttest.z64` to verify hardware detection, `HW_CAPS`, firmware version/hash, `debug_init_usblog()` UART output, Joybus + PI-RTC, SPI flash JEDEC probe, `romfs:/` directory listing, interactive `romfs:/` R/W/rename/unlink test (`A`), LED cycling (`B`), and UART ping (`Z`):

```sh
cd examples/n64carttest
make
```

---

## Hardware GDB Debugging (`n64cart_gdb`)

The built-in **GDB Remote Serial Protocol (RSP)** server stub enables live source-level debugging on real Nintendo 64 hardware over the N64cart UART (115200 8N1).

### Requirements

- **Hardware:** N64cart with UART (`v2`, `v3`, or `pico`) connected to your host PC via a USB-UART adapter.
  - On `v2` / `v3` running firmware with `CAP_UART_IRQ` (`0x00020000`) and `CAP_UART_QUIET` (`0x00010000`), the stub automatically enables **UART quiet mode** (silencing RP2040 firmware prints) and **hardware `CART_INT` (`N64_INT`) RX wake-up** for 0% idle CPU polling overhead.
  - On older firmware or `pico` boards without `N64_INT`, the stub falls back automatically to a lightweight 500 Hz (2 ms) CP0 timer poller.
- **Host debugger:** `mips64-elf-gdb` in `$N64_INST/bin`.
- Close any serial terminal (`screen`, `minicom`, `picocom`, etc.) holding the USB-UART port before launching GDB.

### Building & Running `examples/gdbtest`

```sh
cd examples/gdbtest
make
```

This produces:
- `gdbtest.z64` — upload to the cartridge (e.g. `./usb-romfs push gdbtest.z64`).
- `build/gdbtest.elf` — unstripped ELF with full DWARF debug symbols (`-O0 -g3`) for GDB.

Boot `gdbtest.z64` on the N64. The screen reports the detected stub mode (`irq=CART_INT, quiet=ON` or `irq=timer`).

### Connecting with `mips64-elf-gdb`

From `examples/gdbtest`:

**macOS:**
```sh
"$N64_INST/bin/mips64-elf-gdb" build/gdbtest.elf \
  -ex "set serial baud 115200" \
  -ex "target remote /dev/cu.usbserial-XXXX"
```

**Linux:**
```sh
"$N64_INST/bin/mips64-elf-gdb" build/gdbtest.elf \
  -ex "set serial baud 115200" \
  -ex "target remote /dev/ttyUSB0"
```

**Windows (MSYS2 / MinGW):**
```sh
"$N64_INST/bin/mips64-elf-gdb" build/gdbtest.elf \
  -ex "set serial baud 115200" \
  -ex "target remote COM3"
```

> Always pass `build/<name>.elf` (or run `file build/<name>.elf` inside GDB) so `list`, `bt`, `b <func>`, `watch <var>`, and local variable inspection have symbols and source lines.

### Interactive Walkthrough

`gdbtest.z64` maps three buttons on Controller Port 1:

| Button | Action |
|---|---|
| **A** | Logs via `debugf()` and triggers `n64cart_gdb_breakpoint()` (`break 1`) |
| **B** | Increments `g_watch_target` and logs the new value (tests VR4300 hardware watchpoint) |
| **Z** | Sends a `debugf()` message to the GDB console (`$O` packet) |

Example GDB session:

```gdb
(gdb) monitor info
N64cart board=v3 caps=0x0007FF02 fw=v1.13(...) ram=8MB sw_bp=0/32 watch=off irq=cart_int quiet=on

(gdb) monitor led 00ff00
LED <- 0x00FF00 (ok)
(gdb) monitor led 000000
LED <- 0x000000 (ok)

(gdb) b step_demo_compute
Breakpoint 1 at 0x80010310: file gdbtest.c, line 11.
(gdb) c
Continuing.

Breakpoint 1, step_demo_compute (x=211) at gdbtest.c:11
11          uint32_t a = x * 3u + 1u;
(gdb) n
12          if ((a & 1u) == 0) {
(gdb) p x
$1 = 211
(gdb) delete 1

(gdb) watch g_watch_target
Hardware watchpoint 2: g_watch_target
(gdb) c
Continuing.
# Press [B] on controller 1:
Hardware watchpoint 2: g_watch_target

Old value = 305419896
New value = 305419897
main () at gdbtest.c:57

(gdb) delete 2
(gdb) c
Continuing.
# Press [Z] on controller 1 -> message appears in GDB console.
# Press [A] on controller 1 -> stops in n64cart_gdb_breakpoint(); type `c` to resume.
# Press Ctrl+C in GDB terminal -> interrupts immediately with SIGINT.
(gdb) detach
```

### Integrating GDB Into Your Own ROM

#### 1. Initialize the stub in `main()`

```c
#include <libdragon.h>

int main(void)
{
#ifndef NDEBUG
    /* false: run normally and allow late attach / Ctrl+C at any time
     * true:  halt immediately at startup until GDB connects */
    n64cart_gdb_init(false);
#endif
    ...
}
```

ROMs that do not call `n64cart_gdb_init()` do not link `n64cart_gdb.o` at all.

#### 2. Makefile debug flags

`n64.mk` appends `N64_CFLAGS` (`-O2 -g`) to `CFLAGS`. For unoptimized stepping and full DWARF3 info, append to `N64_CFLAGS` **after** including `n64.mk`:

```makefile
LIBDRAGON_PREVIEW = 2
include $(N64_INST)/include/n64.mk

N64_CFLAGS += -O0 -g3
```

#### 3. GDB Stub API (`<n64cart.h>`)

| Function | Description |
|---|---|
| `bool n64cart_gdb_init(bool wait_for_attach)` | Initialize stub, redirect `debugf()`/`stderr` to `$O` packets, arm `CART_INT` (or 2 ms timer fallback). Breaks immediately if `wait_for_attach` is `true`. |
| `void n64cart_gdb_breakpoint(void)` | Trigger a manual software breakpoint (`break 1`). Continuing advances past it automatically. |
| `bool n64cart_gdb_is_active(void)` | Return `true` if the GDB stub is initialized. |
| `bool n64cart_gdb_is_attached(void)` | Return `true` if a GDB host client is currently connected. |
| `void n64cart_gdb_close(void)` | Clear all breakpoints/watchpoints, restore exception/CART handlers and `UART_CTRL` (`0x0000`), and shut down the stub. |

### Supported GDB Features

- **Protocol:** `QStartNoAckMode+`, `vCont;c;s;C;S`, `swbreak+`, 2047-byte packets, clean `detach` (`D`), and reconnect recovery.
- **Registers (`g`/`G`/`p`/`P`):** all 90 raw 64-bit big-endian registers (`r0`–`r31`, `SR`, `LO`, `HI`, `BadVAddr`, `Cause`, `PC`, `f0`–`f31`, `FCSR`, `FIR`), with callee-saved register edits restored on `eret`.
- **Memory (`m`/`M`/`X`):** safe RDRAM reads/writes with automatic D-cache writeback + I-cache invalidate and fault handling (`E14`); KSEG1 MMIO/ROM reads via 32-bit aligned loads while protecting the stub's own UART FIFO registers (`0xBFD01000`–`0xBFD01007`).
- **Software breakpoints (`Z0`/`z0`):** up to 32 breakpoints in KSEG0 RDRAM, transparently hidden from `m` / `disassemble`.
- **Hardware watchpoint (`Z2`/`Z3`/`Z4`):** 1 VR4300 `WatchLo`/`WatchHi` write, read, or access watchpoint with local effective-address filtering for adjacent 4-byte variables in the same 8-byte `WatchLo` slot and accurate pre-commit `Old value -> New value` reporting.
- **Single-stepping (`s`/`n`/`si`/`ni`):** full MIPS/VR4300 branch & delay-slot target decoding with atomic `SR.IE` masking and CP0 `COUNT`/timer resynchronization.
- **Console output & monitor commands:** `debugf()`/`stderr` encapsulated as `$O` packets; `monitor info`, `monitor led RRGGBB`, `monitor help`.

### Notes & Troubleshooting

- **`VI WARNING: __vblank_interrupt outside of vblank period`:** in debug builds (without `-DNDEBUG`), VI hardware continues scanning at 60 Hz while the CPU is paused in GDB, so occasional warnings after `c` are expected and harmless.
- **Timers across pauses:** CP0 `COUNT` is frozen during interactive pauses and active libdragon timers are resynchronized on resume, preventing `timer_poll()` assertions or stalled `wait_ms()`.
- **Watchpoint limit:** the VR4300 has only one hardware `WatchLo`/`WatchHi` register pair; requesting a second hardware watchpoint returns `E28` (`ENOSPC`).
- **Scope:** breakpoints and single-stepping apply to KSEG0 RDRAM code; ROM/flash writes and RSP microcode debugging are not supported.
