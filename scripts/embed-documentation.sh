#!/bin/sh
set -eu
out=$1
shift
mkdir -p "$(dirname "$out")"
{
    printf 'static constexpr DocumentationEntry kDocumentation[] = {\n'
    for file in "$@"; do
        topic=$(basename "$file" .md)
        printf '{"%s", "%s",\n' "$topic" "$file"
        sed 's/\\/\\\\/g;s/"/\\"/g;s/^/"/;s/$/\\n"/' "$file"
        printf '},\n'
    done
    printf '};\n'
} > "$out.tmp"
if test -f "$out" && cmp -s "$out.tmp" "$out"; then rm "$out.tmp"; else mv "$out.tmp" "$out"; fi
