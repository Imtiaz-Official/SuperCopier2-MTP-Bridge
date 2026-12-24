# SuperCopier2 MTP Bridge

A Windows bridge that lets **SuperCopier 2.2 beta** (and **Ultracopier** via Catchcopy fallback) intercept and copy files from Android phones over MTP/USB cleanly, without falling back to the built-in Windows Explorer file copy dialog.

## Why This Exists

On Windows, browsing a phone under **This PC** uses the Windows Portable Devices (WPD) shell namespace (`::{20D04FE0-...}\SID-{...}`), which does not expose real Win32 filesystem paths. Because SuperCopier2 and Ultracopier require filesystem paths, copying or dragging files directly from MTP falls back to Windows Explorer—and Windows WPD itself often stalls on files larger than 4 GB or omits unindexed media files.

This project solves both problems:

1. **Virtual Drive Mount (`M:\` via WinFsp)** (`src/mtp_drive.cpp`): Mounts the connected Android device's storage as a local WinFsp drive letter (`M:` by default) using `AlwaysUseDoubleBuffering` so SuperCopier2's `FILE_FLAG_NO_BUFFERING` reads work reliably.
2. **ADB Sync Primary + WPD Fallback** (`src/adb_backend.h`, `src/mtp_drive.cpp`):
   - **ADB Sync (`127.0.0.1:5037`)**: Uses ADB `LIS2`/`STA2`/`RECV`/`SEND` protocol directly when USB debugging is enabled, supporting 64-bit file sizes (>4 GB), complete `/sdcard` directory listings, and a 16 MB background prefetch ring buffer (`RecvStream`) to keep USB transfers pipelined.
   - **WPD Fallback**: Falls back to `IPortableDevice` when no ADB device is attached.
3. **Explorer `Ctrl+V` Hook + SuperCopier2 IPC** (`src/mtp_drive.cpp`, `src/sc2_ipc.h`, `src/mtp_shell_map.h`):
   - Intercepts `Ctrl+V` in Windows Explorer (`WH_KEYBOARD_LL`) when clipboard files or the active Explorer tab (`IShellWindows`) points to a WPD phone path or `M:\`.
   - Maps WPD shell items (`SID-{...}`) to `M:\...` paths and submits transfers directly to SuperCopier2's shared-memory IPC (`SuperCopier2 API` mutex/file-mapping/events), or falls back to Ultracopier's Catchcopy named pipe.
4. **Patched 64-bit Drag-and-Drop Shell Extension** (`shell-ext/`):
   - Builds `SC2ShellExt64_mtp.dll`, a MinGW-64 port of the Catchcopy drag-and-drop shell extension that maps WPD items to `M:\...` and hands drag-and-drop copies/moves off to SuperCopier2 (with Catchcopy fallback).

## Repository Layout

```text
├── build.ps1                  # Compiles dist\mtp_drive.exe and dist\SC2ShellExt64_mtp.dll
├── install.ps1                # Registers per-user COM DragDropHandler & startup Run entry
├── uninstall.ps1              # Stops mtp_drive.exe and removes per-user registry entries
├── src/
│   ├── mtp_drive.cpp          # WinFsp virtual drive, WPD fallback, Ctrl+V hook & tray/background loop
│   ├── adb_backend.h          # ADB TCP client (LIS2/STA2/RECV/SEND) + 16 MB prefetch ring buffer
│   ├── mtp_shell_map.h        # Maps Windows Explorer WPD IShellItem paths to M:\...
│   └── sc2_ipc.h              # SuperCopier2 shared-memory IPC client
├── shell-ext/                 # 64-bit Explorer DragDropHandler (SC2ShellExt64_mtp.dll)
└── third_party/winfsp/        # WinFsp C/C++ headers and GPLv3 license
```

## Prerequisites

- **OS**: Windows 10 / 11 (x64)
- **Runtime**: [WinFsp](https://github.com/winfsp/winfsp) installed (`winfsp-x64.dll` loaded dynamically at runtime)
- **Toolchain (to build from source)**: MSYS2 with `mingw-w64-ucrt-x86_64-gcc` (`C:\msys64\ucrt64\bin\g++.exe`)
- **Optional (recommended for fast >4 GB transfers)**: Android USB Debugging enabled + ADB (`C:\adb\adb.exe` or `adb.exe` on `PATH` running on `127.0.0.1:5037`)
- **Copy Handler**: **SuperCopier 2.2 beta** (or **Ultracopier**) running in the user session

## Build

```powershell
.\build.ps1
```

If MSYS2 UCRT64 is installed in another directory, pass `-MingwBin`:

```powershell
.\build.ps1 -MingwBin "D:\msys64\ucrt64\bin"
```

Outputs:
- `dist\mtp_drive.exe` (silent Windows GUI subsystem, `-mwindows`)
- `dist\SC2ShellExt64_mtp.dll`

## Install & Run

Register the shell extension and add `mtp_drive.exe` to per-user Windows startup (`HKCU:\Software\Microsoft\Windows\CurrentVersion\Run`), and optionally launch it immediately:

```powershell
.\install.ps1 -LaunchNow
```

To use a different drive letter (default `M:`):

```powershell
.\install.ps1 -MountPoint "N:" -LaunchNow
```

> **Note:** After registering `SC2ShellExt64_mtp.dll` for the first time, Explorer loads the drag-and-drop handler immediately on new drag operations (or after restarting `explorer.exe` if an older copy was loaded).

## Uninstall

Stops `mtp_drive.exe`, removes the startup entry, and unregisters the per-user COM `DragDropHandlers`:

```powershell
.\uninstall.ps1
```

## Third-Party Attributions & License

- **WinFsp - Windows File System Proxy**, Copyright (C) Bill Zissimopoulos ([https://github.com/winfsp/winfsp](https://github.com/winfsp/winfsp)), licensed under **GPLv3** (see [`third_party/winfsp/LICENSE.txt`](third_party/winfsp/LICENSE.txt)).
- **Catchcopy Windows Explorer Shell Extension** (`shell-ext/`), originally by `alphaonex86` (GPLv3), adapted for 64-bit MinGW, WPD-to-`M:\` mapping, and SuperCopier2 IPC.
- **SuperCopier2 IPC Protocol** (`src/sc2_ipc.h`), compatible with SuperCopier2 (`SFX TeAm` / `gligli`, GPL).

Because this project builds on GPLv3 components (WinFsp and Catchcopy), this repository is distributed under the **GNU General Public License v3.0 (GPLv3)**.
