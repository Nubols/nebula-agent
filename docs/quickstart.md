# Quick start

Prebuilt downloads and the website installer are not published yet. Use the
source-build instructions below until the first release is available.

From nothing to a first task in about five minutes.

## 1. Install

On Linux or in WSL 2 on Windows:

```sh
curl -fsSL https://nubols.com/install.sh | bash
```

Or build from source (Ubuntu, Debian, WSL):

```sh
sudo apt-get install -y build-essential make libcurl4-openssl-dev libssl-dev git ca-certificates
make -j2 nebula
install -Dm755 nebula ~/.local/bin/nebula
```

On macOS, see [building on macOS](installation.md#build-on-macos).

## 2. Connect one model

Pick whichever you already have. Each takes one command inside Nebula; start it with `nebula` in any project directory.

| You have | Run | Then pick in `/models` |
| --- | --- | --- |
| A ChatGPT plan | `/auth chatgpt` (opens your browser) | Any ChatGPT model |
| Claude Code, signed in | `/auth claude` (checks the `claude` CLI) | `Claude Haiku 5.5` or another Claude model |
| An OpenRouter key | `/auth openrouter`, paste the key | Any OpenRouter model |
| An OpenCode Go key | `/auth opencode`, paste the key | Any OpenCode Go model |
| Ollama running locally | `/auth ollama` (checks the server) | An installed model with tool support |
| An Anthropic or OpenAI API key | Add `provider`, `model` and `api_key` to `~/.nebula/config.json` ([example](models.md)) | |

Keys are typed into a masked prompt and saved owner-only; `/auth` asks before replacing an existing sign-in. For Ollama, give the model a context window of at least 16,384 tokens (`num_ctx`), since Nebula's instructions and tools use about 4,000.

## 3. Check it

```sh
nebula doctor
```

Every line should be `ok` or `--` (not set up). A `fail` line says what to fix.

## 4. Run a task

```sh
cd /path/to/your/project
nebula
```

Ask for something small and checkable, such as "Find the function that parses dates and add a test for leap years." Nebula reads files, proposes edits and asks before running commands. Use `/context` to see how much of the window is used, `/usage` for tokens and cost, and `/chats` to come back later.

To run without the terminal UI:

```sh
nebula --batch "Summarize what this project does" --output json --max-cost 0.25
```

## Next

- [Choose permissions and the sandbox](permissions.md)
- [Providers, context windows and prices](models.md)
- [Agent profiles](agents.md) and [skills, commands and rules](skills-commands-rules.md)
