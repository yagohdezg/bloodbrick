#!/usr/bin/env bash
# Runs inside the Linux container: every test, of the engine and of the app.
set -euo pipefail
cd "$(dirname "$0")/../.."
export BLOOD_CC=clang
quiet() { grep -vE 'advice|\(depth|^query' | cut -c1-600; }
scripts/blood test --skip-tag alone 2>&1 | quiet
# Those that measure time, with nothing beside them.
scripts/blood test --tag alone 2>&1 | quiet
