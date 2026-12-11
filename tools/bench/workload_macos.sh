#!/bin/bash
set -eu
run=$1
mark() { printf '%s\n' "$1" > "$run/phase.tmp"; mv "$run/phase.tmp" "$run/phase"; }
wait_for() {
    python3 - "$run" "$1" <<'PYWAIT'
import pathlib, sys, time
directory, marker = pathlib.Path(sys.argv[1]), sys.argv[2]
for _ in range(180):
    if (directory / marker).exists():
        sys.exit(0)
    if (directory / "release").exists():
        sys.exit(1)
    time.sleep(1)
sys.exit(f"Timed out waiting for {marker}")
PYWAIT
}
mark ready
wait_for go
mark idle
sleep 25
mark flood
python3 - "$run" <<'PY'
import pathlib, subprocess, sys, time
start = time.monotonic()
subprocess.run(["seq", "1", "3000000"], check=True)
(pathlib.Path(sys.argv[1]) / "seconds").write_text(str(time.monotonic() - start))
PY
mark after
sleep 15
mark top
python3 - <<'PYTOP'
import subprocess
p = subprocess.Popen(["top", "-s", "1"], stdin=open("/dev/tty"))
try:
    code = p.wait(timeout=15)
    raise SystemExit(f"interactive top exited early ({code})")
except subprocess.TimeoutExpired:
    p.terminate()
    try:
        p.wait(timeout=3)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
PYTOP
printf '\033[2J\033[H'
mark done
wait_for release
