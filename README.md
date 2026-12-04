# Nubols Agent

Nubols is a local AI agent for your files and workflows. Bring your own model,
work in the terminal, and let it explore a project, edit files and check results.
It also supports batch tasks, subagents, skills, MCP servers and scheduled hooks.

For a windowed interface, see [Nubols Desktop](https://github.com/Nubols/nubols-desktop).

<p align="center">
  <img src="docs/assets/nubols-desktop.png" alt="Nubols Desktop: a new session with the model picker and the composer over the nebula background" width="860">
</p>

| Repository | What it is |
| --- | --- |
| [nubols-agent](https://github.com/Nubols/nubols-agent) | This repository: the `nubols` program, its terminal UI and the Runtime API |
| [nubols-desktop](https://github.com/Nubols/nubols-desktop) | The desktop app for Windows and Linux, which runs this agent locally |
| [nubols-frontend](https://github.com/Nubols/nubols-frontend) | The shared runtime UI used by Desktop and [nubols.com](https://nubols.com) |

## Get started

Install on **Linux x86_64**, or inside **Ubuntu on WSL 2** on Windows:

```sh
curl -fsSL https://nubols.com/install.sh | bash
nubols
```

On **Windows**, run this in PowerShell. It installs Nubols in your default WSL
distribution and adds a `nubols` command to Windows that runs it there, in the
current folder:

```powershell
irm https://nubols.com/install.ps1 | iex
```

The installer adds `~/.local/bin` to supported shell startup files. Open a new
terminal if `nubols` is not found. Run `nubols update` to install later releases.
You can also download the archive and checksums from
[GitHub Releases](https://github.com/Nubols/nubols-agent/releases/latest).

### Build from source

On Ubuntu/Debian, install the build dependencies:

```sh
sudo apt-get install -y build-essential make libcurl4-openssl-dev libssl-dev git ca-certificates
```

From this checkout:

```sh
make -j2 nubols
./nubols
```

Inside Nubols, run `/auth` to connect a provider, then `/models` to choose a model.
Ask it to inspect your project or give it a small task. Model services may charge
separately. Run `./nubols doctor` if something does not work.

To run `nubols` from any directory:

```sh
install -Dm755 nubols ~/.local/bin/nubols
export PATH="$HOME/.local/bin:$PATH"
```

Add that PATH setting to your shell profile if needed.
[Installation](docs/installation.md) covers other platforms and updates. macOS
is experimental and has not been release-tested; native Windows is unsupported.

## Learn more

- [Quick start](docs/quickstart.md) and [documentation](docs/README.md)
- [Models and providers](docs/models.md)
- [Permissions and security](SECURITY.md)
- [Batch tasks](docs/batch.md) and [HTTP API](docs/api.md)
- [Contributing](CONTRIBUTING.md) and [architecture](docs/architecture/README.md)

## License

[MIT](LICENSE). Included dependencies retain their own licenses; see
[third-party notices](THIRD_PARTY_NOTICES.md).
