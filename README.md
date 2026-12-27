# Tapial

Motor de casas para agentes, escrito en [Blood](https://github.com/anomalyco/blood). Un agente describe la casa en JSON; Tapial levanta los muros, mide, comprueba que cumple la norma y que se puede recorrer a pie, y devuelve imágenes. Sigue el diseño del núcleo de `casas-interactivas`.

## Usarlo desde un agente

Es un servidor MCP por entrada y salida estándar. La carpeta es la única en la que lee y escribe.

```json
{ "mcpServers": { "tapial": { "command": "/ruta/a/tapial/build/tapial", "args": ["mcp", "/ruta/a/mis-casas"] } } }
```

| Herramienta | Qué hace |
|---|---|
| `guia` | Formato de la casa y forma de trabajar |
| `crear`, `abrir`, `guardar`, `leer` | La casa abierta |
| `editar` | Lote de cambios, todos o ninguno. Dice qué fallos aparecen y cuáles se van |
| `deshacer` | Hasta 50 pasos |
| `comprobar` | Cada fallo con código, ids, medida, límite, punto y arreglo |
| `medir` | Superficies, fachada, ventanas, tejado y tierras |
| `ver` | PNG: `plano`, `exterior`, `corte` o `interior` |
| `exportar` | Modelo 3D `.glb` |

## Usarlo a mano

```sh
build/tapial ejemplo > casa.json
build/tapial comprobar casa.json
build/tapial ver casa.json plano.png
build/tapial ver casa.json fuera.png '{"vista":"exterior","giro":40}'
build/tapial exportar casa.json casa.glb
```

## Compilar y probar

Hace falta Blood 0.0.25 y Clang 16 o posterior. En NixOS, `nix shell nixpkgs#clang`.

```sh
blood build -o build/tapial
blood test
node scripts/probar-mcp.mjs build/tapial
```

Para comparar con el motor original (`privado/` no entra en git: lleva la parcela real):

```sh
node scripts/exportar.mjs ~/.t3/projects/casas-interactivas privado
node scripts/comparar.mjs build/tapial privado
```

Blood es una versión muy temprana y cambia sin compatibilidad hacia atrás: al actualizarlo, vuelve a pasar estas pruebas.

## Qué no hace

Presupuesto, cine, jacuzzi, intimidad frente a vecinos, coches, árboles y jardín siguen solo en `casas-interactivas`. Los muros curvos se aproximan con tiras rectas. Las comprobaciones son geometría y los límites que se escriban en `norma`; no sustituyen a un arquitecto ni al planeamiento municipal.

## Código

`plano` rectángulos · `modelo` formato · `validar` · `compilar` muros y terreno · `medir` · `andar` recorrido · `comprobar` · `editar` lotes y deshacer · `malla` y `pintar` 3D · `dibujo` y `letra` plano · `glb` · `servidor` MCP · `main` órdenes
