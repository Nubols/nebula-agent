# Skills, commands and rules

Three kinds of Markdown files in a `.nebula` folder shape what the agent knows and does, without touching code:

| | Rules | Skills | Commands |
| --- | --- | --- | --- |
| Folder | `.nebula/rules/*.md` | `.nebula/skills/<name>/SKILL.md` | `.nebula/commands/*.md` |
| What it is | Guidance for every turn | A procedure the agent loads when relevant | A prompt you send by name |
| Used when | Always, in the system prompt | The model calls `load_skill` | You type `/name` |
| Example | "Run `make test` before finishing" | A release checklist | `/review src/auth.ts` |

Hooks start turns from events instead of from you; see [automation](automation.md). Agent profiles choose which of these a session uses; see [agent profiles](agents.md).

Each kind is looked up in `~/.nebula/` (yours, everywhere) and in every project `.nebula/` from your home folder down to the current directory. A closer file with the same name replaces a farther one, so a project can override your personal version.

## Rules — `.nebula/rules/*.md`

A rule is plain Markdown that Nebula adds to the system prompt on every turn. Use rules for what the agent should always know: what the project is, how to test it, conventions to follow.

```
.nebula/
  rules/
    01-project.md
    02-style.md
```

**Example — `01-project.md`:**

```markdown
This is a C++17 terminal agent. Build with `make -j2 nebula` and test with `make -j2 test`.
Prefer editing existing files to creating new ones. Do not add comments that only restate the code.
```

Files apply in name order (prefix numbers when order matters), your global rules first. Edits apply on the next turn; no restart needed. Run `/rules` to see exactly which rules are active, in what order, and where each came from.

Project `AGENTS.md` files always apply too: each one covers its folder and everything below it, and a nested one loads when the agent works in that folder. An agent profile's body replaces your rule files unless the profile lists them under `rules:`; `AGENTS.md` files still apply.

## Skills — `.nebula/skills/<name>/SKILL.md`

A skill is a procedure the agent loads only when it needs it, which keeps the system prompt short. The agent sees each skill's name and description; when one fits the task, it calls `load_skill` to read the full text and follows it in the current turn.

Use skills for ways of working: review rubrics, debugging playbooks, release checklists, domain procedures.

```
.nebula/
  skills/
    code-review/
      SKILL.md
      references/checklist.md
    git-summary.md
```

**Example — `code-review/SKILL.md`:**

```markdown
---
name: code-review
description: Review code for correctness, security and missing tests
---

Review the change. List bugs first, then security problems, then missing tests.
Read references/checklist.md for the project's own rules.
```

`name` and `description` are required single-line fields. A skill folder can hold references, scripts and assets beside `SKILL.md`; `load_skill` returns the folder path, and the agent reads those files only when the skill tells it to. A flat `.nebula/skills/<name>.md` file also works.

To check that a skill was used, look for the `load_skill` call in the transcript: appearing in the list does not mean it was loaded. Select which skills a session can see with `/skills`.

## Commands — `.nebula/commands/*.md`

A command is a prompt you keep in a file and send with `/name`. The file's text becomes your message, with your arguments filled in. Commands work like [OpenCode's](https://opencode.ai/docs/commands/), so the same files work in both.

```
.nebula/
  commands/
    review.md          → /review
    explain.md         → /explain
    team/
      release.md       → /team/release
```

**Example — `review.md`:**

```markdown
---
description: Review a file for bugs
---
Review $1 for bugs and missing tests. Focus on $2.

Recent changes:
!`git diff --stat`
```

Running `/review src/auth.ts "error handling"` sends:

```text
Review src/auth.ts for bugs and missing tests. Focus on error handling.

Recent changes:
 src/auth.ts | 12 +++++++-----
```

### Placeholders

| In the file | Becomes |
| --- | --- |
| `$ARGUMENTS` | Everything you typed after the command name |
| `$1`, `$2`, … | One argument each; quotes group words (`"error handling"`). The highest-numbered one takes the rest of the line |
| No placeholder | Your arguments are added at the end, after a blank line |
| `` !`command` `` | The command's output (standard output and errors), run in the session's directory before the prompt is sent |

Arguments are filled in before shell blocks run, so `` !`git log --oneline -$1` `` with `/history 5` runs `git log --oneline -5`. Do not put arguments you did not write yourself inside a shell block. Shell blocks run without asking, with a 60-second limit; in sandbox mode their writes are confined like any other command. To run a single shell command directly, type `!command` in the composer instead.

### Options

All frontmatter fields are optional:

| Field | Effect |
| --- | --- |
| `description` | Shown in `/help`, `/commands` and completion |
| `agent` | Switches this chat to that [agent profile](agents.md) before sending, like `/agent` |
| `model` | Switches this chat to that model (`provider/model`, as listed in `/models`) before sending |
| `subagent: true` | Sends the prompt to a new background [subagent](subagents.md) instead, using `agent` and `model` if set, and keeps this chat free |

A command with the same name as a built-in (for example `/context`) replaces it. `/commands` lists your commands. Files are re-read when they change.

Only `.md` files are commands; other files in `.nebula/commands/` are ignored. To run a script from a command, call it in a shell block: `` !`./scripts/status.sh` ``.

## Where files are found

On each use, Nebula scans, from lowest to highest priority:

1. `~/.nebula/rules/`, `~/.nebula/skills/`, `~/.nebula/commands/`
2. Every `.nebula/` folder from your home folder down to the current directory
3. The current directory's `.nebula/`

For skills, the frontmatter `name` identifies the skill; for rules, commands and agents, the file name does. New, changed and deleted files are noticed without a restart. Malformed files are skipped and reported with their file and line; the HTTP capability catalog lists them with their sources.

### Project rules (`AGENTS.md`)

Every `AGENTS.md` from the filesystem root down to the working directory applies, outermost first. Working in a nested folder with a file tool loads that folder's `AGENTS.md`; folders the agent has not visited are not loaded. When a newly found or changed `AGENTS.md` would affect a pending file edit, Nebula sends the model the updated rules before running the edit. The agent should inspect a folder with a file tool before using Bash there, since paths inside shell commands are not read for this. A session remembers up to 32 visited folders; changing its directory resets them.
