#!/usr/bin/env bash
# Runs inside the Linux container: every test, of the engine and of the app.
set -euo pipefail
cd "$(dirname "$0")/../.."
export BLOOD_CC=clang
# The textures are drawn in code, and slowly without optimizations. A busy or small machine needs more than the usual 30 s for some tests.
export BLOOD_TEST_TIMEOUT_MS="${BLOOD_TEST_TIMEOUT_MS:-180000}"
quiet() { grep -vE 'advice|\(depth|^query' | cut -c1-600; }
scripts/blood test --skip-tag alone 2>&1 | quiet
# Those that measure time, with nothing beside them.
scripts/blood test --tag alone 2>&1 | quiet
