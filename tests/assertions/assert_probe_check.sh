#!/bin/sh
if [ $# -ne 1 ]; then
  echo "usage: assert_probe_check.sh <assert_fail_probe binary>" >&2
  exit 2
fi

ulimit -c 0
export LC_ALL=C
exec cmake "-DPROBE=$1" -P "$(dirname "$0")/assert_probe_check.cmake"
