# Desktop Snow

Snow, sakura petals, summer flowers or autumn leaves fall over your Windows desktop and pile up on top of windows and along the bottom of the screen.

**[Download Snow.exe](../../releases/latest/download/Snow.exe)** — a single file, no installation needed. Windows 10 (version 2004 or later) or 11, 64-bit. The app's interface is in Russian.

## Features

- Four themes: winter, spring, summer and autumn.
- Rain: on its own or on top of any theme. Drops splash on window tops, trickle down the windows and never pile up.
- Sliders for amount, speed and transparency.
- Sweep the piles away with the cursor, or shake a window to throw everything off it.
- Piling up on the taskbar (or along the bottom of the screen) can be turned off.
- Nothing is drawn over full-screen games.
- The effect can be hidden from screenshots and screen recordings.
- Launch at Windows startup and a power-saving mode.

The settings window opens when you start the app or click its icon near the clock.

## First launch

The app is not signed with a paid certificate, so Windows may show a SmartScreen warning: click **More info** → **Run anyway**. Keep `Snow.exe` in a folder you can write to (for example, Documents), otherwise it cannot update itself.

## Updates

The app checks this repository's [releases](../../releases) on GitHub shortly after it starts and then every 4 hours. A new version is downloaded, verified with SHA-256 and replaces the old one; if it fails to start, the previous version is restored. Your settings are kept. To turn this off, use the «Обновлять автоматически» (Update automatically) switch.

## Building from source

```powershell
.\setup-toolchain.ps1   # once: portable compiler, about 66 MB download
.\build.ps1             # creates Snow.exe
```

Local builds do not update themselves. Releases are built by [GitHub Actions](.github/workflows/release.yml) whenever the app changes in the `main` branch.
