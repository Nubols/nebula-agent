# Nebula Agent

Nebula is a native C++17 agent runtime. Give it a task in plain language and it can read and edit files, execute commands, use connected tools, and check results. You choose the model provider and permissions.

Begin with [installation](installation.md), [connect a model](models.md), and [your first task](tui.md). Local use needs no Nubols account. Model services may charge separately.

## Choose how to run it

| Mode | Start it | Use it for |
| --- | --- | --- |
| Terminal | `nebula` | Interactive tasks, approvals and history |
| Batch | `nebula --batch "your task"` | One task from a script or job |
| HTTP server | `nebula --serve` | Desktop/browser clients, integrations and webhooks |

Normal terminal launches do not open an HTTP listener. Redirecting stdin does not enable HTTP or batch: select the mode explicitly. Desktop supervises a local runtime; Cloud hosts one in a remote Linux workspace.

## How a task runs

```nebula-flow
A task arrives | You send a message, a batch request or an enabled hook event.
The session resolves its setup | Model, agent profile, rules, tools and permissions are selected.
The model works with tools | Nebula executes available calls, requests approval when required, and returns results to the model.
The result is saved | Messages and completed tool results are checkpointed in the conversation.
```

The tool step may repeat several times before the model answers. Different sessions can run concurrently. Persistent turns for the same chat are serialized, including across processes. Subagents work in separate child sessions, without receiving the entire parent transcript.

## Concepts you need

- **Workspace:** the filesystem root selected at launch. A session also has a working directory used for relative paths.
- **Session:** one conversation with history and resolved settings.
- **Agent profile:** a named Markdown definition selecting tools, capabilities and rules. It is not a separate machine.
- **Capabilities:** rules, skills, commands, hooks and MCP connections that extend the runtime.

Persistent data defaults to `~/.nebula`. Project configuration belongs in that project's own `.nebula` directory. These locations can differ; see [runtime paths](config.md#runtime-paths).

## Start small

Launch `nebula` in a project and ask:

> Inspect this project and explain how to run its tests. Do not edit files.

Review the tool calls and answer. Then request one focused change and its relevant check. A completed response is not proof of correctness: inspect the diff and test results.

Continue with [sessions](sessions.md), [files and tools](files.md), and [permissions](permissions.md).

## Extend it when needed

Use [agent profiles](agents.md) for roles and tool selection, [rules, skills and commands](skills-commands-rules.md) for guidance, and [MCP](mcp.md) for external tools.

[Automation](automation.md) can start turns on schedules, file changes, Telegram messages or authenticated HTTP events. The runtime must stay running; a hook does not install a system service.

To configure by conversation, use `/agent configurer`. It inspects the setup, clarifies missing requirements, changes it and verifies the result. See [configure by asking](configure-by-asking.md).
