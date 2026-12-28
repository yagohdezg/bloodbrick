This is a Blood package (`package.blood` + `.blood` files).
Run `blood guide` for syntax/laws, `blood guide std` for typed stdlib signatures, and `blood guide list` for all topics.
Use `scripts/blood` instead of `blood`: it pins the version. Work in a git worktree, not in the main checkout.
Run `scripts/blood check` after edits and `scripts/linux/run.sh scripts/linux/test.sh` for the tests: those of `app/` need the container.

## Design system

The window is drawn in `app/src/view.blood`, and its sizes, lines and colors are named at the top of that file. Read that header before touching the view.

- Take every gap, pad, corner, line, control height, type size and color from those names. A bare number or hex color in a panel is a mistake.
- Build with the shared pieces (`card`, `soft`, `note_st`, `tile`, `chip`, `pills`, `button`, `sign_button`, `field_st`, `section`) before writing a new style.
- A strong line around white is pressed or typed in, a soft line only groups, and what is only read sits in a tile without a line. Whatever is pressed answers to the pointer with `hover_bg`.
- One filled red button at most in each place: what the person came there to do.
- A side panel is a column padded `PAD_PANEL` with `SP_8` between its cards: a title in `k.title` above the scroll, then `section` labels over groups of cards. A state or a count is a `chip`, a choice among a few is `pills`, and a text with its small buttons floating over the view or in a bar is `toolpill_st`.

## Issue & Subagent Workflow

- **Epics → sub-issues:** Track multi-part features as parent GitHub issues labeled `epic`. Before implementing, investigate codebase touchpoints (using parallel research subagents when there are multiple epics or areas) and post findings on the epic if not already researched. Split an epic into self-contained child issues when appropriate, linking the sub-issue checklist on the parent epic and referencing the parent epic from each child issue.
- **DeepSeek implementation subagents:** Delegate individual issues in parallel via `delegate_task` with `isolation: "worktree"` using DeepSeek V4.1 Flash 1214 — prefer `opencode/deepseek-v4.1-flash-free` when available, or `opencode-go/deepseek-v4.1-flash` when OpenCode Go is active (the free slug rejects requests under OpenCode Go).
- **Subagent briefs & PRs:** Give each subagent a self-contained brief with the issue scope, exact files/touchpoints, and verification commands (`scripts/blood check`, `scripts/linux/run.sh scripts/linux/test.sh`, plus `scripts/test-mcp.mjs` if engine/MCP changed). Each issue lands in its own branch/PR referencing its issue (note base branch / merge order for stacked PRs).
