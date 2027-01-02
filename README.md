# Bloodbrick

House design engine for agents, written in [Blood](https://github.com/anomalyco/blood). An agent describes the house as JSON; Bloodbrick raises the walls, measures it, checks that it follows the rules and can be walked through, and returns images.

The name is literal: a brick made with Blood.

![The desktop app with a house designed by an agent](samples/app.png)

It can be used as a desktop app for Linux and Windows, from any agent through MCP, or from the command line.

## Desktop app

- **Exterior** and **cutaway** in 3D, an editable **plan**, and the house on its **plot**.
- The houses of the folder are listed on the left. The icon next to the name, or Ctrl+B, hides the list.
- In Solar, say where the house is, move the sun by day and hour to see its shadows in 3D, and see what solar panels on each roof could produce. In Plot, add the streets and buildings around it, which also cast shadows.
- In the plan, drag furniture, doors and windows, or the edges of a selected room to move its walls. Everything can be undone.
- **Structure** in 3D or over the plan, colored by how hard each piece works, with a stress test.
- **Ground**: contour map before and after, dig and fill, footings and a section, with the steps to dig and the soil that moves. It reads the surveyor's file from the houses folder.
- The price, the areas and the problems are updated with each change.
- Work in the house from your own agent through MCP (see below). Its edits enter the open house as one undo step, and a small chip shows when it is connected.
- `Connect Claude Desktop` writes the MCP setup for Claude Desktop. Other MCP agents can be connected the same way.
- **Notes** let you point at things and say what you want. In Walk press P (or right click), and in Exterior or Cutaway right-click an element, to pin it; or use Draw to draw freehand over the view. While you draw, the text box of the note is open and has the keyboard: say what you want with any dictation tool ([Hex](https://github.com/anomalyco/hex), or Win+H on Windows), or type it, also with the button down. Each note has a number, its element label, its text and, when an agent answers, the answer under it. Notes stay while you move between views, are cleared when another house is opened, and are not saved in the house or in undo. The NOTES list is in the Walk panel and in the side panel of the 3D views; N in Walk frees the mouse and opens the text box of the last pin. **Send to agent** wakes an agent waiting in `app_wait` (shown while an agent is connected), and **Copy for agent** puts the house, a saved PNG with the marks and the notes on the clipboard for any agent, keeping the last 10 pictures in the cache folder.

Everything in the window works without internet.

Each change on GitHub builds the app for both systems: Actions, last run of `app`, Artifacts. To build it on Linux with Podman:

```sh
scripts/linux/run.sh scripts/linux/test.sh       # tests of the engine and the app
scripts/linux/run.sh scripts/linux/package.sh    # build/bloodbrick-linux.tar.gz
scripts/linux/run.sh scripts/linux/shot.sh house.json "--show plan=plan"   # screenshot in build/plan.png
mkdir -p build/studio && scripts/linux/run.sh build/bloodbrick-app studio samples/showcase.json samples/showcase-cameras.txt build/studio   # the 3D from fixed cameras, and the milliseconds of each
```

### NixOS

The flake builds the app and the command line from source, for `x86_64-linux`:

```sh
nix run github:yagohdezg/bloodbrick                 # the app, without installing it
nix profile install github:yagohdezg/bloodbrick     # bloodbrick-app, bloodbrick and the entry in the menu
```

Or in the flake of the system:

```nix
{
  inputs.bloodbrick.url = "github:yagohdezg/bloodbrick";

  outputs = { nixpkgs, bloodbrick, ... }: {
    nixosConfigurations.laptop = nixpkgs.lib.nixosSystem {
      modules = [
        ./configuration.nix
        { environment.systemPackages = [ bloodbrick.packages.x86_64-linux.default ]; }
      ];
    };
  };
}
```

`nix flake update bloodbrick` brings the newest version. To work on it, `nix develop` has everything that `scripts/blood` needs, also to build and test the window without the container.

`MESA: error: failed to connect to vdrm backend` in the terminal is harmless: it is the driver of Mesa for Arm Mali cards finding that the card is not one of its own.

If the 3D is slow, start the app with `BLOODBRICK_TIMINGS=1`: it names the graphics card and tells once a second how long each picture takes. With `BLOODBRICK_NO_CARD=1` it draws with the processor.

With a touchpad, most desktops ignore it while a key is held, so in Walk one could not look and walk at the same time. Turn off "Disable touchpad while typing" in the settings of the desktop.

The versions come from `scripts/blood` and `package.lock`. After changing `package.lock`, `nix build` fails and says the new hash: put it in `nix/blood.nix`.

## Using it from an agent

It is an MCP server over standard input and output. The folder is the only one it reads from and writes to.

```json
{ "mcpServers": { "bloodbrick": { "command": "/path/to/bloodbrick", "args": ["mcp", "/path/to/my-houses"] } } }
```

### Connect Claude Code, Codex or OpenCode

Use the `bloodbrick` program (not `bloodbrick-app`) as the MCP server. With a copy in `~/.local/bin/bloodbrick` (or the path where you installed it):

- **Claude Code**:
  ```sh
  claude mcp add bloodbrick -- /path/to/bloodbrick mcp /path/to/my-houses
  ```
  Or in `~/.claude.json` (or a project `.mcp.json`):
  ```json
  { "mcpServers": { "bloodbrick": { "command": "/path/to/bloodbrick", "args": ["mcp", "/path/to/my-houses"] } } }
  ```
- **Codex** in `~/.codex/config.toml`:
  ```toml
  [mcp_servers.bloodbrick]
  command = "/path/to/bloodbrick"
  args = ["mcp", "/path/to/my-houses"]
  enabled = true
  ```
- **OpenCode** in `~/.config/opencode/opencode.json`:
  ```json
  {
    "mcp": {
      "bloodbrick": {
        "type": "local",
        "command": ["/path/to/bloodbrick", "mcp", "/path/to/my-houses"],
        "enabled": true
      }
    }
  }
  ```

From the Nix flake (`nix profile install github:yagohdezg/bloodbrick`), the package installs both `bloodbrick` (MCP server and command line) and `bloodbrick-app` (the window). Point your agent at the installed `bloodbrick` in `~/.nix-profile/bin` (or wherever the profile puts it). To try it without installing:
```sh
nix shell github:yagohdezg/bloodbrick -c bloodbrick mcp /path/to/my-houses
```
For a config file, build it in a fixed place first: `nix build github:yagohdezg/bloodbrick -o bloodbrick`, then use `/path/to/bloodbrick/bin/bloodbrick`.

### Work in the running app

Open the window with `bloodbrick-app`, and start your agent with Bloodbrick as its MCP server. The agent can use `app` to see what is open (house file, unsaved changes, view, level, selected element, camera, what you look at in Walk, the numbered notes with their elements and answers, and a PNG of the window with the marks), `app_show` to change what you see (view, level, selection, 3D or Walk camera), `app_wait` to wait until you press **Send to agent** or a time passes and get the notes not done with a picture, `app_note` to mark a note done and/or write an answer under it ("pin 1" means note number 1), and `open` with `{"app": true}` to work on the house open in the window. From then on `edit`, `undo` and the other tools that change the house are applied by the app to its own house as one undo step and one version by the agent, with an optional `message`; reading tools take the app's current house first, and any unsaved work you do meanwhile is kept. `save` without a name saves it in its own file. A small chip in the window shows when an agent is connected. When no window is open, another house was opened, or two windows are open, the tools say what to do instead of editing something else. The built-in agent of the app keeps its private copy and never connects to the live window.

| Tool | What it does |
|---|---|
| `guide` | House format and how to work |
| `app`, `app_show` | See the running desktop app's house, view, selection, camera, notes and screenshot; change what it shows |
| `app_note`, `app_wait` | Answer or mark a note done; wait for the person's Send or a timeout and return the notes not done with a picture |
| `create`, `open`, `save`, `read` | The open house. `open` with `app: true` connects to the running app |
| `edit` | Batch of changes, all or none. Says which findings appear and which go away |
| `undo` | Up to 50 steps |
| `diff` | Compares the open house with another house file in the folder, in plain words |
| `check` | Each finding with its code, ids, measured value, limit, point and fix |
| `measure` | Areas, facade, windows, roof and earthworks |
| `budget` | Itemized price, with VAT, fees and taxes. `edit` says how much it goes up or down |
| `structure` | Designs beams, columns and footings, checks them, and tests them with more load or without a piece |
| `survey` | Reads a land survey (`.dxf`, `.csv`, `.txt`, `.xyz`, `.asc`, `.json`) and makes it the ground of the plot, with or without a house |
| `ground` | How to dig, step by step: volumes by soil, trucks, slopes, shoring, and each footing with its depth, soil and settlement |
| `view` | PNG: `plan`, `plot`, `exterior`, `cutaway`, `interior`, `structure`, `structure_plan`, `contours`, `finished_contours`, `dig`, `footings` or `section` |
| `export` | 3D model, `.glb` |

## Using it by hand

```sh
build/bloodbrick example > house.json
build/bloodbrick check house.json
build/bloodbrick budget house.json
build/bloodbrick diff before.json after.json  # what differs between two houses
build/bloodbrick view house.json plan.png
build/bloodbrick view house.json outside.png '{"view":"exterior","rotation":40}'
build/bloodbrick structure house.json concrete with-structure.json
build/bloodbrick export house.json house.glb
build/bloodbrick survey topography.dxf plot.json    # a plot without a house yet
build/bloodbrick ground house.json                  # how to dig
build/bloodbrick view house.json section.png '{"view":"section"}'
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

**It does not check** wind, earthquakes, joints, reinforcement of slabs and footings, punching or fire. Curved facades and very heavy layouts can end with errors that need a hand. It is a design aid: a structural engineer has to calculate and sign the real structure.

## Ground

![Section through the ground, the dig, the footings and the floors](samples/section.png)

- **Survey**: points, contour lines or height grids become a 0.5 m grid (coarser on large plots). Each height is a plane fitted to the nearest points in eight directions. To say how good it is, measured points are hidden one by one and worked out from the others.
- **Layers**: one or more boreholes, with 18 kinds of soil and the depth of the water. Bearing and stiffness come from the geotechnical study or, without it, from the low end of tables D.23 and D.25 of DB SE-C. Slopes and unsupported heights follow NTP 278, and swelling the tables of [V. Yepes, UPV](https://victoryepes.blogs.upv.es/2019/03/01/coeficiente-de-esponjamiento-en-movimiento-de-tierras/). NTP 278 does not cover sand and gravel: 3 m without a calculation is our own limit.
- **Dig**: topsoil, each floor from the deepest up, the sides sloped or shored if they would reach the neighbor, footings, fill, and what leaves. Volumes are measured by prisms and again by cross-sections, and must agree within 3% or 2 m³.
- **Footings**: each one goes down to a layer that can take it, at least 0.5 m deep, never on soil that was dug and put back. Its size meets the pressure of its layer and the weaker ones below, 25 mm of settlement counting its neighbors, and 1/500 between them. If they cover more than half of the house, a single slab is advised.

![Contour map of a made-up plot](samples/contours.png)

With `ground` in the house, the budget uses these volumes. **It does not check** retaining walls, slopes that slide as a whole, soil that swells or settles for years, or water flowing through the ground. It does not replace the geotechnical study, which is mandatory, or the engineer's calculation of deep digs and shoring.

## Building and testing

The first time, `scripts/blood` downloads Blood 0.0.25, verifies its checksum and uses Clang from nixpkgs. Everything is kept in `~/.local/state/bloodbrick/blood`.

```sh
scripts/blood build -o build/bloodbrick
scripts/blood test
node scripts/test-mcp.mjs build/bloodbrick
node scripts/test-live.mjs build/bloodbrick-app build/bloodbrick  # live link, hidden window (needs `nix develop` for the app libraries)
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

`rect` rectangles · `model` format · `validate` · `compile` walls and terrain · `measure` · `walk` walking route · `check` · `budget` · `edit` batches and undo · `diff` differences between houses · `stretch` moving walls · `sections`, `beam`, `structure` load paths, `design` checks, `propose` layouts and `frame` views of the structure · `soils` layers, `survey` import, `excavation` dig, `footings` and `ground_view` maps · `mesh` and `render` 3D · `railings` fall protection · `drawing`, `site_plan` and `font` plans · `glb` · `server` MCP · `main` command line

The desktop app is in `app/`: `state` what each action does · `view` how it looks · `picture` the house image · `settings` saved look · `claude_desktop` MCP setup · `run` other programs · `files` · `main` window loop
