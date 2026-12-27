#!/usr/bin/env bash
# Builds the program and installs it as ~/.local/bin/bloodbrick, the one agents use.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build ~/.local/bin
scripts/blood build -o build/bloodbrick
node scripts/test-mcp.mjs build/bloodbrick
# Replaced atomically: servers that are already running keep their own copy.
cp build/bloodbrick ~/.local/bin/.bloodbrick-new && mv ~/.local/bin/.bloodbrick-new ~/.local/bin/bloodbrick
