#!/usr/bin/env bash
set -euo pipefail

compiler=$1
read -r -a compile_flags <<< "$2"
read -r -a link_flags <<< "$3"

printf 'Job image: %s\nCompiler: %s\n' "${CI_JOB_IMAGE:-unknown}" "$compiler"
"$compiler" --version
printf 'Probe compile flags: -std=c++20 -g %s\nProbe link flags: %s\n' "$2" "$3"
printf 'ASAN_OPTIONS=%s\nUBSAN_OPTIONS=%s\n' "${ASAN_OPTIONS:-}" "${UBSAN_OPTIONS:-}"

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

cat > "$scratch/asan.cpp" <<'CPP'
int main() {
  volatile int *value = new int(42);
  delete value;
  static_cast<void>(*value);
}
CPP

cat > "$scratch/ubsan.cpp" <<'CPP'
int main() {
  volatile bool value = false;
  *reinterpret_cast<volatile unsigned char *>(&value) = 2;
  static_cast<void>(value);
}
CPP

check_probe() {
  local name=$1 diagnostic=$2 status=0
  local probe="$scratch/$name"
  "$compiler" -std=c++20 -g "${compile_flags[@]}" -c "$probe.cpp" -o "$probe.o"
  "$compiler" "${link_flags[@]}" "$probe.o" -o "$probe"
  "$probe" > "$probe.log" 2>&1 || status=$?
  cat "$probe.log"
  printf '%s probe exit status: %d\n' "$name" "$status"
  if (( status == 0 )) || ! grep -Fq "$diagnostic" "$probe.log"; then
    printf 'Expected a nonzero exit with diagnostic: %s\n' "$diagnostic" >&2
    return 1
  fi
}

check_probe asan 'ERROR: AddressSanitizer: heap-use-after-free'
check_probe ubsan "runtime error: load of value 2, which is not a valid value for type 'bool'"
