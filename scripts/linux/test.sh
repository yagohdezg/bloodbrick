#!/usr/bin/env bash
# Runs inside the Linux container: builds engine and app and runs the E2E tests.
set -euo pipefail
cd "$(dirname "$0")/../.."
export BLOOD_CC=clang
scripts/linux/build.sh
scripts/blood build -o build/bloodbrick
node scripts/test-mcp.mjs build/bloodbrick
node scripts/test-live.mjs build/bloodbrick-app build/bloodbrick
