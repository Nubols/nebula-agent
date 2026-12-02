# Linux artifact compatibility

This is the portable Agent release contract, not the requirements of every local
build. Desktop adds GTK/WebKitGTK and native integration and has its own gate in
nubols-desktop. Public artifact hosting is a separate publication step.

## Linux release baseline

- Linux x86_64, baseline x86-64 ISA; no native CPU tuning.
- Ubuntu 22.04 build environment, pinned by image digest.
- glibc 2.35 baseline, libstdc++ providing GLIBCXX 3.4.30 and CXXABI 1.3.13,
  libcurl 4 (built against the baseline's 7.81 headers), OpenSSL 3 libcrypto.
- glibc/libcurl/OpenSSL remain dynamically linked. Install the distro's patched
  packages rather than copying private library builds beside the executable.
- CA certificates for HTTPS, Bash for shell commands, Git for tracked file edits.
  Git's shadow repository does not require the user's Git identity.
- Node/Python, clipboard helpers and a GUI are not Agent runtime dependencies.
- Landlock is optional for startup; requesting sandboxed Bash on an unavailable
  kernel fails explicitly rather than silently dropping confinement.

The initial candidate's actual highest glibc symbol is 2.34. The supported
distribution floor remains the tested Ubuntu 22.04 baseline, not an inferred
promise to support every older system with that one symbol version.

## Qualification matrix

`tests/compatibility/matrix.json` owns image pins and ABI ceilings. The same
binary is tested on Ubuntu 22.04/24.04, Debian 12/13 and Fedora 44. These containers
test userland compatibility, not separate kernels. Kernel tests boot pinned
Ubuntu cloud images in QEMU, including a Landlock-disabled guest configuration.

Candidate evidence includes kernels 5.15 and 6.8, confinement, allowed outside
reads, inotify, and PTY startup. This does not certify every kernel build or
terminal emulator. Alpine/musl, ARM64, macOS and native Windows are outside this
contract. WSL uses the Linux runtime; sandbox availability depends on its kernel.

Fedora's unversioned libcurl can produce a loader diagnostic about missing
version information when running a Debian/Ubuntu-linked artifact. The fixture
checks actual TLS and tool behavior; reports preserve loader diagnostics. This is a known
Fedora packaging diagnostic, not a failed symbol lookup. This release preserves
it rather than suppressing loader output; actual TLS/SSE and tools are tested on
Fedora. The certificate includes the diagnostic for downstream packagers.

## Build and test

The host needs Python 3, Docker Engine, OpenSSL CLI and binutils. The kernel test
helper contains QEMU, SSH and ISO tooling; no host QEMU installation is needed,
but `/dev/kvm` must be available. None of these test tools are installed for end
users. Run as a normal user, not root. Use a Docker Engine on the Linux test host
because fixtures use its loopback network namespace.

```sh
python3 scripts/release-linux.py --with-upgrade-fixture --output /tmp/nubols-release-candidate
python3 tests/compatibility/run.py \
  --artifact /tmp/nubols-release-candidate/artifact \
  --release /tmp/nubols-release-candidate \
  --output /tmp/nubols-userlands
docker build -f tests/compatibility/containers/vm.Dockerfile -t nubols-compat-vm:dev .
python3 tests/compatibility/vm.py \
  --artifact /tmp/nubols-release-candidate/artifact --output /tmp/nubols-kernels
python3 tests/compatibility/install_test.py --release /tmp/nubols-release-candidate \
  --previous /tmp/nubols-release-candidate/upgrade-fixture \
  --output /tmp/nubols-installer.json
python3 tests/compatibility/certify.py --release /tmp/nubols-release-candidate \
  --userlands /tmp/nubols-userlands/results.json --kernels /tmp/nubols-kernels/results.json \
  --installer /tmp/nubols-installer.json --output /tmp/nubols-qualification.json
```

Output directories must be new and outside the checkout. A clean source revision
is required for release builds; `--allow-dirty` is only for local experiments.
No command publishes, pushes, tags, restarts services or replaces workspaces.

Artifacts include the binary, provenance, build-package inventory, licenses and
checksums. Run tests on those exact bytes; rebuilding inside each target distro
does not establish artifact portability. Docker layers and VM disks stay in the
developer/CI cache, never Git. Current VM images total over a gigabyte; the repo
stores only their URLs and checksums.

## Installation contract

`scripts/install.sh` is non-interactive and never invokes sudo. It requires curl,
tar, sha256sum, flock and ordinary Linux shell utilities, plus Bash/Git for Agent
functionality. It accepts `--version`, `--prefix`, `--rollback` and `--uninstall`.
The default prefix is `~/.local`; user state remains separate and untouched.

Hosting must provide `latest.txt` and immutable
`vVERSION/nubols-linux-x86_64.tar.gz` plus `vVERSION/SHA256SUMS`. Checksums are
trusted through the release host's HTTPS connection; they are not independent
publisher signatures. Loopback HTTP is allowed only for local fixture hosting.

The installer validates checksums before extraction/execution, refuses unmanaged
destinations, stages on the destination filesystem, and atomically switches a
version pointer. It preserves the prior version for rollback. It does not install
system packages or overwrite an existing unmanaged manual installation.

## Permanent gate

Compatibility checks run locally or through an explicitly dispatched GitHub
workflow; no PR, main, tag or scheduled event starts them automatically. The
manual workflow checks the complete userland matrix and booted kernels.
Inspect ELF symbol ceilings and ISA notes,
then exercise TLS verification, SSE, file/Bash tools, authentication, saved history,
cancellation, process cleanup and installation. The installer suite includes
corrupt downloads, failed/interrupted installs, path handling and data retention.

The complete gate requires cross-version installer upgrade/rollback and reopening
retained v0.1.0 sessions. The builder's optional 0.0.0-fixture executable tests
installer version transitions; it is explicitly test-only, not a historical
release and never part of the publication archive. The retained session fixture
was recorded by a real v0.1.0 executable, including tool calls/results and usage
settings; its origin revision/checksum remain in the JSON. All content is synthetic.

A qualification certificate requires clean source, matching binary/archive
checksums, all five userlands, both guest kernels, the Landlock-disabled boot,
and installer lifecycle evidence. The workflow fails when any evidence is absent
or refers to different binary bytes. It produces qualified candidates, never
publishes or tags releases. A green userland smoke alone is not a release
certificate. Baseline-image updates require deliberate review; refresh patched
packages/builds while keeping the ABI ceilings and documenting any floor change.
