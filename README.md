# Bloodbrick

Motor de casas para agentes, escrito en [Blood](https://github.com/anomalyco/blood). Un agente describe la casa en JSON; Bloodbrick levanta los muros, mide, comprueba que cumple la norma y que se puede recorrer a pie, y devuelve imágenes. Sigue el diseño del núcleo de `casas-interactivas`.

El nombre es literal: un ladrillo hecho con Blood.

## Usarlo desde un agente

Es un servidor MCP por entrada y salida estándar. La carpeta es la única en la que lee y escribe.

```json
{ "mcpServers": { "bloodbrick": { "command": "/home/t3/.local/bin/bloodbrick", "args": ["mcp", "/ruta/a/mis-casas"] } } }
```

| Herramienta | Qué hace |
|---|---|
| `guia` | Formato de la casa y forma de trabajar |
| `crear`, `abrir`, `guardar`, `leer` | La casa abierta |
| `editar` | Lote de cambios, todos o ninguno. Dice qué fallos aparecen y cuáles se van |
| `deshacer` | Hasta 50 pasos |
| `comprobar` | Cada fallo con código, ids, medida, límite, punto y arreglo |
| `medir` | Superficies, fachada, ventanas, tejado y tierras |
| `presupuesto` | Precio por partidas, con IVA, honorarios e impuestos. `editar` dice cuánto sube o baja |
| `ver` | PNG: `plano`, `parcela`, `exterior`, `corte` o `interior` |
| `exportar` | Modelo 3D `.glb` |

## Usarlo a mano

```sh
build/bloodbrick ejemplo > casa.json
build/bloodbrick comprobar casa.json
build/bloodbrick presupuesto casa.json
build/bloodbrick ver casa.json plano.png
build/bloodbrick ver casa.json fuera.png '{"vista":"exterior","giro":40}'
build/bloodbrick exportar casa.json casa.glb
```

## Compilar y probar

`scripts/blood` descarga la primera vez Blood 0.0.25, comprueba su suma y usa Clang de nixpkgs. Lo guarda todo en `~/.local/state/bloodbrick/blood`.

```sh
scripts/blood build -o build/bloodbrick
scripts/blood test
node scripts/probar-mcp.mjs build/bloodbrick
scripts/instalar.sh        # compila, prueba y deja ~/.local/bin/bloodbrick, el que usan los agentes
```

Para comparar con el motor original (`privado/` no entra en git: lleva la parcela real):

```sh
node scripts/exportar.mjs ~/.t3/projects/casas-interactivas privado
node scripts/comparar.mjs build/bloodbrick privado
```

Blood es una versión muy temprana y cambia sin compatibilidad hacia atrás: al actualizarlo, vuelve a pasar estas pruebas.

## Qué no hace

Las reglas de cine y jacuzzi, la intimidad frente a vecinos, los coches, los árboles y el jardín siguen solo en `casas-interactivas`. Los muros curvos se aproximan con tiras rectas. Las comprobaciones son geometría y los límites que se escriban en `norma`; no miran la estructura ni sustituyen a un arquitecto ni al planeamiento municipal. Los precios son una estimación con referencias de España en 2026.

## Código

`plano` rectángulos · `modelo` formato · `validar` · `compilar` muros y terreno · `medir` · `andar` recorrido · `comprobar` · `presupuesto` · `editar` lotes y deshacer · `malla` y `pintar` 3D · `barandas` protecciones · `dibujo`, `solar` y `letra` planos · `glb` · `servidor` MCP · `main` órdenes
