import argparse
from contextlib import suppress
import ctypes
import json
import os
from pathlib import Path
import re
import shlex
import statistics
import subprocess
import sys
import time


def output(*args, timeout=15):
    return subprocess.check_output(args, text=True, timeout=timeout, env={**os.environ, "LC_ALL": "C"})


def wait_for(fn, what, seconds=35):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(.2)
    raise RuntimeError("Timed out waiting for " + what)


def read(path):
    return path.read_text().strip() if path.exists() else ""


def terminal_pid():
    p = subprocess.run(["pgrep", "-x", "Terminal"], text=True, capture_output=True)
    ids = p.stdout.split()
    if len(ids) > 1:
        raise RuntimeError("Multiple Terminal.app processes found; cannot attribute shared CPU")
    return int(ids[0]) if ids else None


def front_pid():
    info = output("lsappinfo", "info", "-only", "pid", output("lsappinfo", "front").strip())
    match = re.search(r'\bpid"?\s*=\s*(\d+)', info, re.I)
    return int(match[1]) if match else None


def top_sample(pid):
    data = output("top", "-l", "2", "-s", "1", "-pid", str(pid), "-stats", "pid,cpu,mem")
    rows = re.findall(rf"^\s*{pid}\s+([\d.]+)\s+([\d.]+)([BKMG]?)", data, re.M)
    if len(rows) < 2:
        raise RuntimeError(f"Missing top sample for PID {pid}: {data[-400:]}")
    cpu, memory, unit = rows[-1]
    return {"cpu": float(cpu), "top_mib": float(memory) * 1024 ** ({"": 0, "B": 0, "K": 1, "M": 2, "G": 3}[unit] - 2)}


def footprint(pid, directory, phase):
    report = output("footprint", "-f", "bytes", str(pid), timeout=30)
    (directory / (phase + ".footprint.txt")).write_text(report)
    match = re.search(r"\bFootprint:\s*([\d,.]+)\s*(KiB|MiB|GiB|KB|MB|GB|B)?", report, re.I)
    if not match:
        raise RuntimeError(f"Cannot read footprint for PID {pid}; see {directory}")
    unit = (match[2] or "B").upper()[0]
    return float(match[1].replace(",", "")) * 1024 ** ("BKMG".index(unit) - 2)


def window(run):
    fields = read(run / "window").split()
    return tuple(map(int, fields)) if len(fields) == 4 else ()


def benchmark(pid, run, focused):
    phase = lambda: read(run / "phase")
    wait_for(lambda: phase() == "ready", f"{run.name} workload (window/PTY startup)")
    time.sleep(5)  # Exclude boot, first GL swap and the first stats sample.
    wait_for(focused, run.name + " foreground window")
    record = {"pid": pid, "samples": [], "footprint_mib": {}}
    (run / "go").touch()
    deadline = time.monotonic() + 180
    while time.monotonic() < deadline:
        before = phase()
        if before == "done":
            break
        if not focused():
            raise RuntimeError(run.name + " lost focus during foreground measurement")
        sample = top_sample(pid)
        if before != phase() or before not in ("idle", "flood", "after", "top"):
            continue
        record["samples"].append({"phase": before, **sample})
        if before in ("idle", "after") and before not in record["footprint_mib"]:
            record["footprint_mib"][before] = footprint(pid, run, before)
    else:
        raise RuntimeError(run.name + " workload timed out")
    record["footprint_mib"]["final"] = footprint(pid, run, "final")
    record["flood_s"] = float(read(run / "seconds"))
    record["cpu"] = {}
    for phase_name in ("idle", "flood", "after", "top"):
        samples = [s["cpu"] for s in record["samples"] if s["phase"] == phase_name]
        if not samples:
            raise RuntimeError(f"{run.name}: no complete top interval in {phase_name}")
        record["cpu"][phase_name] = statistics.mean(samples)
    return record


def background(proc, run, iconified):
    subprocess.run(["open", "-a", "Terminal"], check=True, timeout=10)
    expected = (0, int(iconified))
    wait_for(lambda: window(run)[:2] == expected, "GLFW unfocused/iconified " + str(expected))
    samples = []
    for _ in range(10):
        samples.append(top_sample(proc.pid))
        if window(run)[:2] != expected:
            raise RuntimeError("SciTermi window state changed during sampling")
    return {"samples": samples, "cpu": statistics.mean(s["cpu"] for s in samples)}


