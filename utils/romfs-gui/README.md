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
export VCPKG_ROOT=/Users/sash/Work/vcpkg
```

You can still build against a system `libusb` if you skip the vcpkg toolchain and provide `libusb-1.0` through your package manager.
With the vcpkg toolchain active, manifest mode is enabled automatically, so the first configure downloads and installs declared dependencies.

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
cmake -B build-macos -S . \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_PREFIX_PATH=/Users/sash/Qt/6.12.1/macos \
  -DVCPKG_MANIFEST_INSTALL=OFF
cmake --build build-macos -j$(sysctl -n hw.ncpu)
cmake --build build-macos --target dmg
```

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

When building against a standalone Qt installation (for example `/home/sash/Qt/6.x.y/gcc_64`) and system `libusb-1.0-0-dev`:
```bash
cmake -B build-linux -S . \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/home/sash/Qt/6.11.1/gcc_64 \
  -DVCPKG_MANIFEST_INSTALL=OFF
cmake --build build-linux -j$(nproc)
cmake --build build-linux --target appimage
```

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

### Build steps

```powershell
cd utils\romfs-gui
cmake -B build-win -S . -G "Ninja" `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-mingw-dynamic
cmake --build build-win
```

Notes:
- Windows does not use `pkg-config`; `libusb` is discovered directly from the vcpkg toolchain prefixes.
- Use `x64-mingw-dynamic` with the `Qt ... mingw_64` kit. `x64-windows` is for MSVC builds.
- The first configure installs manifest dependencies automatically unless you pass `-DVCPKG_MANIFEST_INSTALL=OFF`.
Run `cmake --build build-win --target deploy` to execute `windeployqt`/`windeployqt6` and copy `libusb` next to the `.exe`.
Running `windeployqt6.exe` manually deploys Qt runtime only; `libusb-1.0.dll` is copied by the project build/deploy logic.

Use `cmake --build <build-dir> --target romfs-gui_lupdate` if you change strings; `romfs-gui_lrelease` regenerates QM files.

## Running

- macOS: launch `build-macos/ROMFS Manager.app`
- Linux: run `./build-linux/ROMFS\ Manager`
- Windows: run `build-win/ROMFS Manager.exe` or the deployed copy after `--target deploy`

## TODO

- macOS app-menu localization for manual `hy`/`fa` selection is still incomplete. Standard system items such as `About`, `Preferences...`, and `Quit` are owned by AppKit once `QAction::AboutRole` / `PreferencesRole` / `QuitRole` are used, so they can stay in English even when the app UI is switched to Armenian or Persian. Revisit this with either localized bundle resources for macOS app-menu strings or a conditional fallback to regular in-app menu actions for unsupported native locales.
