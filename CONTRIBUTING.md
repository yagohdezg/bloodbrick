# Contributing to Bloodbrick

## Testing policy: E2E tests only

We **only** want end-to-end (E2E) tests in this repository.

- **Do not add unit tests.** Do not create `*_tests.blood` files or add Blood `test "..."` blocks that test internal functions or structs in isolation.
- **Test through real interfaces against compiled binaries.** New coverage belongs in the E2E test scripts under `scripts/`:
  - `node scripts/test-mcp.mjs build/bloodbrick` — starts the compiled `bloodbrick` MCP server and exercises tools end-to-end over JSON-RPC.
  - `node scripts/test-live.mjs build/bloodbrick-app build/bloodbrick` — starts both `bloodbrick-app` (headless) and `bloodbrick mcp` and verifies the live link (edits, views, screenshots, undo, save).
  - `scripts/windows/window.ps1` — opens the real Windows app window and verifies 3D rendering.

To build both binaries and run the full Linux E2E suite in the container:

```sh
scripts/linux/run.sh scripts/linux/test.sh
```

## Development workflow

- Work in a git worktree rather than the main checkout.
- Use `scripts/blood` instead of a global `blood` binary so the compiler version stays pinned.
- Run `scripts/blood check` after edits.
- Read [`DESIGN.md`](DESIGN.md) before changing anything in the desktop UI (`app/src/view.blood`), and run `node scripts/check-design.mjs` after changing design tokens.
- Run `scripts/linux/run.sh scripts/linux/test.sh` before opening a pull request.
