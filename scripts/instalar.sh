#!/usr/bin/env bash
# Compila y deja el programa en ~/.local/bin/bloodbrick, que es el que usan los agentes.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build ~/.local/bin
scripts/blood build -o build/bloodbrick
node scripts/probar-mcp.mjs build/bloodbrick
# Se cambia de golpe: los servidores que estén en marcha siguen con el suyo.
cp build/bloodbrick ~/.local/bin/.bloodbrick-nuevo && mv ~/.local/bin/.bloodbrick-nuevo ~/.local/bin/bloodbrick
