#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
[[ $(uname -s) == Darwin ]] || { echo 'bench_macos.sh requires macOS' >&2; exit 2; }
caffeinate -u -t 2
exec caffeinate -di python3 tools/bench/macos.py "$@"
