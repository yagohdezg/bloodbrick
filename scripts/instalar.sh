#!/usr/bin/env bash
# Compila y deja el programa en ~/.local/bin/tapial, que es el que usan los agentes.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build ~/.local/bin
scripts/blood build -o build/tapial
node scripts/probar-mcp.mjs build/tapial
# Se cambia de golpe: los servidores que estén en marcha siguen con el suyo.
cp build/tapial ~/.local/bin/.tapial-nuevo && mv ~/.local/bin/.tapial-nuevo ~/.local/bin/tapial
