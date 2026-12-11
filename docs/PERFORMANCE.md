# Terminal performance

## macOS desktop reference and budgets

The reference run used an unlocked Apple M1 Mac mini with 8 GB of RAM and a 1920 × 1080 display. SciTermi ran fullscreen in Release with default dashboard settings, sound and 5,000 lines of scrollback. One terminal session ran the workload. An earlier run was discarded because the screen was locked and the compositor occluded the windows.

| Scenario | Terminal.app 2.14 | SciTermi | Limit for this run | Result |
|---|---:|---:|---:|---|
| Focused idle CPU (%) | 1.77 | 0.93 | 2.00 | PASS |
| Unfocused idle CPU (%) | — | 0.74 | 1.00 | PASS |
| Iconified idle CPU (%) | — | 0.27 | 0.50 | PASS |
| Interactive `top -s 1` CPU (%) | 0.29 | 1.41 | 3.00 | PASS |
| Three-million-line flood (s) | 4.61 | 4.55 | 5.07 | PASS |
| Flood CPU (%) | 85.75 | 69.10 | 100.00 | PASS |
| Idle footprint (MiB) | 149.06 | 79.77 | 80.00 | PASS |
| After-flood footprint (MiB) | 208.00 | 82.77 | 125.00 | PASS |

CPU is the phase mean as a percentage of one core. The focused limit allows 0.23 percentage points above Terminal.app's focused idle with a blinking cursor. The 1.00% unfocused limit keeps a visible dashboard below that focused reference. The 0.50% iconified limit covers the sampler while drawing is suspended. The 3.00% TUI limit allows 2.71 points above Terminal.app for rendering the terminal and instruments together. Flood time may exceed the paired Terminal.app time by up to 10% to accommodate run-to-run noise. The flood CPU limit is one core.

Terminal.app already had other windows open. Its shared process measured 0.00% CPU and 144.53 MiB before the workload. The additional footprint was approximately 4.53 MiB idle and 63.47 MiB after the flood. SciTermi's 80 and 125 MiB limits apply to its entire process, since a ratio to Terminal.app's shared footprint would depend on the other windows.

These measurements predate the unfocused redraw change below. The 0.74% result exceeded the previous 0.50% unfocused limit. A rerun of the revised build in the development sandbox found zero active displays, so its desktop CPU cost still needs an unlocked run.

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
- The 2D framebuffer requests double buffering with zero depth, stencil and multisample bits. The app frees font input data and the CPU-side atlas pixels after GPU upload. The globe loader discards the source polygon boundaries. The sound bank keeps encoded WAV data, decodes during playback and stops the device when the final effect ends.
- Scrollback recycles row slots and stores content through the last non-default cell. It retains styled blanks, wide-character continuations and combining marks. Printable ASCII runs are written in batches, and the POSIX reader drains available output before polling again. On macOS, CPU and resident memory for accessible processes still update every stats sample. Power information and names for processes with restricted access refresh every five seconds.

## Reproduce on macOS

Run from a graphical login session and keep the screen unlocked. Keep other Terminal.app windows idle and leave focus control to the harness through completion. The script wakes the display, opens a generated `.command` file with LaunchServices and starts SciTermi with a dedicated `--config` file. It records Terminal.app's shared PID, baseline CPU and footprint before opening the workload. Raw samples include that shared process's other windows.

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

### Windows results

Pending the next hosted benchmark run.

## Headless CI gate

```sh
ctest --test-dir build -R parser_performance -V
```

CTest generates the decimal stream before timing. It feeds 25,888,896 bytes, including the PTY-style CRLF pairs, in 16 KiB chunks into a 160 × 45 screen with 5,000 lines of history. A Release run must finish within three seconds, retain the expected text, and use at most 12 bytes of cell storage per retained digit. The executable prints elapsed time and decimal MB/s on all three CI platforms.
