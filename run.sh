#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Compila o binário automaticamente se necessário (incremental via make)
make -C "$SCRIPT_DIR" -s

exec "$SCRIPT_DIR/engine" run "$@"
