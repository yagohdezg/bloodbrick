# Bloodbrick

House design engine for agents, written in [Blood](https://github.com/anomalyco/blood). An agent describes the house as JSON; Bloodbrick raises the walls, measures it, checks that it follows the rules and can be walked through, and returns images.

The name is literal: a brick made with Blood.

![The desktop app with a house designed by an agent](samples/app.png)

It can be used as a desktop app for Linux and Windows, from any agent through MCP, or from the command line.

## Desktop app

- **Exterior** and **cutaway** in 3D, an editable **plan**, and the house on its **plot**.
- In the plan, drag furniture, doors and windows, or the edges of a selected room to move its walls. Everything can be undone.
- **Structure** in 3D or over the plan, colored by how hard each piece works, with a stress test.
- The price, the areas and the problems are updated with each change.
- Write or say what you want to change. An agent (Claude Code, installed separately) works on a copy with Bloodbrick's tools only, and you keep the result or undo it.
- Speech is turned into text on your computer with Whisper. What it heard waits in the box until you send it.

Everything works without internet except the agent and the one-time download of the voice model. The agent receives the open house and your request.

Each change on GitHub builds the app for both systems: Actions, last run of `app`, Artifacts. To build it on Linux with Podman:

```sh
scripts/linux/run.sh scripts/linux/test.sh       # tests of the engine and the app
scripts/linux/run.sh scripts/linux/package.sh    # build/bloodbrick-linux.tar.gz
scripts/linux/run.sh scripts/linux/shot.sh house.json "--show plan=plan"   # screenshot in build/plan.png
```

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
| `structure` | Designs beams, columns and footings, checks them, and tests them with more load or without a piece |
| `view` | PNG: `plan`, `plot`, `exterior`, `cutaway`, `interior`, `structure` or `structure_plan` |
| `export` | 3D model, `.glb` |

## Using it by hand

```sh
build/bloodbrick example > house.json
build/bloodbrick check house.json
build/bloodbrick budget house.json
build/bloodbrick view house.json plan.png
build/bloodbrick view house.json outside.png '{"view":"exterior","rotation":40}'
build/bloodbrick structure house.json concrete with-structure.json
build/bloodbrick export house.json house.glb
```

## Structure

![Structure of a house, colored by how hard each piece works](samples/structure.png)

Bloodbrick lays out a frame in steel, timber or concrete, hides it in the walls when it can, and chooses the smallest sections that work.

- **Loads** follow the real path: roof and slabs, beams, columns, walls, footings. Own weight, finishes, use and snow, with the factors of DB SE and SE-AE.
- **Checks**: steel by DB SE-A, timber by DB SE-M (as amended in 2009), masonry by DB SE-F, concrete by the Código Estructural, annex 19. Each check shows its value, its limit and its article.
- **Stress test**: multiply use and snow, or take a beam or column away, and see what fails.

The numbers are verified in three ways, every time:

1. Each beam is solved by two independent methods (stiffness and forces). They must agree.
2. The weight put on the house, measured from its areas, must be the weight that reaches the ground, and arrive in the right place. If not, it is an error.
3. The tests compare with published section tables, textbook beams, the buckling table of the rules and a frame done by hand.

**It does not check** wind, earthquakes, joints, reinforcement of slabs and footings, punching, settlement or fire. Curved facades and very heavy layouts can end with errors that need a hand. It is a design aid: a structural engineer has to calculate and sign the real structure.

## Building and testing

The first time, `scripts/blood` downloads Blood 0.0.25, verifies its checksum and uses Clang from nixpkgs. Everything is kept in `~/.local/state/bloodbrick/blood`.

```sh
scripts/blood build -o build/bloodbrick
scripts/blood test
node scripts/test-mcp.mjs build/bloodbrick
node scripts/structures.mjs build/bloodbrick /path/to/houses   # designs the structure of each house and checks it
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

It has no rules for cinemas, hot tubs, privacy from neighbors, cars, trees or gardens. Curved walls are approximated with straight strips. The checks cover geometry and the limits written in `rules`; they do not replace an architect, a structural engineer or the municipal planning rules. Prices are an estimate based on Spanish references for 2026.

## Code

`rect` rectangles · `model` format · `validate` · `compile` walls and terrain · `measure` · `walk` walking route · `check` · `budget` · `edit` batches and undo · `stretch` moving walls · `sections`, `beam`, `structure` load paths, `design` checks, `propose` layouts and `frame` views of the structure · `mesh` and `render` 3D · `railings` fall protection · `drawing`, `site_plan` and `font` plans · `glb` · `server` MCP · `main` command line

The desktop app is in `app/`: `state` what each action does · `view` how it looks · `picture` the house image · `agent` and `voice` · `run` other programs · `files` · `main` window loop
