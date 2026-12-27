import argparse
import csv
import json
import math
import re
import shlex
import subprocess
import sys
from pathlib import Path


SAMPLE = r"(?P<value>\S+?)"
SMOKE_CASES = {
    "bench_i2c": ("10000", rf"bench_i2c: .* {SAMPLE} (?P<unit>ns/iter) "),
    "bench_link": ("--particles 4 --steps 256 --mode stalled", rf"bench_link stalled: .* {SAMPLE} (?P<unit>ns/frame) "),
    "bench_link_sockets": ("udp 256 4", rf"bench_link_sockets udp flood: .* attempted={SAMPLE}(?P<unit>/s) "),
    "bench_logic": (
        "--smoke",
        rf"bench_logic: .* {SAMPLE} (?P<unit>ns/gate-word) ",
        rf"bench_logic_batch: .* {SAMPLE} (?P<unit>ns/gate-word) ",
    ),
    "bench_logic_scale": ("0 1024 1024 1 4 5 1", rf"bench_logic_scale [^:]+: .* {SAMPLE} (?P<unit>ns/[\w-]+) \(min="),
    "bench_logic_yaml": (
        "64",
        rf"bench_logic_yaml save: .* {SAMPLE} (?P<unit>s) ",
        rf"bench_logic_yaml load: .* {SAMPLE} (?P<unit>s), roundtrip=identical$",
    ),
    "bench_ohm": ("10000", rf"bench_ohm: .* {SAMPLE} (?P<unit>ns/iter) "),
    "bench_projectile": ("4 256", rf"bench_projectile: .* {SAMPLE} (?P<unit>ns/particle-step) "),
    "bench_s0": ("10000", rf"bench_s0: .* {SAMPLE} (?P<unit>ns/iter) "),
    "bench_sample_block": ("64 4 8", rf"build_us=.* \({SAMPLE} (?P<unit>us/tick)\)"),
    "bench_signal": ("4 256", rf"bench_signal: .* {SAMPLE} (?P<unit>ns/source-step) "),
    "bench_signal_scale": (
        "16 4 32 2 4 2 2",
        rf"bench_signal_scale dense-vs-sparse/\w+: .* {SAMPLE} (?P<unit>ns/capture) ",
    ),
    "bench_snapshot": ("4 4 64", rf"bench_snapshot capture-(?:reuse|owning): .* {SAMPLE} (?P<unit>ns/capture) "),
    "bench_tcp_worker": (
        "256 4 ordered",
        rf"wall_s={SAMPLE} cpu_s=",
        rf"run=ok ref=ok state_equal=yes wall_s={SAMPLE} cpu_s=",
    ),
}
BASELINE_ARGS = {
    "bench_link": "--particles 128 --steps 65536 --mode stalled",
    "bench_logic_scale": "0 1024 16384 3 32 10 5",
    "bench_signal_scale": "1024 4 4096 32 4 8 8",
}


def enabled_benchmarks(build):
    targets = set()
    commands = json.loads((build / "compile_commands.json").read_text())
    for entry in commands:
        command = shlex.split(entry["command"])
        object_file = Path(command[command.index("-o") + 1])
        target = next((part[:-4] for part in object_file.parts if re.fullmatch(r"bench_.+\.dir", part)), None)
        if target is None:
            continue
        optimizations = [flag for flag in command if re.fullmatch(r"-O(?:[0-9]+|[gzs]|fast)?", flag)]
        ndebug = [flag for flag in command if re.fullmatch(r"-[DU]NDEBUG(?:=.*)?", flag)]
        if optimizations[-1:] != ["-O3"] or not ndebug or not ndebug[-1].startswith("-D"):
            raise ValueError(f"{target}: expected effective -O3 and -DNDEBUG: {entry['command']}")
        targets.add(target)

    if not targets:
        raise ValueError("no enabled bench_* targets in compile_commands.json")
    return sorted(targets)


def run_case(build, artifacts, target, args, patterns, timeout):
    command = [str(build / target), *args.split()]
    print(shlex.join(command), flush=True)
    log = artifacts / f"{target}.log"
    with log.open("w") as stream:
        subprocess.run(command, cwd=build, stdout=stream, stderr=subprocess.STDOUT, timeout=timeout, check=True)

    output = log.read_text().splitlines()
    rows = []
    for pattern in patterns:
        matches = [match for line in output if (match := re.match(pattern, line))]
        if not matches:
            raise ValueError(f"missing measurement matching {pattern}")
        for match in matches:
            value = float(match["value"])
            if not math.isfinite(value) or value < 0:
                raise ValueError(f"invalid timing: {match[0]}")
            rows.append((value, match.groupdict().get("unit", "s"), match.string))
    with (artifacts / f"{target}.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(("value", "unit", "output"))
        writer.writerows(rows)


def main(build, artifacts, baseline):
    targets = enabled_benchmarks(build)
    print(f"Verified -O3 and NDEBUG for {len(targets)} enabled benchmarks.", flush=True)
    if baseline:
        missing = BASELINE_ARGS.keys() - set(targets)
        if missing:
            raise ValueError(f"baseline benchmarks not enabled: {', '.join(sorted(missing))}")
        targets = sorted(BASELINE_ARGS)
    artifacts.mkdir(parents=True, exist_ok=True)
    failed = False
    for target in targets:
        try:
            if target not in SMOKE_CASES:
                raise ValueError("no smoke arguments and expected measurement configured")
            args, *patterns = SMOKE_CASES[target]
            if baseline:
                args = BASELINE_ARGS[target]
            run_case(build, artifacts, target, args, patterns, timeout=180 if baseline else 30)
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            print(f"{target}: {error} (see {artifacts})", file=sys.stderr)
            failed = True
    return int(failed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("build", type=Path)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("--baseline", action="store_true")
    options = parser.parse_args()
    try:
        sys.exit(main(options.build.resolve(), options.artifacts, options.baseline))
    except (OSError, ValueError) as error:
        sys.exit(str(error))
