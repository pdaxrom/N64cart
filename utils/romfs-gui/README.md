# ROMFS Manager GUI

This directory contains the Qt-based ROMFS Manager desktop application. It lets you browse, upload, and download files on the N64cart over USB or the remote proxy.

## Prerequisites

- Qt 6 (Widgets + Network + LinguistTools modules)
- CMake >= 3.16
- A C++17 compiler toolchain
- `libusb-1.0`
- Optional but recommended: [vcpkg](https://github.com/microsoft/vcpkg) for `libusb` on macOS, Linux, and Windows

`utils/romfs-gui/vcpkg.json` declares:
- `libusb`
- host-side `pkgconf` for `pkg-config` based discovery on macOS and Linux
- the manifest used for automatic dependency installation during configure

The project auto-detects `vcpkg` in:
- `VCPKG_ROOT`
- `../../../vcpkg` relative to `utils/romfs-gui`
- `../../../../vcpkg` relative to `utils/romfs-gui`

If your local vcpkg clone lives elsewhere, set:

```bash
export VCPKG_ROOT=/path/to/vcpkg
```

You can still build against a system `libusb` if you skip the vcpkg toolchain (`-DCMAKE_TOOLCHAIN_FILE="" -DVCPKG_MANIFEST_INSTALL=OFF`) and provide `libusb-1.0` through your package manager.
With the vcpkg toolchain active, manifest mode is enabled automatically, so the first configure downloads and installs declared dependencies.

## Release Packaging Targets

All release packaging targets derive the application version from `FIRMWARE_VERSION` in `fw/CMakeLists.txt` (for example `0x0200` -> `2.0`):

| Platform | CMake target | Output artifact |
|----------|--------------|-----------------|
| macOS (`arm64` / `x86_64` / `universal`) | `dmg` | `deploy/ROMFS_Manager-<version>-<arch>.dmg` |
| Linux (`x86_64` / `aarch64`) | `appimage` | `deploy/ROMFS_Manager-<version>-<arch>.AppImage` |
| Linux portable tarball | `deploy` | `deploy/romfs_gui-linux-portable.tar.gz` |
| Windows (`win64-x86_64` / `win64-arm64`) | `zip` | `deploy/ROMFS_Manager-<version>-<arch>.zip` |

## macOS Build

```bash
cd utils/romfs-gui
cmake -B build-macos -S . \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build-macos
```

Notes:
- The app links `libusb` through `pkg-config`; with the vcpkg toolchain that resolves to the vcpkg package.
- If vcpkg builds `libusb` from source, install the required autotools with `brew install autoconf autoconf-archive automake libtool`.
- The CMake project prepends `/opt/homebrew/bin` and `/usr/local/bin` on macOS so Qt Creator can find Homebrew tools even when launched outside a shell.
- The first configure installs manifest dependencies automatically unless you pass `-DVCPKG_MANIFEST_INSTALL=OFF`.
- Run `cmake --build build-macos --target deploy` to execute `macdeployqt`.
- Run `cmake --build build-macos --target dmg` to bundle a standalone compressed `.dmg` (`build-macos/deploy/ROMFS_Manager-<version>-<arch>.dmg`) with `macdeployqt`, bundled `libusb-1.0`, ad-hoc (or custom `CODESIGN_IDENTITY`) codesigning, and an `Applications` symlink.

Example release `arm64` DMG build using standalone Qt and Homebrew `libusb`:
```bash
cmake -B build-macos -S . -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x.y/macos \
  -DCMAKE_TOOLCHAIN_FILE="" \
  -DVCPKG_MANIFEST_INSTALL=OFF
cmake --build build-macos -j$(sysctl -n hw.ncpu)
cmake --build build-macos --target dmg
```

For single-architecture builds (`arm64` or `x86_64`), the `dmg` script automatically strips unused slices from universal Qt frameworks with `lipo -thin` before codesigning. Set `CODESIGN_IDENTITY` in the environment to sign with a Developer ID instead of the default ad-hoc signature (`-`).

## Linux Build

1. Install Qt and base toolchain, e.g. on Ubuntu:
   ```bash
   sudo apt install qt6-base-dev qt6-tools-dev qt6-tools-dev-tools cmake build-essential
   ```
2. Configure & build:
   ```bash
   cd utils/romfs-gui
   cmake -B build-linux -S . \
     -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
   cmake --build build-linux
   ```
3. Build a portable bundle:
   ```bash
   cmake --build build-linux --target deploy
   ```

The Linux `deploy` target creates:
- `build-linux/deploy/romfs_gui-linux-portable`
- `build-linux/deploy/romfs_gui-linux-portable.tar.gz`

4. Build an AppImage:
   ```bash
   cmake --build build-linux --target appimage
   ```

The Linux `appimage` target packages an `AppDir` with the required Qt 6 libraries, plugins, translations, `libusb-1.0`, desktop entry, and icons, then runs `appimagetool` (auto-downloaded into `build-linux/tools/` if not already installed or set via `APPIMAGETOOL`) to produce:
- `build-linux/deploy/ROMFS_Manager-<version>-<arch>.AppImage`

When building against a standalone Qt installation (`gcc_64` on `x86_64` or `gcc_arm64` on `aarch64`) and system `libusb-1.0-0-dev`:
```bash
cmake -B build-linux -S . \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x.y/gcc_64 \
  -DCMAKE_TOOLCHAIN_FILE="" \
  -DVCPKG_MANIFEST_INSTALL=OFF
cmake --build build-linux -j$(nproc)
cmake --build build-linux --target appimage
```

Notes:
- For broad distribution compatibility (such as Ubuntu 22.04 LTS / `appimage.github.io`, `glibc <= 2.35`), build the AppImage inside an `ubuntu:22.04` container with the Qt SDK mounted read-only.
- On distributions without FUSE2, run the AppImage with `--appimage-extract-and-run`.
- On GNOME/Wayland, the application sets `desktopFileName` to `org.pdaxrom.romfsmanager` to match the bundled `org.pdaxrom.romfsmanager.desktop` when integrated with a desktop launcher (e.g. Gear Lever or AppImageLauncher).

## Windows Build

### Install dependencies

1. Install Visual Studio with Desktop development (or MSVC Build Tools).
2. Install Qt 6.
3. Ensure vcpkg is bootstrapped:
   ```powershell
   $env:VCPKG_ROOT = "C:\path\to\vcpkg"
   cd $env:VCPKG_ROOT
   .\bootstrap-vcpkg.bat
   ```

### Build steps (MinGW 64-bit)

Add Qt, MinGW, CMake, and Ninja to `PATH` (for example from the Qt installer):

```powershell
$env:PATH = "C:\Qt\6.x.y\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;C:\Qt\Tools\CMake\bin;C:\Qt\Tools\Ninja;$env:PATH"
$env:VCPKG_ROOT = "C:\path\to\vcpkg"

cd utils\romfs-gui
cmake -B build-win -S . -G "Ninja" `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.x.y\mingw_64" `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-mingw-dynamic
cmake --build build-win --parallel
cmake --build build-win --target zip
```

Notes:
- Windows does not use `pkg-config`; `libusb` is discovered directly from the vcpkg toolchain prefixes.
- Use `x64-mingw-dynamic` with the `Qt ... mingw_64` kit. `x64-windows` is for MSVC builds.
- The first configure installs manifest dependencies automatically unless you pass `-DVCPKG_MANIFEST_INSTALL=OFF`.
- Run `cmake --build build-win --target deploy` to execute `windeployqt`/`windeployqt6` and copy `libusb-1.0.dll` next to the `.exe`.
- Run `cmake --build build-win --target zip` to stage a standalone folder (with Qt runtime, SVG plugins, MinGW runtime, translations, and `libusb-1.0.dll`) and archive it to `build-win/deploy/ROMFS_Manager-<version>-win64-<arch>.zip`.
- Running `windeployqt6.exe` manually deploys Qt runtime only; `libusb-1.0.dll` is copied by the project build/deploy logic.

Use `cmake --build <build-dir> --target romfs-gui_lupdate` if you change strings; `romfs-gui_lrelease` regenerates QM files.

## Running

- macOS: launch `build-macos/ROMFS Manager.app` or install from `build-macos/deploy/ROMFS_Manager-<version>-<arch>.dmg`
- Linux: run `./build-linux/ROMFS\ Manager` or `./build-linux/deploy/ROMFS_Manager-<version>-<arch>.AppImage`
- Windows: run `build-win/ROMFS Manager.exe`, the deployed copy after `--target deploy`, or extract `build-win/deploy/ROMFS_Manager-<version>-win64-<arch>.zip`

## TODO

- macOS app-menu localization for manual `hy`/`fa` selection is still incomplete. Standard system items such as `About`, `Preferences...`, and `Quit` are owned by AppKit once `QAction::AboutRole` / `PreferencesRole` / `QuitRole` are used, so they can stay in English even when the app UI is switched to Armenian or Persian. Revisit this with either localized bundle resources for macOS app-menu strings or a conditional fallback to regular in-app menu actions for unsupported native locales.
