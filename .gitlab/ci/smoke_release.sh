#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

if [[ $# != 1 || ! -f $1 ]]; then
  echo "Expected exactly one release archive" >&2
  exit 1
fi
cd -- "$(dirname -- "$1")"
archive=$(basename -- "$1")
if ! sha256sum -- "$archive" | cmp - "$archive.sha256"; then
  echo "Release checksum verification failed: $archive" >&2
  exit 1
fi

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
tar -xzf "$archive" -C "$work"
app="$work/${archive%.tar.gz}/bin/PhysicsSimApp"
if [[ ! -x $app ]]; then
  echo "Missing or non-executable packaged CLI: $app" >&2
  exit 1
fi

if ! libraries=$(ldd "$app" 2>&1) || [[ $libraries == *'not found'* ]]; then
  printf '%s\n' "$libraries" >&2
  echo "Packaged CLI has unresolved runtime libraries" >&2
  exit 1
fi

cd "$work"
"$app" ohm 12V 3A | tee ohm.log
grep -Fxq 'R = 4 Ohm' ohm.log
"$app" sim run --steps 10 --dt 0.125s --particles 1 | tee sim.log
grep -Fxq 'steps: 10 x 0.125s -> t=1.25s' sim.log
