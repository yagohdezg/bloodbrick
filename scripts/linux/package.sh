#!/usr/bin/env bash
# Runs inside the Linux container: leaves the app ready to run on another computer in build/bloodbrick-linux.tar.gz.
set -euo pipefail
cd "$(dirname "$0")/../.."
scripts/linux/build.sh
out=build/pack/bloodbrick
rm -rf build/pack && mkdir -p "$out"
cp build/bloodbrick-app "$out/bloodbrick"
cp /usr/local/bin/whisper-cli /usr/local/lib/libwgpu_native.so "$out/"
patchelf --set-rpath '$ORIGIN' "$out/bloodbrick"
cp app/README.txt "$out/"
tar -C build/pack -czf build/bloodbrick-linux.tar.gz bloodbrick
