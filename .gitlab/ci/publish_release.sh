#!/usr/bin/env bash
set +x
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

cd out/release
sha256sum "$archive" > "$archive.sha256"
registry="${CI_API_V4_URL:?}/projects/${CI_PROJECT_ID:?}/packages/generic/PhysicsSimApp/$version"
remote_copy=$(mktemp)
trap 'rm -f -- "$remote_copy"' EXIT

check_remote_file() {
  local file=$1 status
  # GitLab may redirect downloads to object storage; curl confines Basic auth to the GitLab origin.
  status=$(curl --disable --silent --location --proto-redir '=http,https' \
    --user "gitlab-ci-token:${CI_JOB_TOKEN:?}" --output "$remote_copy" \
    --write-out '%{http_code}:%{num_redirects}' "$registry/$file") || {
    echo "Registry download failed for $file (curl exit $?)" >&2
    exit 1
  }
  case "$status" in
    404:0) return 1 ;;
    200:*)
      if ! cmp --silent -- "$file" "$remote_copy"; then
        echo "Registry content conflicts with local $file" >&2
        exit 1
      fi
      return 0 ;;
    *)
      echo "Registry download returned HTTP ${status%%:*} for $file" >&2
      exit 1
      ;;
  esac
}

files=("$archive" "$archive.sha256")
missing=()
for file in "${files[@]}"; do
  if ! check_remote_file "$file"; then
    missing+=("$file")
  fi
done

for file in "${missing[@]}"; do
  # An unsuccessful response may follow a committed upload; the next job checks before retrying.
  status=$(curl --disable --silent --header "JOB-TOKEN: ${CI_JOB_TOKEN:?}" \
    --upload-file "$file" --output /dev/null --write-out '%{http_code}' "$registry/$file") || {
    echo "Registry upload failed for $file (curl exit $?)" >&2
    exit 1
  }
  if [[ $status != 201 ]]; then
    echo "Registry upload returned HTTP $status for $file (expected 201)" >&2
    exit 1
  fi
done

if ((${#missing[@]})); then
  for file in "${files[@]}"; do
    if ! check_remote_file "$file"; then
      echo "Registry is missing $file after upload" >&2
      exit 1
    fi
  done
fi

for file in "${files[@]}"; do
  echo "Verified $registry/$file"
done
