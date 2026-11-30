# Image input

Use an image-capable model. Start with one screenshot and ask a concrete question about it; attachments do not add image support to a text-only model.

## Paste in the terminal

The TUI supports image paste with Ctrl+V and Ctrl+Shift+V when the terminal
forwards those keys (including CSI-u and modifyOtherKeys encoding). Use Alt+V
if the terminal reserves them for its own clipboard shortcut. Each paste inserts `[Image 1]`,
`[Image 2]`, and so on. Numbers increase during a draft and reset after sending;
deleting an image does not renumber the remaining images.

## Windows Terminal setup

Windows Terminal normally handles paste itself, so screenshot pixels never
reach the TUI. Add this entry to its `actions` array to forward Ctrl+Shift+V
as the supported Alt+V image-paste shortcut, leaving Ctrl+V for ordinary text:

```json
{
  "command": { "action": "sendInput", "input": "\u001bv" },
  "keys": "ctrl+shift+v",
  "name": "Nebula: paste clipboard image"
}
```

This terminal binding applies to all programs in Windows Terminal; it sends
Alt+V rather than performing the terminal's ordinary text paste.

## Review draft attachments

Image markers are protected editor spans. Left/right navigation jumps across
the marker, and Backspace after `]` or Delete before `[` removes the whole
marker. Only markers still present when sending contribute images to the turn.

## Clipboard requirements and limits

WSL reads the Windows clipboard using PowerShell. Linux uses `wl-paste` on
Wayland or `xclip` on X11; install the matching utility for the desktop session.
A headless/SSH terminal needs access to a clipboard on its host; the terminal's
ordinary text paste protocol does not transmit screenshot pixels.

Clipboard PNGs are saved as private, uniquely named files under the runtime's
Nebula directory. Dropped draft images are cleaned up; sent images remain for
history/replay. Limits are 10 images, 10 MiB per image, and 25 MiB per draft.

## Saved attachments

The TUI and Runtime UI use the existing explicit `Attached files` footer to
reference saved files. `runtime/input_images` resolves supported image files
from that user input, validates format and size, and supplies neutral image
data to the OpenAI Responses, Chat Completions, and Anthropic adapters. Tool
results and background events are never interpreted as attachment requests.
Use a model that supports image input. Existing text-only messages retain
their wire format.

## Desktop input

Desktop image paste normally uses the WebView's paste event, with a native
clipboard fallback supplied by its host services. Screenshot pixels have no
original file path, so the Runtime API creates the backing file. Choosing an
existing Desktop file still references its original path without copying it.
