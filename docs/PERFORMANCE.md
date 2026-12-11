# Terminal performance

## Desktop reference

The reference run used a fullscreen Release build on an Apple M1 Mac mini with 8 GB of RAM and a 1920 × 1080 display. It used the default SciTermi settings, including sound, live instruments and a 5,000-line scrollback. The five-tab configuration allows five sessions. The workload runs in one session.

| Workload | Terminal.app 2.14 | SciTermi before this pass | SciTermi budget |
|---|---:|---:|---:|
| Focused idle CPU, mean | 0.1% | 3.9% (14% max) | ≤ 2.0% |
| Unfocused and iconified idle CPU, mean | Unmeasured | Unmeasured | ≤ 0.5% in each state |
| Interactive `top -s 1` CPU, mean | 1.1% | 3.6% | ≤ 3.0% |
| Three-million-line flood, wall time | 13.9 s | 4.4 s | ≤ the paired Terminal.app time and ≤ 13.9 s |
| Flood CPU, mean | ~100% | ~61% | ≤ 100% |
| Idle memory | 34 MB | 97–118 MB | ≤ 80 MiB footprint |
| Memory after flood | 103 MB | 118 MB (124 MB peak footprint) | ≤ 125 MiB footprint |

CPU is expressed as a percentage of **one core**. The focused idle allowance gives the live clock, rotating globe and system sampler 1.9 percentage points above the reference. The background allowance gives the sampler 0.4 points above Terminal.app's measured idle figure. The TUI allowance adds 1.9 points for updating both the terminal and dashboard. The flood has no extra wall-time or CPU allowance. The idle memory allowance is about 2.35 times the reference for the fullscreen drawable, font texture, instruments and audio. The after-flood allowance is about 1.21 times the reference. The original SciTermi footprint included 40 MB of dirty IOSurfaces across eight surfaces, 12 MB of unmapped graphics memory and 7.5 MB attributed to IOAccelerator.

## Results from this pass

The macOS desktop comparison remains unmeasured. After the display wake request, CoreGraphics returned success and **zero active displays** in the development sandbox. None of the desktop CPU, wall-time or footprint budgets has a verified post-change result. The Windows workflow also requires a hosted run.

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
- The event loop wakes for input, PTY output, stats and visible animations. The globe updates at most twice per second, projects the front-facing points once per turn increment and reserves the rectangles in one batch. A terminal requesting a blinking cursor gets a half-second blink deadline. The PTY reader sends terminal status replies even while rendering is suspended. Focused input and boot animations retain the active frame cap. An unfocused window can swap at most once per stats interval. An iconified window never swaps, and the stats thread continues sampling.
- The 2D framebuffer requests double buffering with zero depth, stencil and multisample bits. The app frees font input data and the CPU-side atlas pixels after GPU upload. The globe loader discards the source polygon boundaries. The sound bank keeps encoded WAV data, decodes during playback and stops the device when the final effect ends.
- Scrollback recycles row slots and stores content through the last non-default cell. It retains styled blanks, wide-character continuations and combining marks. Printable ASCII runs are written in batches, and the POSIX reader drains available output before polling again. On macOS, CPU and resident memory for accessible processes still update every stats sample. Power information and names for processes with restricted access refresh every five seconds.

## Reproduce on macOS

Run from a graphical login session. Keep other Terminal.app windows idle and leave focus control to the harness through completion. The script wakes the display, opens a generated `.command` file with LaunchServices and starts SciTermi with a dedicated `--config` file. It records Terminal.app's shared PID, baseline CPU and footprint before opening the workload. Raw samples include that shared process's other windows.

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

The same compiled console workload runs in each client. It sleeps, writes three million decimal lines through a buffered console writer, sleeps again, then updates a process table in place once per second for 15 seconds. Each sample includes the fresh GUI process, its descendants and the workload's console host. CPU comes from changes in their total processor time. Private bytes and working set are reported separately, with a mean and sampled peak per phase. Software OpenGL, a VM scheduler and different memory accounting make the Windows figures unsuitable for enforcing the Mac budgets. Startup failures, missing console hosts and workload timeouts still fail the job.

To run locally in PowerShell 7.2 or newer, extract the portable Windows Terminal archive, place an empty `.portable` file alongside its executable, and close any instance of that portable copy. Pass its executable to the script.

```powershell
./tools/bench/bench_windows.ps1 -WindowsTerminal 'C:\Bench\Terminal\WindowsTerminal.exe' -SciTermi 'build\scitermi.exe'
```

## Headless CI gate

```sh
ctest --test-dir build -R parser_performance -V
```

CTest generates the decimal stream before timing. It feeds 25,888,896 bytes, including the PTY-style CRLF pairs, in 16 KiB chunks into a 160 × 45 screen with 5,000 lines of history. A Release run must finish within three seconds, retain the expected text, and use at most 12 bytes of cell storage per retained digit. The executable prints elapsed time and decimal MB/s on all three CI platforms.
