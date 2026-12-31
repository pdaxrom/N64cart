# 8-bit & 16-bit Emulators on N64cart

`n64cart-manager` can launch 8-bit and 16-bit console ROMs directly on real N64 hardware using N64 emulator cores placed in `/emuls/` on the cartridge flash.

## Table of Contents

- [Supported Emulators Overview](#supported-emulators-overview)
- [How It Works](#how-it-works)
- [Quick Setup](#quick-setup)
- [Modified Emulators (N64cart Forks)](#modified-emulators-n64cart-forks)
  - [SNES — Sodium64](#snes--sodium64)
  - [Master System / Game Gear / SG-1000 — SMSPlus64](#master-system--game-gear--sg-1000--smsplus64)
- [Unmodified Emulators (Work Out of the Box)](#unmodified-emulators-work-out-of-the-box)
  - [NES — Neon64 v2](#nes--neon64-v2)
  - [Game Boy / Game Boy Color — GB64](#game-boy--game-boy-color--gb64)
- [Troubleshooting](#troubleshooting)

---

## Supported Emulators Overview

| System | Game Extensions | Emulator Path on Flash | Build Type | Source / Download | Save Type |
|---|---|---|---|---|---|
| **NES** | `.nes` | `/emuls/neon64bu.rom` | **Unmodified** | [hcs64/neon64v2](https://github.com/hcs64/neon64v2) ([Releases](https://github.com/hcs64/neon64v2/releases)) | 768 Kbit SRAM (96 KB) |
| **SNES** | `.sfc`, `.smc` | `/emuls/sodium64.z64` | **Modified for N64cart** | [pdaxrom/sodium64 (`n64cart_fixes`)](https://github.com/pdaxrom/sodium64/tree/n64cart_fixes) | 256 Kbit SRAM (32 KB) |
| **Game Boy / Color** | `.gb`, `.gbc` | `/emuls/gb.v64`, `/emuls/gbc.v64` | **Unmodified** | [lambertjamesd/gb64](https://github.com/lambertjamesd/gb64) ([Web Wrapper](https://lambertjamesd.github.io/gb64/romwrapper/romwrapper.html)) | 1 Mbit FlashRAM (128 KB) |
| **SMS / Game Gear / SG-1000** | `.sms`, `.gg`, `.sg` | `/emuls/smsPlus64.z64` | **Modified for N64cart** | [pdaxrom/smsplus64 (`n64cart_fixes`)](https://github.com/pdaxrom/smsplus64/tree/n64cart_fixes) | 256 Kbit SRAM (32 KB) for SMS/GG; None for SG-1000 |

---

## How It Works

1. **ROM mapping:** When you select an 8-bit/16-bit game ROM in `n64cart-manager`, the manager loads the matching emulator binary from `/emuls/` at PI address offset `0x000000` and maps the game ROM into the cartridge PI address space at offset `0x200000`.
2. **Byte order requirement:** Every emulator binary placed in `/emuls/` **must be in big-endian `.z64` byte order (`80 37 12 40`)**, even when the expected filename ends in `.v64` (`gb.v64`, `gbc.v64`) or `.rom` (`neon64bu.rom`). If your file is byte-swapped (`.v64`, `37 80 ...`) or little-endian (`.n64`, `40 12 37 80`), upload it with `usb-romfs push --fix-rom` or enable **Fix ROM byte order** in **ROMFS Manager**.
3. **Automatic battery saves:** Before launch, `n64cart-manager` loads the save file from `/saves/<emulator-stem>-<rom-stem>.<ext>` into cartridge SRAM/FlashRAM. When you finish playing, **press the N64 Reset button** — the manager detects the warm reset, compares the MD5 checksum of save RAM, and writes updated saves back to flash automatically.
   > **Important:** Always press **Reset** and wait for `n64cart-manager` to finish saving before switching off console power.
4. **Per-ROM TV Mode:** Press `Start` on any emulated game ROM and open **ROM Options** to override TV Mode (`Auto` / `NTSC` / `PAL` / `MPAL`) if needed. (GameShark cheats apply to native N64 ROMs only.)

---

## Quick Setup

### Directory layout on cartridge flash

```text
/n64cart-manager.z64
/emuls/
  neon64bu.rom       # NES (Neon64 v2)
  sodium64.z64       # SNES (pdaxrom/sodium64 n64cart_fixes)
  gb.v64             # Game Boy (GB64 v3.2, big-endian .z64 byte order)
  gbc.v64            # Game Boy Color (GB64 v3.2, big-endian .z64 byte order)
  smsPlus64.z64      # SMS / Game Gear / SG-1000 (pdaxrom/smsplus64 n64cart_fixes)
/nes/
  ...                # .nes ROMs
/snes/
  ...                # Headerless .sfc / .smc ROMs
/gb/
  ...                # .gb / .gbc ROMs
/sms/
  ...                # .sms / .gg / .sg ROMs
/saves/
  ...                # Created automatically on Reset
```

Game ROMs can be stored in any folder on flash — `n64cart-manager` detects them by extension (`.nes`, `.sfc`, `.smc`, `.gb`, `.gbc`, `.sms`, `.gg`, `.sg`).

### Uploading via `usb-romfs` CLI

```bash
usb-romfs mkdir /emuls
usb-romfs push --fix-rom neon64bu.rom /emuls/neon64bu.rom
usb-romfs push --fix-rom sodium64.z64 /emuls/sodium64.z64
usb-romfs push --fix-rom gb.v64 /emuls/gb.v64
usb-romfs push --fix-rom gbc.v64 /emuls/gbc.v64
usb-romfs push --fix-rom smsPlus64.z64 /emuls/smsPlus64.z64

# Upload game ROMs (do NOT pass --fix-rom for 8-bit/16-bit game ROMs!)
usb-romfs mkdir /nes
usb-romfs push "Super Mario Bros.nes" /nes/
```

> **Note:** Use `--fix-rom` only for N64 binaries (including the emulator cores in `/emuls/`). Do **not** byte-swap 8-bit/16-bit game ROMs (`.nes`, `.sfc`, `.smc`, `.gb`, `.gbc`, `.sms`, `.gg`, `.sg`).

### Uploading via ROMFS Manager GUI

1. Connect your N64cart over USB (or remote proxy).
2. Create an `/emuls` folder and upload the emulator binaries with **Fix ROM** enabled (or already in `.z64` big-endian format).
3. Create folders for your games and upload the game ROMs with **Fix ROM** disabled.
4. Boot the console and press `A` (or double-click with an N64 mouse) on any supported ROM in `n64cart-manager` to launch it directly.

---

## Modified Emulators (N64cart Forks)

These emulators required real-hardware / N64cart-specific fixes and should be built from our `n64cart_fixes` branches rather than upstream.

### SNES — Sodium64

- **N64cart fork:** [pdaxrom/sodium64 (`n64cart_fixes` branch)](https://github.com/pdaxrom/sodium64/tree/n64cart_fixes)
- **Upstream:** [Hydr8gon/sodium64](https://github.com/Hydr8gon/sodium64)
- **Flash path:** `/emuls/sodium64.z64`
- **Extensions:** `.sfc`, `.smc`
- **Save file:** `/saves/sodium64-<rom-name>.sra` (32 KB / 256 Kbit SRAM)

#### Why the modified build is needed

Commit `d2dd2c9` on `n64cart_fixes` fixes real-hardware N64 / warm-reset issues:
- Replaces an `mtc0` inside a branch delay slot in `next_frame` with a synchronous `break` to avoid RSP halt freezes.
- Fixes RDP XBUS command submission (`rdp_send`) so `DP_START` is not written inside a delay slot.
- Implements a clean `reset_interrupt` handler that flushes dirty SRAM and fixes VI / `PRENMI` initialization order so saves persist reliably across warm resets back to `n64cart-manager`.

#### Building

Requires the standard [libdragon](https://github.com/DragonMinded/libdragon) toolchain (`N64_INST` set):

```bash
git clone -b n64cart_fixes https://github.com/pdaxrom/sodium64.git
cd sodium64
make
```

Upload the resulting `sodium64.z64` to `/emuls/sodium64.z64`.

#### Headerless ROMs only

`sodium64` requires **headerless** SNES ROMs. `n64cart-manager` checks file size on launch and rejects ROMs that include a 512-byte copier header (`size % 1024 == 512`) with `"Headered SNES ROM (strip 512B header)!"`.

To strip a 512-byte copier header on macOS/Linux:

```bash
dd if=game.smc of=game.sfc bs=512 skip=1
```

#### Controls

| N64 | SNES |
|---|---|
| `D-Pad` | D-Pad |
| `C-Buttons` | A / B / X / Y |
| `L` / `R` | L / R |
| `A` / `B` | Start / Select |
| `Start` | Emulator Settings |

---

### Master System / Game Gear / SG-1000 — SMSPlus64

- **N64cart fork:** [pdaxrom/smsplus64 (`n64cart_fixes` branch)](https://github.com/pdaxrom/smsplus64/tree/n64cart_fixes)
- **Upstream:** [fhoedemakers/smsplus64](https://github.com/fhoedemakers/smsplus64)
- **Flash path:** `/emuls/smsPlus64.z64`
- **Extensions:** `.sms`, `.gg`, `.sg`
- **Save file:** `/saves/smsPlus64-<rom-name>.sra` (32 KB / 256 Kbit SRAM for `.sms` and `.gg`; none for `.sg`)

#### Why the modified build is needed

Commit `8431ceb` on `n64cart_fixes` adds native N64cart integration:
- Native N64cart ROMFS (`sd:/`) filesystem support so the built-in game browser works directly on N64cart flash.
- Automatic detection of game ROMs injected at PI offset `0x200000` by `n64cart-manager`.
- 32 KB PI SRAM save support compatible with N64cart's warm-reset save flush.

#### Building

Requires the N64cart-adapted [pdaxrom/libdragon (`n64cart_support`)](https://github.com/pdaxrom/libdragon/tree/n64cart_support) toolchain (see [libdragon & Hardware GDB Guide](LIBDRAGON_GDB.md)):

```bash
git clone -b n64cart_fixes https://github.com/pdaxrom/smsplus64.git
cd smsplus64
make
```

Upload the resulting `smsPlus64.z64` to `/emuls/smsPlus64.z64`.

#### Usage notes

- You can launch `.sms`, `.gg`, or `.sg` files directly from `n64cart-manager`, or launch `/emuls/smsPlus64.z64` directly to browse ROMs on flash using SMSPlus64's built-in menu.
- If `/emuls/smsPlus64.z64` is absent, `n64cart-manager` falls back to `/emuls/TotalSMS.z64`, though `smsPlus64.z64` from `pdaxrom/smsplus64` is the recommended and tested core.

---

## Unmodified Emulators (Work Out of the Box)

These emulators work directly on N64cart with no modifications required.

### NES — Neon64 v2

- **Upstream:** [hcs64/neon64v2](https://github.com/hcs64/neon64v2)
- **Downloads:** [hcs64/neon64v2 Releases](https://github.com/hcs64/neon64v2/releases)
- **Flash path:** `/emuls/neon64bu.rom`
- **Extensions:** `.nes` (iNES format)
- **Save file:** `/saves/neon64bu-<rom-name>.sra` (96 KB / 768 Kbit SRAM)

#### Setup & Usage

1. Download the latest release archive from [hcs64/neon64v2 Releases](https://github.com/hcs64/neon64v2/releases) (or build from source) and extract `neon64bu.rom`.
2. Upload it to `/emuls/neon64bu.rom` (using `--fix-rom` to ensure big-endian `.z64` byte order `80 37 12 40`).
3. Upload `.nes` ROMs anywhere on flash and launch them directly from `n64cart-manager`.
4. Press **Reset** on the console when done to save battery-backed NES SRAM to `/saves/neon64bu-<rom-name>.sra`.

---

### Game Boy / Game Boy Color — GB64

- **Upstream:** [lambertjamesd/gb64](https://github.com/lambertjamesd/gb64)
- **Online ROM Wrapper:** [GB64 ROM Wrapper](https://lambertjamesd.github.io/gb64/romwrapper/romwrapper.html)
- **Flash path:** `/emuls/gb.v64` and `/emuls/gbc.v64`
- **Extensions:** `.gb`, `.gbc`
- **Save file:** `/saves/gb-<rom-name>.fla` or `/saves/gbc-<rom-name>.fla` (128 KB / 1 Mbit FlashRAM)

#### Setup & Usage

1. Obtain the GB64 flashcart core ROMs (`gb.v64` and/or `gbc.v64`, e.g. GB64 v3.2 from [lambertjamesd/gb64](https://github.com/lambertjamesd/gb64) or EverDrive-compatible GB64 core packages).
2. Upload them to `/emuls/gb.v64` and `/emuls/gbc.v64` with `--fix-rom` (or **Fix ROM** in ROMFS Manager) so their byte order is big-endian `.z64` (`80 37 12 40`).
   - If you only install one of `gb.v64` or `gbc.v64`, `n64cart-manager` automatically falls back to the available file for both `.gb` and `.gbc` games.
3. Upload `.gb` / `.gbc` ROMs anywhere on flash and launch them directly from `n64cart-manager`.
4. Press **Reset** on the console when done to persist saves to `/saves/gb-<rom-name>.fla` or `/saves/gbc-<rom-name>.fla`.

> **Tip:** As an alternative to dynamic launching from `/emuls/`, you can also wrap an individual `.gb`/`.gbc` game into a standalone `.z64` N64 ROM using the [GB64 Online ROM Wrapper](https://lambertjamesd.github.io/gb64/romwrapper/romwrapper.html) and launch it like a regular N64 ROM.

---

## Troubleshooting

| Error / Symptom | Cause & Fix |
|---|---|
| `Missing emulator ROM in /emuls/!` | The required core file is missing or misnamed in `/emuls/`. Check the exact case-sensitive filename in the [overview table](#supported-emulators-overview) (for example, `smsPlus64.z64` has a capital `P`). |
| `Byte-swapped .v64 (need .z64)` or `Little-endian .n64 (need .z64)` | The emulator binary in `/emuls/` is not in big-endian `.z64` byte order (`80 37 12 40`). Re-upload it using `usb-romfs push --fix-rom` or enable **Fix ROM** in **ROMFS Manager**. |
| `Headered SNES ROM (strip 512B header)!` | Your `.smc`/`.sfc` file has a 512-byte copier header. Strip it with `dd if=in.smc of=out.sfc bs=512 skip=1` and re-upload. |
| `Emulator ROM overlaps addon offset!` | The emulator binary exceeds 2 MB (`0x200000`) and overlaps where the game ROM is mapped. Make sure you uploaded a core binary, not a pre-wrapped game ROM. |
| Saves are lost after turning off the N64 | Saves are written to flash on warm **Reset**. Always press the console **Reset** button and wait for `n64cart-manager` to finish saving before powering off. Also verify **Protect Files** is disabled in Settings. |
