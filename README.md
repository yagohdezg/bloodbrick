# Bloodbrick

House design engine for agents, written in [Blood](https://github.com/anomalyco/blood). An agent describes the house as JSON; Bloodbrick raises the walls, measures it, checks that it follows the rules and can be walked through, and returns images.

The name is literal: a brick made with Blood.

![A house designed by an agent using only these tools](samples/agent-exterior.png)

## Using it from an agent

It is an MCP server over standard input and output. The folder is the only one it reads from and writes to.

```json
{ "mcpServers": { "bloodbrick": { "command": "/path/to/bloodbrick", "args": ["mcp", "/path/to/my-houses"] } } }
```

| Tool | What it does |
|---|---|
| `guide` | House format and how to work |
| `create`, `open`, `save`, `read` | The open house |
| `edit` | Batch of changes, all or none. Says which findings appear and which go away |
| `undo` | Up to 50 steps |
| `check` | Each finding with its code, ids, measured value, limit, point and fix |
| `measure` | Areas, facade, windows, roof and earthworks |
| `budget` | Itemized price, with VAT, fees and taxes. `edit` says how much it goes up or down |
| `view` | PNG: `plan`, `plot`, `exterior`, `cutaway` or `interior` |
| `export` | 3D model, `.glb` |

## Using it by hand

```sh
build/bloodbrick example > house.json
build/bloodbrick check house.json
build/bloodbrick budget house.json
build/bloodbrick view house.json plan.png
build/bloodbrick view house.json outside.png '{"view":"exterior","rotation":40}'
build/bloodbrick export house.json house.glb
```

## Building and testing

The first time, `scripts/blood` downloads Blood 0.0.25, verifies its checksum and uses Clang from nixpkgs. Everything is kept in `~/.local/state/bloodbrick/blood`.

```sh
scripts/blood build -o build/bloodbrick
scripts/blood test
node scripts/test-mcp.mjs build/bloodbrick
scripts/install.sh        # builds, tests and installs ~/.local/bin/bloodbrick, the one agents use
```

Bloodbrick follows the design of an earlier JavaScript engine. To compare them (`private/` is not in git: it holds a real plot):

```sh
node scripts/export.mjs /path/to/original-engine private
node scripts/compare.mjs build/bloodbrick private
```

One difference is expected: Bloodbrick counts windows that open onto a porch as exterior glazing, and the original engine does not.

Blood is at a very early stage and changes without backward compatibility: run these tests again after updating it.

## What it does not do

It has no rules for cinemas, hot tubs, privacy from neighbors, cars, trees or gardens. Curved walls are approximated with straight strips. The checks cover geometry and the limits written in `rules`; they do not look at the structure or replace an architect or the municipal planning rules. Prices are an estimate based on Spanish references for 2026.

## Code

`rect` rectangles · `model` format · `validate` · `compile` walls and terrain · `measure` · `walk` walking route · `check` · `budget` · `edit` batches and undo · `mesh` and `render` 3D · `railings` fall protection · `drawing`, `site_plan` and `font` plans · `glb` · `server` MCP · `main` command line
