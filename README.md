# SciTermi

**Status: alpha.**

SciTermi is a native C++20 terminal and local system monitor. A fullscreen terminal sits between the system instruments and a rotating point globe. The lower deck contains a directory browser and an interactive keyboard. The dashboard reads local operating-system counters. It does not contact a geolocation service or check for updates.

## Install

Download the package for your platform from [GitHub Releases](https://github.com/ian030590/SciTermi/releases). The macOS app and Windows ZIP and NSIS releases are unsigned.

- **macOS** — Open the DMG and copy SciTermi.app to Applications. If Gatekeeper blocks it, right-click the app and choose **Open**. Alternatively, run `xattr -dr com.apple.quarantine /Applications/SciTermi.app` and open it again.
- **Windows** — Run the installer or extract the ZIP and launch `scitermi.exe`. If SmartScreen appears, choose **More info → Run anyway**.
- **Linux** — Install the Debian package or make the AppImage executable and launch it.

### Use SciTermi as the Windows default terminal

SciTermi supports default-terminal delegation on Windows 11 22H2 or later. Download the `.msix`, matching `.cer` and `Install-SciTermi.ps1` from the same release into one folder. Run `.\Install-SciTermi.ps1` in PowerShell as administrator. It trusts the alpha release’s self-signed certificate on this machine and installs the package for the current user.

Choose **SciTermi** under **Settings > System > For developers > Terminal**, or in **Windows Terminal Settings > Startup > Default terminal application**. Open a new Command Prompt to use it. Choose **Let Windows decide** in the same menu to revert. Only the MSIX registers SciTermi as a default terminal. Use the ZIP or NSIS installer for a standalone terminal, including on Windows 10.

Microsoft’s OpenConsole from the bundled ConPTY package hosts the console. It uses the same console-host CLSID as Windows Terminal. If both are installed, Windows can use either copy of OpenConsole with the same handoff behaviour.

## Using the terminal

Open up to five independent shell sessions. Each tab has its own PTY, terminal state and scrollback. The emulator handles UTF-8, cursor and erase commands, scroll regions, alternate screens, ANSI styles, indexed and true colour, bracketed paste and xterm mouse input.

The terminal, tab titles and dashboard use installed system fonts for Chinese, Japanese and Korean. SciTermi uses the system language preference to choose regional glyph forms. Run `--selftest` to see the locale, font files and collection faces. On Linux, install a font such as Noto Sans CJK if your system lacks coverage. Missing glyphs display a replacement character.

Wide and fullwidth characters occupy two terminal cells. Combining marks stay with the preceding character when you select or copy text. SciTermi sends committed IME text to the shell as UTF-8. GLFW 3.4 does not expose the composition text for inline preview. On Windows, the terminal supplies the cursor position to the system IME for its candidate window.

Drag across cells to select text. Scroll the wheel to read history. Hold Shift to select or scroll while a terminal program has captured the mouse. Click a directory to send a quoted directory change to the shell. Clicking a file inserts its quoted path. Linux and macOS track the shell’s working directory. On Windows the browser follows directory changes made through the browser.

The CPU panel divides the logical cores among up to four graphs. Each graph shows the average usage of its labelled core range. Hover a graph for its latest value. The process panel opens a scrollable list with PID, CPU use and resident memory. One fully occupied core counts as 100% for a process. The network panel shows a local IPv4 interface and its receive and transmit counters. Unavailable measurements display as `N/A`.

| Shortcut | Action |
| --- | --- |
| Ctrl+Shift+T | Open a tab |
| Ctrl+Tab / Ctrl+Shift+Tab | Next / previous tab |
| Ctrl+Shift+W | Close the active tab or quit from the last tab |
| Ctrl+Shift+C / Ctrl+Shift+V | Copy selection / paste |
| Ctrl+Shift+K | Toggle the on-screen keyboard |
| Ctrl+Shift+S | Open settings |
| Ctrl+Shift+P | Open the process list |
| Ctrl+Shift+F6 | Switch keyboard focus between terminal input and panel controls |
| F11 | Toggle fullscreen |
| Escape | Dismiss a dialog |
| Any key during startup | Skip the boot sequence |

## Build

Use CMake 3.21 or later, a C++20 compiler, and an OpenGL 3.3 core-capable graphics driver. GLFW, Dear ImGui, nlohmann/json and miniaudio are built from the supplied `third_party/` tree.

### Linux

On Ubuntu 22.04, install the X11, Wayland and OpenGL build dependencies, then build and run from the repository root.

```sh
sudo apt-get install build-essential cmake libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev libegl1-mesa-dev libwayland-dev wayland-protocols libxkbcommon-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/scitermi --selftest
./build/scitermi
```

CPack builds the tar archive and Debian package. Install `dpkg-dev` for Debian dependency discovery. CI also stages an AppDir and uses linuxdeploy to create the AppImage. Installed Linux executables find their assets under `../share/scitermi/`.

### macOS

Install the Xcode Command Line Tools and CMake. The application bundle contains its fonts, themes, keyboard layouts, boot log, globe and audio in `Contents/Resources`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/SciTermi.app/Contents/MacOS/SciTermi --selftest
open build/SciTermi.app
(cd build && cpack -G DragNDrop)
```

For a universal build, configure a fresh build directory with `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0`.

### Windows

Use an x64 Native Tools Command Prompt for Visual Studio 2022, a recent Windows SDK, CMake and Ninja. ConPTY requires Windows 10 version 1809 or later. Install NSIS to build the installer.

Official Windows packages include Microsoft's ConPTY redistributable. A local build uses the Windows system ConPTY by default. To build with the packaged version, run `python packaging/windows/prepare_conpty.py build/conpty` before configuring and add `-DSCITERMI_CONPTY_DIR=build/conpty` to the CMake command. The Windows selftest prints the selected provider.

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build --parallel
ctest --test-dir build --output-on-failure
build\scitermi.exe --selftest
build\scitermi.exe
cpack --config build/CPackConfig.cmake -B out
```

The ZIP and installer keep `assets/` beside `scitermi.exe`. Keep the directory with the executable when moving a portable build.

## Settings

SciTermi creates `settings.json` on first graphical startup. Pass `--config <path>` to use a separate settings file for both loading and saving. Open Settings, make changes and choose **Save**. Shell, starting directory, arguments and scrollback apply to newly opened tabs. The startup animation setting applies at the next launch.

| Platform | Location |
| --- | --- |
| Linux | `$XDG_CONFIG_HOME/scitermi/settings.json`, defaulting to `~/.config/scitermi/settings.json` |
| macOS | `~/Library/Application Support/SciTermi/settings.json` |
| Windows | `%APPDATA%\SciTermi\settings.json` |

| Key | Default | Meaning |
| --- | --- | --- |
| `shell` | `""` | Use `$SHELL` or `/bin/bash` on POSIX, PowerShell with a cmd fallback on Windows |
| `shellArgs` | `[]` | Individual arguments passed to the shell |
| `cwd` | `""` | Start in the home directory |
| `theme` | `"tron"` | Filename stem from `assets/themes/` |
| `keyboard` | `"en-US"` | Filename stem from `assets/kb_layouts/` |
| `audio`, `audioVolume` | `true`, `0.35` | Enable sound effects and set volume from 0 to 1 |
| `stdoutSound` | `"smart"` | In the active tab of a focused window, sound once for a response within 2 s of submitting a line or when printable output resumes after 1.5 s of silence. Alternate-screen redraws stay quiet. Smart sounds are at least 0.5 s apart. Use `"always"` for frequent output sounds or `"off"` to silence terminal output. |
| `fps`, `idleFps` | `60`, `10` | Maximum active and idle animation rates |
| `statsInterval` | `1` | Seconds between system samples, from 0.25 to 60 |
| `scrollback` | `5000` | Rows retained per session, from 0 to 100000 |
| `fullscreen` | `true` | Open fullscreen |
| `hideKeyboard` | `false` | Hide the keyboard and expand the filesystem view |
| `nointro` | `false` | Skip the boot sequence |
| `termFontSize` | `15` | Terminal cell height in logical pixels, from 8 to 48 |
| `scanlines`, `glow` | `false`, `true` | Draw subtle scanlines and terminal border glow |

The 21 themes supply panel and terminal colours, cursor styles and globe colours. Layout variants can move the keyboard, hide it, or move the monitoring columns. The 19 keyboard layouts supply key labels and modifier sequences.

## Performance design

One reader thread per PTY parses output into a bounded screen model. The main thread draws visible rows and batches adjacent cells that share attributes. A separate sampler publishes immutable system snapshots. The directory listing is reused while its modification time stays the same.

GLFW waits for input, terminal output or the next animation deadline. Vsync and the configured frame caps limit redraws. The globe turns twice per second, or once when `idleFps` is 1. Unfocused windows redraw at most once per stats interval. Iconified windows stop drawing. ImGui rasterizes glyphs on demand. The terminal and panel fonts share read-only mappings of the system font files. The audio device stops when the last effect finishes.

The benchmark guide includes the M1 reference measurements, CPU and memory budgets, and commands for macOS and Windows. [Performance measurements](docs/PERFORMANCE.md)

## Tests and packages

`scitermi_tests` exercises the parser, screen and asset loaders. Configure with `-DSCITERMI_BUILD_TESTS=OFF` to omit it. The application’s `--selftest` loads the theme and keyboard catalogs, checks glyph rendering and reports system fallback fonts, opens the WAV files, reads the globe and boot log, and checks that a shell’s PTY output reaches the screen model. It runs without a display or audio device.

GitHub Actions builds and packages master pushes, pull requests targeting master and `v*` tags. The build jobs upload their packages as workflow artifacts. Tag builds also attach the packages to a GitHub Release.

## Credits and licences

SciTermi is a C++ rewrite of eDEX-UI by Gabriel “Squared” Saillard. The terminal dashboard, themes, keyboard layouts and assets derive from that project. IceWolf composed the sound effects. The globe derives from Rob Scanlon’s ENCOM Globe. SciTermi retains the GPL-3.0 licence. [Original eDEX-UI project](https://github.com/GitSquared/edex-ui) · [Project licence](LICENSE)

| Component | Licence |
| --- | --- |
| GLFW | zlib |
| Dear ImGui | MIT |
| Microsoft Windows Console ConPTY (`conpty.dll` and `OpenConsole.exe`) | MIT, © Microsoft Corporation. Windows packages include the notices under `licenses/ConPTY/`. |
| nlohmann/json | MIT |
| miniaudio | MIT-0 or public domain |
| Rajdhani Light and Medium by Indian Type Foundry | [SIL Open Font License](assets/fonts/OFL-Rajdhani.txt) |
| Fira Mono | [SIL Open Font License](assets/fonts/OFL-Fira.txt) |
| Fira Code | [SIL Open Font License](assets/fonts/OFL-FiraCode.txt) |
