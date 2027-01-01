#!/usr/bin/env bash
# Runs a command inside the Linux build container, with the repository at /src.
#   scripts/linux/run.sh scripts/blood build bloodbrick.app.main -o build/bloodbrick-app
set -euo pipefail
cd "$(dirname "$0")/../.."
state="${XDG_STATE_HOME:-$HOME/.local/state}/bloodbrick"
pod=(podman --root "$state/containers")
tag="bloodbrick-linux:$(sha256sum scripts/linux/Containerfile | cut -c1-12)"
"${pod[@]}" image exists "$tag" || "${pod[@]}" build -t "$tag" scripts/linux >&2
mkdir -p "$state/linux"
dri=()
if [ -e /dev/dri ]; then dri=(--device /dev/dri); fi
exec "${pod[@]}" run --rm -i --network host -v "$PWD:/src" -v "$state/linux:/state/bloodbrick" ${BB_MOUNT:+-v "$BB_MOUNT"} \
  "${dri[@]}" -e XDG_STATE_HOME=/state -e HOME=/tmp -w /src "$tag" "$@"
