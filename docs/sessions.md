# Sessions and conversation history

A session is one conversation with saved history and settings. It is separate from an agent profile: several sessions can use the same profile with independent contexts.

## Start and resume

Launch `nubols` in a project for a fresh unnamed conversation. It is persisted once it has content.

```sh
nubols --continue
```

The picker initially shows conversations whose working directories belong to this project. Nubols looks upward for the nearest Git entry or `.nubols` directory; without either it uses the launch workspace. Type to search titles, projects and transcripts. Press **Ctrl+Q** to switch between this project and all chats, **Ctrl+X** to stop a session's work and **Ctrl+S** to toggle its hooks. Escape clears the search, then starts a new conversation.

Inside the terminal, `/chats` opens the same picker on all chats, including unsaved ones; Ctrl+Q narrows it to this project. `/chats <query>` starts with that search. `/new` starts a fresh conversation. Use a new session for an unrelated task.

## Know where work happens

The working directory determines relative file paths and shell execution. `/cwd` shows it and the saved session paths; `!pwd` prints the shell directory.

The workspace root is also a write boundary in sandbox mode. It is not necessarily the same as a nested working directory. Launchers can set `--workspace` and `--nubols-dir` explicitly; see [runtime paths](config.md#runtime-paths).

Sessions with known missing directories cannot be continued until that directory is restored. Legacy sessions without enough path information appear as directory unknown and report a fallback when opened.

## Change the profile or model

```text
/agent
/agents
/agent reviewer
/agent default
/models
/effort
/config
```

`/agent` with no argument shows the current profile; it does not open a selector. A named profile must exist. Default clears the named selection. Changes affect subsequent requests; they do not rewrite an active provider request.

## Review, fork and compact

Use `/context` to inspect context usage, `/usage` for recorded usage, and `/compact` to shorten working context.

`/fork` creates and switches to another conversation through the latest assistant reply. The source stays intact. Use it to try a different approach.

Compaction summarizes older context and keeps the most recent part (about 15,000 tokens) and your latest message word for word. Before that, long outputs of old commands are cleared, keeping their exit code and log path. It is not a backup or a guarantee the model remembers every detail. Keep durable project guidance in [rule files](skills-commands-rules.md).

## Cancel and recover

Ctrl+C stops the active turn. Received partial text and completed tool results remain saved. It does not revert edits or commands that already completed. Inspect files before continuing.

A crash can preserve checkpoints without automatically resuming an interrupted tool. See [recovery](recovery.md). Local and Cloud histories remain in their respective environments; they do not synchronize automatically.