def measure(binary, out):
    workload = Path(__file__).with_name("workload_macos.sh").resolve()
    term = out / "Terminal"
    term.mkdir()
    pid = terminal_pid()
    existing = bool(pid)
    try:
        if not pid:
            subprocess.run(["open", "-a", "Terminal"], check=True, timeout=10)
            pid = wait_for(terminal_pid, "Terminal.app")
        baseline = {"already_running": existing, "pid": pid, **top_sample(pid),
                    "footprint_mib": footprint(pid, term, "baseline")}
        wrapper = term / "workload.command"
        wrapper.write_text(rf'''#!/bin/bash
T=$(tty)
{shlex.join([str(workload), str(term)])}
status=$?
(
    sleep 0.5
    osascript -e 'if application "Terminal" is running then' \
        -e "tell application \"Terminal\" to close (every window whose tty of selected tab is \"$T\")" \
        -e 'end if' || true
) >/dev/null 2>&1 &
disown
exit "$status"
''')
        wrapper.chmod(0o700)
        try:
            subprocess.run(["open", "-a", "Terminal", str(wrapper)], check=True, timeout=10)
            terminal = benchmark(pid, term, lambda: front_pid() == pid)
        finally:
            (term / "release").touch()

        return {"terminal_baseline": baseline, "Terminal": terminal, **measure_scitermi(binary, out, workload)}
    finally:
        if not existing:
            with suppress(OSError, subprocess.TimeoutExpired):
                subprocess.run(["osascript", "-e", 'tell application "Terminal" to quit'], capture_output=True, timeout=10)


def measure_scitermi(binary, out, workload):
    result = {}
    for keep in (False, True):
        run = out / ("Unfocused" if keep else "SciTermi")
        run.mkdir()
        config = run / "settings.json"
        config.write_text(json.dumps({"shell": "/bin/bash", "shellArgs": [str(workload), str(run)]}))
        env = {**os.environ, "SCITERMI_BENCH_WINDOW_STATE": str(run / "window")}
        env.pop("SCITERMI_BENCH_KEEP_FULLSCREEN", None)
        if keep:
            env["SCITERMI_BENCH_KEEP_FULLSCREEN"] = "1"
        with (run / "app.log").open("w") as log:
            proc = subprocess.Popen([binary, "--config", config], env=env, stdout=log, stderr=log)
            try:
                def focused():
                    if proc.poll() is not None:
                        raise RuntimeError(f"SciTermi exited {proc.returncode}; see {run / 'app.log'}")
                    return window(run)[:2] == (1, 0)
                wait_for(focused, "focused SciTermi framebuffer")
                if keep:
                    wait_for(lambda: read(run / "phase") == "ready", "second shell startup")
                    time.sleep(5)
                else:
                    result["framebuffer"] = window(run)[2:]
                    result["SciTermi"] = benchmark(proc.pid, run, focused)
                result["unfocused" if keep else "iconified"] = background(proc, run, not keep)
            finally:
                (run / "release").touch()
                if proc.poll() is None:
                    proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
    return result


def report(r):
    t, s = r["Terminal"], r["SciTermi"]
    rows = [
        ("Focused idle CPU (%)", t["cpu"]["idle"], s["cpu"]["idle"], 2),
        ("Unfocused idle CPU (%)", None, r["unfocused"]["cpu"], 1.0),
        ("Iconified idle CPU (%)", None, r["iconified"]["cpu"], .5),
        ("top CPU (%)", t["cpu"]["top"], s["cpu"]["top"], 3),
        ("Flood wall time (s)", t["flood_s"], s["flood_s"], 1.10 * t["flood_s"]),
        ("Flood CPU (%)", t["cpu"]["flood"], s["cpu"]["flood"], 100),
        ("Idle footprint (MiB)", t["footprint_mib"]["idle"], s["footprint_mib"]["idle"], 80),
        ("After-flood footprint (MiB)", t["footprint_mib"]["after"], s["footprint_mib"]["after"], 125)]
    table = ["| Scenario | Terminal.app | SciTermi | Limit | Result |", "|---|---:|---:|---:|---|"]
    passes = {}
    for name, reference, measured, limit in rows:
        passes[name] = measured <= limit
        ref = "—" if reference is None else f"{reference:.2f}"
        table.append(f"| {name} | {ref} | {measured:.2f} | {limit:.2f} | {'PASS' if passes[name] else 'FAIL'} |")
    baseline = r["terminal_baseline"]
    origin = "already running" if baseline["already_running"] else "opened for this run"
    table.append(f"\nShared Terminal.app PID {baseline['pid']} ({origin}) before workload: {baseline['cpu']:.2f}% CPU, "
                 f"{baseline['footprint_mib']:.2f} MiB footprint. Framebuffer: {r['framebuffer']}.")
    r["passes"] = passes
    return "\n".join(table)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=Path("build/SciTermi.app/Contents/MacOS/SciTermi"))
    parser.add_argument("--out", type=Path, default=Path("build/bench") / time.strftime("%Y%m%d-%H%M%S"))
    args = parser.parse_args()
    cg = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
    count = ctypes.c_uint32()
    status = cg.CGGetActiveDisplayList(0, None, ctypes.byref(count))
    if status or not count.value:
        raise RuntimeError(f"CGGetActiveDisplayList returned {status}, {count.value} active displays after caffeinate; a GUI login session is required")
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    results = measure(args.binary.resolve(strict=True), out)
    table = report(results)
    (out / "results.md").write_text(table + "\n")
    encoded = json.dumps(results, indent=2)
    (out / "results.json").write_text(encoded + "\n")
    print(table, encoded, sep="\n\n")
    return int(not all(results["passes"].values()))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"macOS terminal benchmark: {error}")
