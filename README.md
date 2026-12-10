# FolderMenu

Brings back the Windows 7 "taskbar toolbar": pin a folder to the Windows 11
taskbar, click it, and get a popup menu of the folder's contents instead of an
Explorer window.

It does not hook or patch Explorer or the taskbar. A pinned shortcut simply runs
`FolderMenu.exe "C:\Some\Folder"`, which shows a menu at the click position.

## Install

Download `FolderMenu-Setup-x.y.z.exe` from the
[latest release](https://github.com/kosherplay-betatester/Folder_Menu/releases/latest)
and run it. It installs for the current user only (no administrator rights),
into `%LOCALAPPDATA%\Programs\FolderMenu`, and can start FolderMenu when you
sign in. Uninstall from **Settings → Apps → Installed apps**.

The installer is not code-signed, so Windows SmartScreen may show "Windows
protected your PC": **More info → Run anyway**.

Prefer no installer? The release also has a zip with just `FolderMenu.exe`;
put it in any folder you can write to and double-click it.

## Status

| Step | What | State |
|------|------|-------|
| 1 | Resident + stub, timing log | done |
| 2 | Shell icons, resolved on a background thread | done |
| 3 | Cascading submenus | done |
| 3 | Hover prefetch, listing cache with change watchers, time limit for slow network folders | not yet |
| 4 | Explorer context menu on right-click | not yet |
| 5 | Dark mode | not yet |
| 6 | Settings window, folder list, per-folder taskbar buttons, start-at-sign-in, tray icon | done |

## Build

Needs CMake and Visual Studio 2022 (or the Build Tools) with the C++ workload.

```
build.bat
```

Result: `bin\FolderMenu.exe` — one portable file, static CRT, no installer.
`build.bat` first asks a running resident instance to quit, because it locks the exe.

`make-installer.bat` builds the exe and then the installer
(`dist\FolderMenu-Setup-<version>.exe`); it needs
[Inno Setup 6](https://jrsoftware.org/isinfo.php). The version number comes from
the exe's version resource (`res\FolderMenu.rc`).

## Use

1. Double-click `FolderMenu.exe`. It starts in the background, puts an icon in
   the tray (Windows 11 may keep it behind the **^** arrow; drag it out to keep
   it visible) and opens the settings window.
2. Click **Add folder…** for every folder you want in the menu. **Move up** /
   **Move down** set the order.
3. Click the tray icon: the menu opens.

What the menu shows depends on how many folders are in the list:

- **One folder** — its contents, directly.
- **Several folders** — one item per folder; each opens as a submenu.

In the menu: left-click (or Enter) opens the item, a subfolder opens as a
submenu, "Open this folder" opens the folder in Explorer. Folders come first,
names are in natural order (`Report 2` before `Report 10`), hidden files are
left out, and shortcuts are shown by name without `.lnk` / `.url`.

Right-click the tray icon for **Settings…** and **Exit**. After Exit, the next
click on a pinned button still works (a little slower) and starts the
background instance again.

### Put it on the taskbar

In the settings window, under **Taskbar buttons**:

1. **Shortcut for the whole menu**, or select a folder in the list and
   **Shortcut for the selected folder only**.
2. Want another icon? Select the shortcut, **Change icon…** — before pinning.
3. An Explorer window opens with the new shortcut selected. Right-click it →
   **Show more options** → **Pin to taskbar**. (Windows 11 does not let
   programs pin themselves.)

Every shortcut gets its own identity (AppUserModelID), so each one is a
separate taskbar button with its own icon. The shortcuts live in
`%APPDATA%\Microsoft\Windows\Start Menu\Programs\FolderMenu`; **Delete** moves
one to the Recycle Bin.

### Command line

```
FolderMenu.exe                     start in the background and open the settings window
FolderMenu.exe /menu               show the main menu (the folders from the settings)
FolderMenu.exe "C:\Some\Folder"    show that folder as a menu
FolderMenu.exe /resident           only stay loaded in the background
FolderMenu.exe /quit               stop the background instance
```

Menus open at the mouse position.

## Settings

Everything is in the settings window and applies immediately. It is stored in
`FolderMenu.ini` next to the exe (so the exe must be in a folder you can write
to). "Start FolderMenu when I sign in" is a value under
`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.

```ini
[Settings]
ShowHidden=0        ; 1 = also list hidden files
MaxItems=500        ; longer folders end with "More… (open folder)"
FoldersFirst=1
ShowExtensions=1    ; 0 = hide file extensions
TrayIcon=1          ; 0 = no tray icon (use a pinned shortcut instead)

[Folders]           ; the folders of the main menu, in order
Count=2
1=C:\Tools
2=D:\Projects
```

## How it stays fast

- **Resident + stub.** The pinned shortcut starts a tiny stub that imports only
  `kernel32`, `user32` and `gdi32`. It finds the resident instance, hands over
  the folder path and mouse position with `WM_COPYDATA`, and exits. `shell32`,
  `ole32` and `shlwapi` are delay-loaded and never enter the stub.
- **No resident?** The stub shows the menu itself (and starts a resident for
  next time). If the resident does not answer within 200 ms, same thing.
- **Folders are read with `FindFirstFileExW`** (basic info, large fetch), not
  through the shell. A capped folder is only partially sorted.
- **Icons never delay the menu.** They come from the system image list. The menu
  thread only reads a cache; anything not cached is resolved by one worker
  thread and swapped in while the menu is already open. File types that have one
  icon per extension are resolved without touching the disk and cached per
  extension; `.exe`, shortcuts and similar are cached per file.
- **Submenus are read when they open.** A subfolder costs nothing until you
  point at it.
- **The settings window is a separate process** (the same exe), so its dialog,
  COM and registry code never load into the menu path.

## Measured timings

Machine: Windows 11 Pro 26200, 2560×1440 at 150 % scaling, with Bitdefender and
RivaTuner injecting DLLs into every process. Measured with
`tools\bench.ps1` (12 runs each, median).

"Click to menu" = from the creation of the stub process (`GetProcessTimes`) to
the menu being painted and idle. The time Explorer needs before it starts the
process is not included; it cannot be measured from inside.

The first column is how long Windows takes to start the stub process. It is
outside the program's control and depends on what else the machine is doing:
an empty program that does nothing took 9.2 ms to start (12.1 ms once it uses
`user32`) during the first measurement and 17.2 ms (21.1 ms) during the second.

After steps 1–2 (quiet machine):

| Folder | Process start | Resident running | No resident (stub does everything) |
|--------|--------------:|-----------------:|-----------------------------------:|
| 25 items (programs, shortcuts, documents) | 12 ms | 20.0 ms | 40.7 ms |
| 50 items | 12 ms | 23.9 ms | 45.0 ms |
| 500 items | 12 ms | 31.9 ms | 53.3 ms |
| 5000 items (500 shown) | 12 ms | 35.8 ms | 56.8 ms |

After submenus, settings window and tray icon (machine busier, process start
8 ms slower for every program):

| Folder | Process start | Resident running | No resident (stub does everything) |
|--------|--------------:|-----------------:|-----------------------------------:|
| 25 items (programs, shortcuts, documents) | 20 ms | 29.1 ms | 47.0 ms |
| 50 items | 20 ms | 34.7 ms | 50.5 ms |
| 500 items | 19 ms | 46.4 ms | 63.0 ms |
| 5000 items (500 shown) | 19 ms | 52.5 ms | 62.1 ms |

Resident path, 50 items, second measurement: process start 19.6 ms, hand-over
0.2 ms, reading + sorting + building the menu 0.6 ms, Windows creating and
painting the popup 13.3 ms.

The main menu with several folders (2 items) took 38.7 ms from process start in
a single traced run (20 ms of it process start).

Icons that are not cached yet appear after the menu is up: 25 programs and
shortcuts are complete about 180–250 ms after the click the very first time,
500 by-extension icons after about 115 ms. On every later open they are in the
menu from the first frame.

"No resident" was measured with all files already in the Windows file cache. A
true first start after a reboot was not measured.

Size: 260 KB (of which 46 KB is the icon). Static imports: `KERNEL32`,
`USER32`, `GDI32`. Delay-loaded: `SHELL32`, `ole32`, `SHLWAPI`, `COMCTL32`,
`ADVAPI32`, `IMM32`.

### Measure it yourself

```
pwsh tools\bench.ps1
```

Or set `FOLDERMENU_TRACE=1` before starting FolderMenu; every menu then appends
a line with its timings to `%TEMP%\FolderMenu.trace.log`.
