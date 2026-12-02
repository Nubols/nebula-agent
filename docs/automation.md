# Automate work

Choose the trigger first. Batch handles one invocation; hooks start turns in an already-running Nubols process.

## Pick a mechanism

| Need | Use |
| --- | --- |
| One task from a script or CI | [Batch](batch.md) |
| Repeating interval or time | Cron hook |
| File changes | File hook |
| HTTP events | Webhook hook with `nubols --serve` |
| Telegram messages | Telegram hook |
| Part of a current task | [Subagent](subagents.md) |

Hooks do not install a daemon, wake a stopped machine or keep a laptop on. Keep the runtime running under your supervisor, or use a hosted environment.

## Try an interval hook

Start in a project with a working provider. Add this entry to `.nubols/hooks.json`, preserving existing entries:

```json
{
  "hooks": [
    {
      "name": "project-reminder",
      "event": "cron",
      "every": "1h",
      "default": true,
      "prompt": "Report that the hourly reminder fired. Do not modify files."
    }
  ]
}
```

Keep the TUI running on Default. The event runs a turn in its default conversation and can consume model usage without a human message. Remove the entry afterward; sources reconcile while running.

For a named profile, list the hook in its `hooks:` selector and enable the tools the task needs. Defining a profile does not start a live session.

## Decide where events go

Named hooks go to live sessions claiming their name. `default: true` additionally sends to the default session: the currently open chat in TUI mode, or the fixed `default` chat in serve mode. Unnamed hooks go only to the default session.

Multiple subscribed sessions can receive the same event. Avoid adding a default target if you want only one named subscriber. Subagents do not subscribe to external hooks.

## Add a webhook

Webhooks require server mode, a configured hook path and the Runtime API bearer token. A third-party event service may need an adapter to supply that authentication.

See [hook fields and examples](hooks.md) for payloads, templates and filters. The server binds loopback by default; public exposure is a separate deployment decision.

## Verify

Trigger a harmless event, check the intended session history, and confirm no unintended sessions ran. Check usage and approvals, and remove trial hooks afterward.

Ask [Configurer](configure-by-asking.md) to clarify trigger, scope, tools and routing before creating an automation.
