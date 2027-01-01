This is a Blood package (`package.blood` + `.blood` files).
Run `blood guide` for syntax/laws, `blood guide std` for typed stdlib signatures, and `blood guide list` for all topics.
Use `scripts/blood` instead of `blood`: it pins the version. Work in a git worktree, not in the main checkout.
Run `scripts/blood check` after edits and `scripts/linux/run.sh scripts/linux/test.sh` for the E2E tests (it builds the engine and app in the container and runs `scripts/test-mcp.mjs` and `scripts/test-live.mjs`).
We only want E2E tests — do not add unit tests (`*_tests.blood` or Blood `test` blocks); see [`CONTRIBUTING.md`](CONTRIBUTING.md).

## Design

Read [`DESIGN.md`](DESIGN.md) before changing anything a person sees: principles, colors, type, space, pieces and words. In short:

- The window is drawn in `app/src/view.blood`. Take every size and color from the names at its top; a bare number or hex color in a panel is a mistake.
- Build with the shared pieces before writing a new style, and draw icons as a `Sign`.
- Cyan is what is chosen and the one main button of each place. Red is only danger.
- After changing a value, change it in both places and run `node scripts/check-design.mjs`. Give `DESIGN.md` to any subagent that touches the window.

## Issue & Subagent Workflow

- **Epics → sub-issues:** Track multi-part features as parent GitHub issues labeled `epic`. Before implementing, investigate codebase touchpoints (using parallel research subagents when there are multiple epics or areas) and post findings on the epic if not already researched. Split an epic into self-contained child issues when appropriate, linking the sub-issue checklist on the parent epic and referencing the parent epic from each child issue.
- **DeepSeek implementation subagents:** Delegate individual issues in parallel via `delegate_task` with `isolation: "worktree"` using DeepSeek V4.1 Flash 1214 — prefer `opencode/deepseek-v4.1-flash-free` when available, or `opencode-go/deepseek-v4.1-flash` when OpenCode Go is active (the free slug rejects requests under OpenCode Go).
- **Subagent briefs & PRs:** Give each subagent a self-contained brief with the issue scope, exact files/touchpoints, and verification commands (`scripts/blood check`, `scripts/linux/run.sh scripts/linux/test.sh`, and `node scripts/test-mcp.mjs build/bloodbrick`). Do not ask subagents to write unit tests — add E2E assertions to `scripts/test-mcp.mjs` or `scripts/test-live.mjs` instead. Each issue lands in its own branch/PR referencing its issue (note base branch / merge order for stacked PRs).
