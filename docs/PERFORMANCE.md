# Terminal performance

## Current macOS results

The table shows the second run (`20261211-170610`) on an unlocked Apple M1 Mac mini with 8 GB of RAM and a 1920 × 1080 display. SciTermi ran fullscreen in Release with default dashboard settings, sound and 5,000 lines of scrollback. One terminal session ran the workload.

| Scenario | Terminal.app 2.14 | SciTermi | Limit for this run | Result |
|---|---:|---:|---:|---|
| Focused idle CPU (%) | 0.00 | 1.09 | 2.00 | PASS |
| Unfocused idle CPU (%) | — | 0.58 | 1.00 | PASS |
| Iconified idle CPU (%) | — | 0.27 | 0.50 | PASS |
| Interactive `top -s 1` CPU (%) | 0.28 | 1.21 | 3.00 | PASS |
| Three-million-line flood (s) | 4.25 | 4.54 | 4.68 | PASS |
| Flood CPU (%) | 81.75 | 68.65 | 100.00 | PASS |
| Idle footprint (MiB) | 293.97 | 75.36 | 80.00 | PASS |
| After-flood footprint (MiB) | 294.25 | 78.63 | 125.00 | PASS |

All three consecutive runs passed every budget, with flood wall times of 4.56/4.54/4.51 s for SciTermi and 4.16/4.25/4.22 s for Terminal.app in run order.

CPU is the phase mean as a percentage of one core. The 2.00% focused and 1.00% unfocused limits account for the live dashboard and were set against an earlier unlocked Terminal.app focused reading of 1.77%. The 0.50% iconified limit covers the sampler while drawing is suspended. The 3.00% TUI limit covers terminal and dashboard updates together. Flood time may exceed the paired Terminal.app time by up to 10% to accommodate run-to-run noise. The flood CPU limit is one core.

Terminal.app already had other windows open. Its shared process measured 0.00% CPU and 290.80 MiB before this workload. Its footprint rose 3.17 MiB above baseline at idle and 3.45 MiB after the flood. SciTermi's 80 and 125 MiB limits apply to its entire process, since a ratio to Terminal.app's shared footprint would depend on the other windows.

The measured build used commit `db59f24` plus the benchmark window-cleanup change. It includes PTY batching, terminal snapshots, the unfocused redraw change, the 20 Hz flood frame cap and the retained framebuffer.

## Headless component measurements

The following component measurements used the M1 Release toolchain in the sandbox. The dashboard probe used a 1920 × 1080 GLFW null-platform window, real assets and 10,000 ImGui frames with audio disabled. Its timer covered draw-list construction through `ImGui::Render()`. The OpenGL driver, compositor and vsync are outside this measurement.

| Measured component | Before | After |
|---|---:|---:|
| Idle dashboard draw-list construction | 1.744 ms/frame | 0.083 ms/frame |
| Parser and screen, 3M decimal lines with CRLF | 0.713 s | 0.081 s (321 MB/s) |
| Cell size | 20 bytes | 12 bytes |
| Retained cell allocations for the last 5,000 seven-digit lines at 160 columns | 16,000,000 bytes | 420,000 bytes |

The storage measurement sums retained vector capacity times cell size. Row descriptors, allocator metadata and live screen buffers are additional. The headless parser test checks both ends of the retained data and the bytes allocated for cells. On this host a live POSIX PTY run with the system `seq` and screen model took 4.56 s at 83% parent CPU after batching reads. With the earlier reader and the same optimized parser it took 4.48 s at 92%. That run had no graphical window.

## What changed

- The left instrument column consumed about 0.96 ms/frame in a timed breakdown. It converted local time and formatted a date separately in six panels. The clock and date strings now update together once per wall-clock second.
- The event loop wakes for input, PTY output, stats and visible animations. The globe updates at most twice per second, projects the front-facing points once per turn increment and reserves the rectangles in one batch. A terminal requesting a blinking cursor gets a half-second blink deadline. The PTY reader sends terminal status replies even while rendering is suspended. Focused input and boot animations retain the active frame cap. A visible unfocused window coalesces changes and swaps at most once per stats interval. Drawing stops while iconified or, on macOS, while unfocused and fully occluded. Stats sampling continues.
- The 2D framebuffer requests double buffering with zero depth, stencil and multisample bits. Font files are mapped read-only and shared between terminal and UI faces. ImGui keeps the atlas available for on-demand glyph uploads. The globe loader discards the source polygon boundaries. The sound bank keeps encoded WAV data, decodes during playback and stops the device when the final effect ends.
- Scrollback recycles row slots and stores content through the last non-default cell. It retains styled blanks, wide-character continuations and combining marks. Printable ASCII runs are written in batches, and the POSIX reader drains available output before polling again. On macOS, CPU and resident memory for accessible processes still update every stats sample. Power information and names for processes with restricted access refresh every five seconds.
- Both PTY readers batch available output into 64 KiB buffers. The UI copies the visible rows and cursor into a per-tab snapshot under the screen mutex. It draws glyphs and copies selected text from that snapshot after releasing the lock. Output arriving during a slow frame can share a later redraw.

