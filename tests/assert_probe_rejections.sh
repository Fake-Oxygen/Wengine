#!/bin/sh
set -eu

wrapper=$1
fixture_dir=$(mktemp -d)
trap 'rm -rf "$fixture_dir"' EXIT

cat >"$fixture_dir/probe" <<'EOF'
#!/bin/sh
case "$PROBE_FAILURE" in
  exit-0) exit 0 ;;
  exit-1) echo 'fixture exit failure' >&2; exit 1 ;;
  abort) echo 'fixture unrelated abort' >&2; kill -ABRT "$$" ;;
  sanitizer) echo 'ERROR: AddressSanitizer: fixture failure' >&2; kill -ABRT "$$" ;;
  exit-134)
    echo 'Assertion failed: (false && "wengine assert probe: intentional failure")' >&2
    exit 134
    ;;
esac
EOF
chmod +x "$fixture_dir/probe"

expect_failure() {
  if output=$(PROBE_FAILURE="$1" sh "$wrapper" "$2" 2>&1); then
    printf '%s: wrapper incorrectly accepted fixture\n%s\n' "$1" "$output" >&2
    exit 1
  fi
  if ! printf '%s\n' "$output" | grep -Fiq -- "$3"; then
    printf '%s: missing diagnostic: %s\n%s\n' "$1" "$3" "$output" >&2
    exit 1
  fi
}

expect_failure exit-0 "$fixture_dir/probe" 'process result: 0'
expect_failure exit-1 "$fixture_dir/probe" 'fixture exit failure'
expect_failure missing "$fixture_dir/missing" 'No such file or directory'
expect_failure abort "$fixture_dir/probe" 'fixture unrelated abort'
expect_failure sanitizer "$fixture_dir/probe" 'ERROR: AddressSanitizer: fixture failure'
expect_failure exit-134 "$fixture_dir/probe" 'process result: 134'
