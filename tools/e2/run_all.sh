#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"

echo "=== [1/2] L1 Host Unit Tests ==="
sh "$ROOT/sim/test/run_tests.sh"

if [ "${1:-}" != "" ] && [ "${2:-}" != "" ]; then
  echo "=== [2/2] L2 Hardware Loopback ($1 <-> $2) ==="
  PY="${PYTHON:-/Users/af/.espressif/tools/python/v6.1/venv/bin/python}"
  [ -x "$PY" ] || PY="python3"
  "$PY" "$ROOT/tools/e2/loopback.py" --coproc "$1" --peer "$2" --out-dir "$ROOT/results"
else
  echo "=== [2/2] L2 Hardware Loopback skipped (pass <coproc_port> <peer_port> to run) ==="
fi
