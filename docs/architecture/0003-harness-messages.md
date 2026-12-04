# Harness messages

The harness adds its own text to conversations: framing for the user's
messages, notices, event headers and the subagent setup. This page lists every
case and when it fires. The short notes the model reads beside the user's own
words live in `include/runtime/harness_messages.hpp`.

## Rules

- **Never mix a note into the user's text.** A note that goes with a user
  message is stored in that message's `harness` field. `content` keeps exactly
  what the user wrote, so transcripts, the Web UI and the TUI show only that.
- **The model sees the note as a system reminder.** The context projection
  (`project_message_for_context`) sends `<system-reminder>\n<note>\n</system-reminder>\n\n<content>`.
  Providers accept one system prompt, at the start, so a mid-conversation note
  must ride in a user turn. The tag marks it as the harness's, not the user's.
- **Harness events are `event` messages, not user messages.** The UI renders
  them as notices or event rows, and `remote::event_content_for_model` frames
  them for the model.
- **Changing a text changes the projection of history that is already stored**
  and invalidates provider prompt caches for those chats. Reword sparingly.

## Inventory

| Text | Where it is written | Stored as | When it fires |
| --- | --- | --- | --- |
| Steering note: "The user sent this message while you were working…" | `harness::steering_note` | `harness` on a `user` message with `steered: true` | A message is steered (Web/API `POST /chat/:name/queue/:id/steer`). The running turn takes it before its next model request, or instead of ending. Nothing is stopped. |
| Interruption note: "The user stopped your previous response…" | `harness::interruption_note` | `harness` on a `user` message | The TUI steers (Ctrl+S): the TUI stops the turn and sends the queued message next. |
| "Automatic notice from Nubols, not from the user." | `harness::automatic_notice_prefix` | prefix added at projection to `event` messages (`event: terminal` or `subagent`) | A background terminal or subagent finishes. It joins the running turn before the next request, or starts a turn in an idle chat. |
| Terminal notice body (exit code, last lines) | `terminals.cc` `notice_text` | `event` content | Same as above, for terminals. |
| Subagent completion body | `subagent.cc` `subagent_terminal_prompt` | `event` content | Same as above, for subagents. |
| "An external event triggered this message." + Hook / Source / Prompt | `harness::triggered_event_header` | prefix added at projection to `event` messages | A hook (webhook, schedule, file watch…) starts a turn. |
| "A passive state event was recorded. It did not trigger an agent turn." | `harness::passive_event_header` | prefix added at projection to passive `event` messages | Recorded without a turn: see the next two rows. |
| "The user changed this session's working directory…" | `session.cc` `passive_session_cwd_event` | passive `event` | `/cwd`, `PUT /chat/:name/cwd`. |
| "The user applied/reverted workspace change…" | `changes.cc` `passive_workspace_change_event` | passive `event` (`silent`) | The user applies or reverts a change from the UI. |
| "Conversation memory summary replacing original messages a-b." | `context.cc` `effective_messages_for_session` | added at projection only | A compaction summary replaces older messages. |
| Subagent task framing: "You are a subagent created by a parent agent…" | `subagent.cc` `build_subagent_initial_messages` | the child chat's first `user` message | `create_subagent` starts a child. |
| "Write the final report from this subagent to its parent chat…" | `subagent_service.cc` | one-off request, not stored | A subagent finishes and its report is generated. |
| Background-run note on a `bash` result ("Do not wait for it…") | `bash.cc` | `note` field of a tool result | A command outlives its timeout, or starts with `background: true`. |
| "[Old output cleared to save context…]" | `context.cc` `pruned_command_result` | replaces a tool result at projection | Old long command outputs once the context grows. |

### Not conversation text

- **Title generation:** `chat_title.cc` sends its own one-off request.
- **Run limits:** "Run paused: …" messages are run errors shown to the user;
  the model never receives them.
- **Compaction prompt:** the summarizer instructions in `context.cc` are a
  separate request.

## Migration

Before steering joined running turns, the hook queue and the TUI wrote the old
interruption preamble into `content` and the user's text into
`display_content`. Old transcripts keep that shape. Clients show
`display_content` when it is present, and the model keeps seeing the stored
`content` unchanged.
