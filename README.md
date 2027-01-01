<p align="center">
  <img src="assets/Logo150.png" alt="TV Toggle icon" width="120">
</p>

<h1 align="center">TV Toggle</h1>

<p align="center">
  <a href="https://github.com/laplante-sean/tv-toggle/actions/workflows/build.yml"><img src="https://github.com/laplante-sean/tv-toggle/actions/workflows/build.yml/badge.svg?branch=main" alt="Build status"></a>
  <a href="https://github.com/laplante-sean/tv-toggle/releases/latest"><img src="https://img.shields.io/github/v/release/laplante-sean/tv-toggle" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/Windows%2011-x64-0078D4" alt="Windows 11, x64">
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white" alt="C++20">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-green" alt="MIT license"></a>
</p>

Simple app that can automatically apply a specific display layout (including setting the primary display) and then 'unapply' that layout automatically.

My specific use-case is to automatically apply a layout that takes advantage of my 85" Sony TV for some PC gaming, but then automatically disconnect it and go back to the default layout when the TV turns off or when I pick the right-click menu item. This is very specific to my setup and may not work in other environments.

## Features

- **Switch to the TV and back** from the Windows 11 desktop right-click menu. The TV joins the desktop as the primary display and leaves it again when you switch back.
- **Remembers the TV's setup**, such as its resolution, refresh rate and position, and restores it next time.
- **Switches back by itself** when the TV is turned off.
- **Steam Controller button** (2026 model): hold it for about a second to switch to the TV, and again to switch back. Steam Input keeps working as usual.
- **Sony BRAVIA network control** (optional): turn the TV on, pick its HDMI input, and turn it off when you switch back.

Other TVs work too, but without network control TV Toggle can only tell whether Windows sees the TV. You may have to turn it on yourself, and it only switches back if Windows notices the TV is gone.

## Install

You need 64-bit (x64) Windows 11.

1. Download `TvToggle-Setup-<version>.exe` from the [latest release](https://github.com/laplante-sean/tv-toggle/releases/latest) and run it. It installs for your account only, without administrator permission.
2. Open TV Toggle and choose your TV and your main monitor.
3. Add the desktop right-click menu. This asks for administrator permission once.
4. To use the Steam Controller button, turn on the background helper and choose a button.

For a Sony BRAVIA, also use **Find** to fill in its network address and enter the pre-shared key set on the TV under **Home network > IP control**. Enable **Remote start** on the TV so that it can wake from deep sleep.

## Command line

Useful for shortcuts, Stream Decks and scripts:

| Command | What it does |
| --- | --- |
| `TvToggle.exe` | Open the settings window |
| `TvToggle.exe --toggle` | Switch to the TV, or back. Run it again while it waits for the TV to cancel |
| `TvToggle.exe --on` | Switch to the TV |
| `TvToggle.exe --off` | Switch back to the main monitor |

## Build

You need Visual Studio with the C++ tools and the Windows SDK, plus [Inno Setup](https://jrsoftware.org/isinfo.php) 6.6 or later for the installer.

```powershell
.\build.ps1              # build dist\TvToggle.exe and dist\TvToggleMenu.dll
.\build.ps1 -Test        # ... and run the checks that change nothing
.\build.ps1 -Installer   # ... and make the installer
```

Pushing a tag such as `v1.2.3` builds the installer and publishes it as a GitHub release.

## License

[MIT](LICENSE)
