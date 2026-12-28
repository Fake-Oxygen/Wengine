#!/usr/bin/env bash
set +x
set -euo pipefail

version=$(cat out/release-version.txt)
cd out/release
archives=("PhysicsSimApp-$version-"*.tar.gz)
if [[ ${#archives[@]} != 1 || ! -f ${archives[0]} ]]; then
  echo "Expected exactly one release archive for $version" >&2
  exit 1
fi
archive=${archives[0]}
if ! sha256sum -- "$archive" | cmp - "$archive.sha256"; then
  echo "Release checksum verification failed: $archive" >&2
  exit 1
fi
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
