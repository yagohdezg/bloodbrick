#!/usr/bin/env bash
# Runs inside the Linux container: builds the app for a normal Linux system.
set -euo pipefail
cd "$(dirname "$0")/../.."
export BLOOD_CC=clang
mkdir -p build
[ -e /state/bloodbrick/blood/cache/app-ready ] || { scripts/blood pkg fetch && touch /state/bloodbrick/blood/cache/app-ready; }
scripts/blood build bloodbrick_app.main -o build/bloodbrick-app