## Reproduce on macOS

Run from a graphical login session and keep the screen unlocked. Keep other Terminal.app windows idle and leave focus control to the harness through completion. The script wakes the display, opens a generated `.command` file with LaunchServices and starts SciTermi with a dedicated `--config` file. It records Terminal.app's shared PID, baseline CPU and footprint before opening the workload. Raw samples include that shared process's other windows. The script closes the Terminal.app window it opens and quits Terminal.app only if it started the app.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
tools/bench/bench_macos.sh
```

Each terminal gets a five-second warm-up after the shell is ready, 25 seconds idle, a timed `seq 1 3000000`, 15 seconds after the flood, then 15 seconds of interactive `top -s 1`. The macOS workload uses the installed `seq` with its default number formatting, as in the reference run. The script samples `top -l 2 -s 1 -pid PID -stats pid,cpu,mem` and discards intervals crossing phase boundaries. It records `footprint` separately during idle, after the flood and at the end. CPU gates use phase means. Memory gates use the idle and after-flood physical footprints in MiB.

The harness activates Terminal.app to test fullscreen auto-iconification. A second isolated fullscreen launch disables auto-iconification for the unfocused measurement. The harness checks the actual GLFW focus and iconification flags during both ten-sample windows. The optional benchmark environment variables record window state alongside the temporary settings. Normal launches use GLFW's default fullscreen behavior.

The script prints Markdown and JSON, writes both under `build/bench/<timestamp>/` and exits nonzero on a failed budget or incomplete measurement. Use `--binary PATH` to select a different build and `--out PATH` to select a fresh output directory. The JSON contains individual samples, the observed framebuffer dimensions and each budget result.

## Windows comparison

In GitHub Actions select **Windows terminal benchmark** and choose **Run workflow**. The manual job builds Release on `windows-latest`, extracts Windows Terminal portable 1.25.3131.0 and installs Mesa 26.3.1 x64 DLLs alongside SciTermi for llvmpipe. The job summary contains the table, and the `windows-terminal-benchmark` artifact contains the samples and process membership.

The harness runs Windows Terminal first. It uses the extracted copy's `wt.exe` when present, otherwise `WindowsTerminal.exe`, and requests a new window with `-w new`. It traces the workload's parents to the portable GUI and finds the console host in that GUI's process tree. SciTermi gets the same checks. On failure the harness prints the process tree, saves it with the artifacts and continues to the other client. The job reports each client's outcome and fails if either measurement is incomplete.

The same compiled console workload runs in each client. It sleeps, writes three million decimal lines through a buffered console writer, sleeps again, then updates a process table in place once per second for 15 seconds. Each sample includes the fresh GUI process and its descendants, including the console host and workload. CPU comes from changes in their total processor time. Private bytes and working set are reported separately, with a mean and sampled peak per phase. Software OpenGL, a VM scheduler and different memory accounting make the Windows figures unsuitable for enforcing the Mac budgets.

To run locally in PowerShell 7.2 or newer, extract the portable Windows Terminal archive, place an empty `.portable` file alongside its executable, and close any instance of that portable copy. Pass its executable to the script.

```powershell
./tools/bench/bench_windows.ps1 -WindowsTerminal 'C:\Bench\Terminal\WindowsTerminal.exe' -SciTermi 'build\scitermi.exe'
```

### Current Windows results with the flood frame cap

SciTermi passed all five budgets on the GPU-less Windows runner. Its three-million-line flood took 22.89 s initially, 2.03 s with bundled ConPTY, and 1.17 s with the 20 Hz flood frame cap and retained framebuffer. Windows Terminal took 1.39 s in the latest run. [GitHub Actions benchmark run 48712127629](https://github.com/ian030590/SciTermi/actions/runs/48712127629)

| Client | Phase | Mean CPU (% of one core) | Private MiB, mean / peak | Working set MiB, mean / peak | Flood (s) |
|---|---|---:|---:|---:|---:|
| Windows Terminal | idle | 4.78 | 35.4 / 35.4 | 108.6 / 108.7 | — |
| Windows Terminal | flood | 231.89 | 47.5 / 47.6 | 120.9 / 121.0 | 1.39 |
| Windows Terminal | after | 4.74 | 47.3 / 47.3 | 120.7 / 120.7 | — |
| Windows Terminal | top | 5.32 | 47.8 / 47.8 | 121.8 / 121.9 | — |
| SciTermi | idle | 5.92 | 95.6 / 95.6 | 122.5 / 122.5 | — |
| SciTermi | flood | 147.50 | 98.3 / 105.4 | 124.8 / 132.5 | 1.17 |
| SciTermi | after | 7.05 | 94.5 / 94.6 | 121.2 / 121.2 | — |
| SciTermi | top | 11.76 | 95.9 / 96.1 | 123.1 / 123.4 | — |

| Metric | SciTermi | Limit for this run | Result |
|---|---:|---:|---|
| Flood wall time (s) | 1.17 | 2.09 | PASS |
| Flood peak private memory (MiB) | 105.4 | 142.9 | PASS |
| Idle CPU (%) | 5.92 | 19.11 | PASS |
| Top CPU (%) | 11.76 | 21.26 | PASS |
| Idle peak private memory (MiB) | 95.6 | 106.3 | PASS |

During sustained output, SciTermi retains the dashboard in an RGBA8 framebuffer (7.9 MiB at 1920 × 1080) and redraws the terminal interior between clock, globe and stats ticks. Input requests a full frame at the configured frame rate. The cap expires within 100 ms of the last qualifying burst, and the next full frame releases the framebuffer.

### Windows results before the ConPTY and rendering changes

The `windows-latest` VM had no GPU. Windows Terminal used WARP, and SciTermi used Mesa llvmpipe for its fullscreen dashboard. CPU includes all cores used by each process tree. The memory columns give the phase mean and sampled peak.

| Client | Phase | Mean CPU (%) | Private MiB, mean / peak | Working set MiB, mean / peak | Flood (s) |
|---|---|---:|---:|---:|---:|
| Windows Terminal | idle | 4.95 | 35.4 / 35.4 | 108.6 / 108.7 | — |
| Windows Terminal | flood | 244.28 | 47.7 / 47.7 | 121.1 / 121.1 | 1.37 |
| Windows Terminal | after | 5.75 | 47.3 / 47.3 | 120.8 / 120.8 | — |
| Windows Terminal | top | 5.10 | 47.8 / 47.9 | 121.9 / 122.0 | — |
| SciTermi | idle | 17.47 | 89.5 / 89.5 | 114.0 / 114.0 | — |
| SciTermi | flood | 281.62 | 96.1 / 96.1 | 120.6 / 120.6 | 22.89 |
| SciTermi | after | 17.15 | 95.7 / 95.8 | 120.5 / 120.5 | — |
| SciTermi | top | 28.42 | 96.0 / 96.0 | 121.3 / 121.4 | — |

### Windows budgets

Each manual run compares SciTermi with Windows Terminal on the same VM. The flood allowance covers the additional terminal parsing and concurrent dashboard drawing. The CPU and memory allowances cover the live instruments and software OpenGL renderer. Private memory limits use the **sampled peak** for each phase. The harness compares unrounded values and publishes its summary and samples even when a budget fails.

| Metric | Maximum relative to Windows Terminal | Before |
|---|---:|---:|
| Flood wall time | 1.5× | 16.71× FAIL |
| Flood private memory | 3× | 2.01× PASS |
| Idle CPU | 4× | 3.53× PASS |
| Top CPU | 4× | 5.57× FAIL |
| Idle private memory | 3× | 2.53× PASS |

### Windows results after bundling ConPTY

On the four-vCPU runner, the selftest selected the bundled `conpty.dll` and `OpenConsole.exe`. Flood time fell from 22.89 s to 2.03 s. It exceeded this run's 1.73 s limit by 0.30 s. The table uses the paired Windows Terminal measurements from that run.

| Metric | Windows Terminal | SciTermi | Result |
|---|---:|---:|---|
| Flood wall time | 1.16 s | 2.03 s | FAIL |
| Flood peak private memory | 47.3 MiB | 102.1 MiB | PASS |
| Idle CPU | 4.76% | 12.72% | PASS |
| Top CPU | 5.98% | 16.49% | PASS |
| Idle private memory | 35.3 MiB | 95.5 MiB | PASS |

## Headless CI gate

```sh
ctest --test-dir build -R parser_performance -V
```

CTest generates the decimal stream before timing. It feeds 25,888,896 bytes, including the PTY-style CRLF pairs, in 16 KiB chunks into a 160 × 45 screen with 5,000 lines of history. A Release run must finish within three seconds, retain the expected text, and use at most 12 bytes of cell storage per retained digit. The executable prints elapsed time and decimal MB/s on all three CI platforms.
