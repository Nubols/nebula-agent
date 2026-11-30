# Versioning Nebula

`VERSION` is the single source of truth for the binary's release version. It
currently retains the existing runtime version, **0.1.0**. Runtime API version
`1` is independent: bump it only for an incompatible API contract.

Use semantic versions: patch for compatible fixes, minor for compatible features,
major for incompatible releases. During 0.x development, use a minor bump for
breaking changes. Prereleases such as `0.2.0-rc.1` are supported.

For a release, edit `VERSION`, record notable changes, run `make -j2 test`, commit,
and tag that commit `v<version>` (for example `v0.1.1`). Push the commit and tag
when releasing. Never reuse a published version or move its tag. Version changes belong to nebula-agent.

`make` embeds the version, Git HEAD revision, and whether tracked or non-ignored
untracked files are present. Dirty status does not change the release version.
Source archives without Git report revision `unknown`; they still build using
`VERSION`. `./nebula --version` prints JSON without initializing the TUI or
loading user configuration. `/version` in the HTTP API and Configurer inspection
use the same metadata. There is no timestamp, so identical source builds are
not changed just by rebuilding later.

The executable path describes the running binary, not a presumed checkout.
Configurer's indexed guides are embedded at build time and retrieved on demand
with its inspection tool. Moving just the binary keeps the guides available.
