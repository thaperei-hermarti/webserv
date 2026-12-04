#!/usr/bin/env bash
# Installs the external tools the stress suite needs. That is `hey`, the
# second, independent load generator used by scripts/stress/load_hey.py.
# The stdlib client (scripts/stress/load.py) needs nothing beyond python3.
set -euo pipefail

BIN_DIR="${STRESS_TOOLS_DIR:-$HOME/.local/bin}"

if command -v hey >/dev/null 2>&1; then
	echo "[OK] hey found at $(command -v hey)"
	exit 0
fi
if [ -x "$BIN_DIR/hey" ]; then
	echo "[OK] hey found at $BIN_DIR/hey"
	exit 0
fi
if ! command -v go >/dev/null 2>&1; then
	echo "[WARNING] go not found, cannot install hey" >&2
	echo "[INFO] Install Go, then run: make stress-tools" >&2
	exit 0
fi

mkdir -p "$BIN_DIR"
echo "[INFO] Installing hey into $BIN_DIR"
GOBIN="$BIN_DIR" go install github.com/rakyll/hey@latest
echo "[OK] hey installed at $BIN_DIR/hey"
