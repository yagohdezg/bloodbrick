#!/usr/bin/env bash
# Compila y deja el programa en ~/.local/bin/plaqueta, que es el que usan los agentes.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build ~/.local/bin
scripts/blood build -o build/plaqueta
node scripts/probar-mcp.mjs build/plaqueta
# Se cambia de golpe: los servidores que estén en marcha siguen con el suyo.
cp build/plaqueta ~/.local/bin/.plaqueta-nuevo && mv ~/.local/bin/.plaqueta-nuevo ~/.local/bin/plaqueta
