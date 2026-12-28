#!/usr/bin/env bash
set -euo pipefail

version=$(cat out/install-version.txt)
if [[ ! $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "Invalid CMake project version: $version" >&2
  exit 1
fi

if [[ -n ${CI_COMMIT_TAG:-} ]]; then
  if [[ $CI_COMMIT_TAG != "v$version" ]]; then
    echo "Tag $CI_COMMIT_TAG does not match CMake version (expected v$version)" >&2
    exit 1
  fi
else
  version="$version-main.${CI_PIPELINE_IID:?}"
fi

test -x out/install/bin/PhysicsSimApp
commit_time=$(git show -s --format=%ct "${CI_COMMIT_SHA:?}")
name="PhysicsSimApp-$version-$(uname -s | tr '[:upper:]' '[:lower:]')-$(uname -m)"
archive="$name.tar.gz"
mkdir -p out/release
tar --sort=name --mtime="@$commit_time" --owner=0 --group=0 --numeric-owner \
  --transform="flags=r;s,^install,$name," -C out -czf "out/release/$archive" install
printf '%s\n' "$version" > out/release-version.txt

cd out/release
sha256sum "$archive" > "$archive.sha256"
