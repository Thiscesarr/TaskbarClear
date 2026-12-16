<p align="center"><img src="assets/banner.svg" alt="TaskbarClear" width="100%"></p>

<p align="center">
  <b>The Windows 11 taskbar goes fully transparent while nothing is maximized, and comes back when something is.</b><br>
  Per monitor · readable text on any wallpaper · less than 1 MB of RAM · plain C, MIT licensed
</p>

<p align="center">
  <a href="https://github.com/Thiscesarr/TaskbarClear/releases/latest"><b>⬇ Download TaskbarClearSetup.exe</b></a>
  &nbsp;·&nbsp; <a href="README.pt-BR.md">Leia em português</a>
</p>

<p align="center"><img src="assets/how-it-looks.svg" alt="Transparent when no window is maximized, normal when one is" width="100%"></p>

## Features

- **Smart transparency, per monitor.** Each taskbar becomes clear when no window on its monitor
  is maximized or fullscreen, and goes back to the normal Windows look when one is.
- **Readable text.** While clear, the clock, tray and icons turn white or dark depending on how
  bright your wallpaper is behind them (it re-checks animated wallpapers too).
- **Tray icon** to pause, toggle *Start with Windows*, or exit.
- **Starts with Windows**, installs per user without admin rights, and has a real uninstaller in
  *Settings → Apps*.
- **Tiny.** The background process uses about **84 KB** of memory, and the hook inside Explorer is a
  small DLL. It reacts to window events and never polls.

## Memory

<p align="center"><img src="assets/memory.svg" alt="84 KB private working set, 188 KB working set, 600 KB commit" width="100%"></p>

You can check it on your own PC at any time:

```powershell
powershell -ExecutionPolicy Bypass -File tools\measure.ps1
```

**Why it's this small:**

- `TaskbarClear.exe` links only `kernel32` and has no C runtime. It sleeps on Explorer's process
  handle in efficiency mode, with very low memory priority.
- The tray icon and the window tracking live inside Explorer, where `user32`, `shell32` and XAML
  are already loaded anyway, so they add almost nothing.

## Install

1. Download **`TaskbarClearSetup.exe`** from the [latest release](https://github.com/Thiscesarr/TaskbarClear/releases/latest).
2. Run it and click **Install**. No admin rights are needed.

It installs to `%LOCALAPPDATA%\Programs\TaskbarClear`, starts with Windows, and shows up in
*Settings → Apps → Installed apps*. To update, run a newer setup over it.

> The binaries are not code-signed yet, so SmartScreen may say *"Windows protected your PC"*:
> click **More info → Run anyway**. All the code is here to read, or you can build it yourself.

A zip with the plain files and PowerShell install scripts is also attached to each release.
The setup also has a silent mode: `TaskbarClearSetup.exe --silent`.

## Usage

Right-click (or click) the **TaskbarClear** icon in the tray. On Windows 11 new icons start in
the `^` overflow; you can drag it onto the taskbar.

| Menu item | What it does |
|---|---|
| Pause (normal taskbar) | Shows the normal taskbar until you un-pause |
| Start with Windows | Turns autostart on or off |
| Exit | Stops TaskbarClear and restores the taskbar |

You can also use the command line:

| Command | What it does |
|---|---|
| `TaskbarClear.exe` | Start in the background |
| `TaskbarClear.exe --stop` | Stop and restore the normal taskbar |
| `TaskbarClear.exe --install` / `--uninstall` | Turn autostart on / off (and start / stop) |

**Uninstall:** go to *Settings → Apps → Installed apps → TaskbarClear → Uninstall*.
Explorer keeps the hook DLL loaded until it restarts, so any leftover file is deleted at your
next sign-in.

## Requirements

- Windows 11 22H2 or newer (the XAML taskbar), x64. Tested on Windows 11 build 26300.
- Not supported: Windows 10, and the classic or ExplorerPatcher taskbar.

## How it works

- **The hook.** `TaskbarClearHook.dll` is loaded into `explorer.exe` with the documented
  [XAML Diagnostics API](https://learn.microsoft.com/windows/win32/api/xamlom/nf-xamlom-initializexamldiagnosticsex)
  (`InitializeXamlDiagnosticsEx`), the same mechanism Visual Studio's Live Visual Tree uses.
  - It finds the `BackgroundFill` and `BackgroundStroke` rectangles of each
    `Taskbar.TaskbarBackground` and sets their opacity to 0 while the taskbar should be clear.
  - It sets `RequestedTheme` on `Taskbar.TaskbarFrame` to Dark or Light, based on the brightness
    sampled just behind the taskbar.
  - Window changes come from out-of-context WinEvent hooks: maximize, restore, minimize,
    show/hide, virtual-desktop cloaking and fullscreen.
  - Everything is restored when it stops.
- **The watchdog.** `TaskbarClear.exe` injects the hook through a short-lived child process and
  re-injects it if Explorer restarts.
  - It gives up after 3 Explorer crashes in a row, so it can never cause a crash loop.
  - Hook sessions are serialized with a named mutex, so updates never overlap two copies of the hook.
- **What counts as covering the screen.** A window does when it is maximized or fills its
  monitor. Tool windows, click-through overlays, cloaked windows and shell windows are ignored.

## Building from source

The only tool you need is [Zig](https://ziglang.org/download/) (used as a C compiler). No Visual Studio is needed.

```powershell
.\build.ps1 -Zig C:\path\to\zig.exe -Out .\dist -Version 1.0.0   # TaskbarClear.exe, the hook DLL, TaskbarClearSetup.exe
.\package.ps1 -Version 1.0.0 -Zig C:\path\to\zig.exe             # release files in .\out
```

`build.ps1` also takes these options:

- `-Log 1` writes a debug log next to the DLL; `-Log 2` also dumps the whole XAML tree.
- `-Extra '-DTBC_TEST'` builds a test version that only reacts to a window titled `TBC-TEST`.

Pushing a `v*` tag makes GitHub Actions build and publish the release.

| Path | Purpose |
|---|---|
| `src/hook.c` | Explorer-side DLL: XAML diagnostics, opacity/theme, window tracking, tray icon |
| `src/main.c` | Watchdog / injector / command line |
| `src/setup.c` | Self-contained installer and uninstaller |
| `src/common.h` | Shared constants and the few C-runtime functions the compiler needs |
| `assets/` | Logo, icon and artwork · `tools/make-icon.ps1` regenerates the `.ico` |

## Known limitations

- **Windows updates.** An update that renames the taskbar's XAML elements can stop it working
  until TaskbarClear is updated. In that case it does nothing harmful: the taskbar just stays normal.
- **Other taskbar tools.** Don't run it together with TranslucentTB, the Windhawk taskbar styler or
  other tools that restyle the taskbar background.

## Credits & license

TaskbarClear is an independent project inspired by [TranslucentTB](https://github.com/TranslucentTB/TranslucentTB).
It is not affiliated with TranslucentTB or Microsoft.

Released under the [MIT License](LICENSE).
