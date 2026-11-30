#!/bin/sh
set -eu
out=$1
version=$(cat VERSION)
# The release version is independent of Git and works in source archives.
case "$version" in *[!0-9A-Za-z.-]*) echo 'Invalid VERSION' >&2; exit 1 ;; esac
printf '%s\n' "$version" | LC_ALL=C grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$' || { echo 'Invalid VERSION' >&2; exit 1; }
revision=unknown
if test "$(git rev-parse --show-toplevel 2>/dev/null || true)" = "$(pwd -P)"; then
    revision=$(git rev-parse --verify HEAD 2>/dev/null || printf unknown)
fi
dirty=false
if test "$revision" != unknown && test -n "$(git status --porcelain --untracked-files=normal)"; then dirty=true; fi
# Controlled source exports have no Git history. Accept validated build-time
# provenance only there; an actual checkout remains authoritative.
if test "$revision" = unknown && test -n "${NEBULA_SOURCE_REVISION:-}"; then
    case "$NEBULA_SOURCE_REVISION" in *[!0-9a-f]*) echo 'Invalid source revision' >&2; exit 1 ;; esac
    printf '%s\n' "$NEBULA_SOURCE_REVISION" | LC_ALL=C grep -Eq '^[0-9a-f]{40}$' || { echo 'Invalid source revision' >&2; exit 1; }
    revision=$NEBULA_SOURCE_REVISION
    dirty=${NEBULA_SOURCE_DIRTY:-true}
    case "$dirty" in true|false) ;; *) echo 'Invalid source dirty flag' >&2; exit 1 ;; esac
fi
mkdir -p "$(dirname "$out")"
printf '#define NEBULA_BUILD_VERSION "%s"\n#define NEBULA_BUILD_REVISION "%s"\n#define NEBULA_BUILD_DIRTY %s\n' "$version" "$revision" "$dirty" > "$out.tmp"
if test -f "$out" && cmp -s "$out.tmp" "$out"; then rm "$out.tmp"; else mv "$out.tmp" "$out"; fi
