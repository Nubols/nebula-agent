# Releases

This page is for maintainers. It explains how a Nebula Agent release is built,
published and delivered to `install.sh` and `nebula update`.

## Where releases live

Release files are attached to GitHub releases of this repository. Users never
see GitHub addresses: `https://nubols.com` redirects stable paths there
(`deploy/nginx/nubols.conf` in Nebula Cloud):

| Address | Redirects to |
| --- | --- |
| `https://nubols.com/install.sh` | `install.sh` of the latest release |
| `https://nubols.com/releases/agent/latest.txt` | `latest.txt` of the latest release |
| `https://nubols.com/releases/agent/v<version>/<file>` | that file of release `v<version>` |

Each release holds:

```
install.sh
latest.txt                       the version, for example 0.2.0
SHA256SUMS                       one line per archive
nebula-linux-x86_64.tar.gz       built on Ubuntu 22.04, runs on 22.04 and newer
nebula-darwin-arm64.tar.gz       macOS 13+, OpenSSL linked in (experimental)
nebula-darwin-x86_64.tar.gz      the same for Intel Macs (experimental)
```

"Latest" is GitHub's latest release: the newest published release that is not a
draft or pre-release. Publishing a release is therefore what updates users.
Downloads work only while this repository is public; GitHub refuses anonymous
downloads from private repositories.

## Local preparation and rehearsal

The coordinator builds Linux x86_64 candidates using the existing pinned
Ubuntu builder. It never starts hosted CI. Run from the Agent repository:

```sh
python3 scripts/release.py prepare --output /tmp/nebula-candidate
python3 scripts/release.py rehearse --candidate /tmp/nebula-candidate
```

Preparation runs tests, formatting and lint, then builds the candidate and an
older, explicitly test-only fixture. Rehearsal checks real install, update,
rollback, retained sessions, interrupted downloads and uninstall in an isolated
HOME. Evidence and artifacts stay outside the source repository.
`--allow-dirty` permits a local rehearsal but blocks uploading a draft.

For a clean, qualified Linux release, push the exact source revision and its
immutable tag to the intended public repository, then explicitly upload a draft:

```sh
python3 scripts/release.py draft --candidate /tmp/nebula-candidate \
  --repository OWNER/REPO --notes-file /path/to/release-notes.md
```

The draft command verifies candidate checksums, a clean matching source revision,
and successful installer evidence. It requires GitHub CLI authentication and an
existing remote tag. It does not create tags, publish the release, promote
latest, or run Actions. This coordinator uploads Linux only; macOS artifacts and
Desktop installers require their separate platform qualification. Publishing
a draft and testing through the real hosting remain separate release steps.

## Make a release

1. Set the new version in `VERSION`, commit, and push to `main`.
2. Run `make -j2 test` and the [installer check](#check-a-candidate-locally).
3. Run the **Release** workflow (Actions → Release → Run workflow) on `main`.
   It builds the Linux archive in the pinned Ubuntu 22.04 container, the macOS
   archives on GitHub's Apple Silicon and Intel runners, checks that the macOS
   binary links only system libraries, and creates a **draft** release
   `v<version>` with every file above.
4. Review the draft, then publish it. From then on new installs get it, and
   `nebula update` offers it.

To withdraw a bad release, mark it as a pre-release or delete it: "latest" falls
back to the previous release, and `nebula update --rollback` returns users to
the version they had.

## Check a candidate locally

```sh
python3 scripts/release-linux.py --with-upgrade-fixture --output /tmp/nebula-candidate
python3 tests/compatibility/install_test.py --release /tmp/nebula-candidate \
  --previous /tmp/nebula-candidate/upgrade-fixture
```

The test serves the candidate over loopback HTTP and checks a clean install,
reinstall, corrupt and interrupted downloads, `nebula update --check`, an update
from the fixture version, rollback and uninstall, all without touching your own
installation. To try the candidate by hand:

```sh
cd /tmp/nebula-candidate && python3 -m http.server 8765 --bind 127.0.0.1 &
sh scripts/install.sh --base-url http://127.0.0.1:8765 --prefix /tmp/nebula-try
/tmp/nebula-try/bin/nebula update --check
```

## How `nebula update` works

The binary embeds the `install.sh` it was released with. `nebula update` finds
its installation from its own path (`<prefix>/lib/nebula/versions/<version>/nebula`)
and runs that script with the same prefix. The installation records how it was
made (`install-method`, `release-base`, `source-repo`, `source-ref` in
`<prefix>/lib/nebula`), so an update uses the same hosting, or rebuilds the same
branch for a `--from-source` installation. Binaries that the installer did not
install refuse to update and say how to install a managed copy.
