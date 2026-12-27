#!/usr/bin/env bash
# Builds the app and saves screenshots without a screen, using a software graphics driver.
#   scripts/linux/shot.sh <house.json> "<options>=<image name>"...
set -euo pipefail
cd "$(dirname "$0")/../.."
scripts/linux/build.sh 2>&1 | grep -v advice
house=$1; shift
shot() { local x=$1
  # shellcheck disable=SC2086
  build/bloodbrick-app "$house" ${x%=*} --headless-render /dev/null --shot "build/${x##*=}.png" 2>&1 | grep -vE 'XDG_RUNTIME|GPU submit|last frame|frames:' || true
}
for x in "$@"; do shot "$x" & done
wait
