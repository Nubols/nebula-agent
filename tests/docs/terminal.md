# TUI resize validation

`make rapid_resize_test` uses Python's standard library and a real PTY with an
isolated localhost mock provider. It applies 65 abrupt width/height changes at
12.5 Hz, checks that text keeps streaming during the drag,
and verifies the final displayed logical paragraph and persisted answer exactly.
The live answer uses the alternate screen with explicit row positions and
autowrap disabled. Finished output is committed once to normal scrollback.
The lightweight screen model checks that transition but does not model every
terminal's viewport, scrollback or Unicode behavior.

`make terminal_position_test` reproduces four HTTP errors and a command result,
then verifies that earlier output and the submitted prompt keep the same rows
through thinking and completion, while the composer remains at the bottom.
A cursor report with a different viewport origin keeps the submitted prompt
on its visible row; bytes typed during that query are preserved. Idle input
uses the normal buffer, with no bottom pinning.
It also checks the pastel red error labels in the live snapshot.

For additional validation with xterm's actual reflow and viewport implementation,
the optional target needs **Node.js or Bun and `@xterm/headless`**. These are
test-only dependencies; the agent and ordinary test suite do not use them.
For example, with Bun:

```bash
mkdir -p profiling/build/terminal
bun add --cwd profiling/build/terminal @xterm/headless
make tui_terminal_reflow_test TUI_JS=bun
```

The target records output and resizes under ignored `profiling/build/terminal`,
then replays them through xterm, checks live viewport text after complete frames,
and checks that the complete paragraph appears exactly once in normal scrollback. It does not modify production libraries or access user chats. No packages
are installed automatically by Make. Actual terminal applications can differ;
manual rapid resizing remains useful alongside these checks.
