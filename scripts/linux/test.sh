#!/usr/bin/env bash
# Runs inside the Linux container: every test, of the engine and of the app.
set -euo pipefail
cd "$(dirname "$0")/../.."
export BLOOD_CC=clang
scripts/blood test 2>&1 | grep -vE 'advice|\(depth|^query' | cut -c1-600
