import argparse
import csv
import json
import math
import os
import platform
import re
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path
from statistics import median

from benchmark_smoke import SAMPLE, SMOKE_CASES, benchmark_commands, run_benchmark


WORKLOADS = {
    "bench_i2c": ("1000000", {"solve": SMOKE_CASES["bench_i2c"][1]}),
    "bench_link": ("--particles 128 --steps 65536 --mode stalled", {"stalled": SMOKE_CASES["bench_link"][1]}),
    "bench_link_sockets": ("udp 65536 32", {"UDP flood attempted": SMOKE_CASES["bench_link_sockets"][1]}),
    "bench_logic": ("16 16 20000", dict(zip(("scalar", "batch"), SMOKE_CASES["bench_logic"][1:], strict=True))),
    "bench_logic_scale": (
        "0 1024 16384 3 32 10 5",
        {
            "{stage} · {size} gates · {ops} ops":
            rf"bench_logic_scale (?P<stage>[^:]+): (?P<size>\d+) gates x (?P<ops>\d+) ops, "
            rf"{SAMPLE} (?P<unit>ns/[\w-]+) \(min=",
        },
    ),
    "bench_logic_yaml": (
        "10000 100000",
        {
            "{action} · {size} gates":
            rf"bench_logic_yaml (?P<action>save|load): (?P<size>\d+) gates, \d+ B, {SAMPLE} (?P<unit>s)[ ,]",
        },
    ),
    "bench_ohm": ("1000000", {"solve": SMOKE_CASES["bench_ohm"][1]}),
    "bench_projectile": ("256 4096", {"step": SMOKE_CASES["bench_projectile"][1]}),
    "bench_s0": ("1000000", {"solve": SMOKE_CASES["bench_s0"][1]}),
    "bench_sample_block": ("65536 32 64", {"build": SMOKE_CASES["bench_sample_block"][1]}),
    "bench_signal": ("128 8192", {"step": SMOKE_CASES["bench_signal"][1]}),
    "bench_signal_scale": (
        "1024 4 4096 32 4 8 8",
        {
            "{layout} step": rf"bench_signal_scale dense-vs-sparse/(?P<layout>\w+): .* {SAMPLE} (?P<unit>ns/step) ",
            "{layout} capture":
            rf"bench_signal_scale dense-vs-sparse/(?P<layout>\w+): .* {SAMPLE} (?P<unit>ns/capture) ",
        },
    ),
    "bench_snapshot": (
        "128 128 4096",
        {"capture {mode}": rf"bench_snapshot capture-(?P<mode>reuse|owning): .* {SAMPLE} (?P<unit>ns/capture) "},
    ),
    "bench_tcp_worker": (
        "20000 8 ordered",
        dict(zip(("ordered flood", "engine"), SMOKE_CASES["bench_tcp_worker"][1:], strict=True)),
    ),
}
REPETITIONS = 3


def capture_metadata(build, commands):
    def command_output(args, cwd=None):
        return subprocess.check_output(args, text=True, cwd=cwd, env={**os.environ, "LC_ALL": "C"}).strip()

    cache = {}
    for line in (build / "CMakeCache.txt").read_text().splitlines():
        if "=" in line and not line.startswith(("#", "//")):
            typed_key, value = line.split("=", 1)
            cache[typed_key.split(":", 1)[0]] = value
    cpu_info = json.loads(command_output(["lscpu", "--json"]))["lscpu"]
    cpu = {item["field"].rstrip(":"): item["data"] for item in cpu_info}
    memory = Path("/proc/meminfo").read_text().splitlines()[0].split()[1]
    cgroup_root = Path("/sys/fs/cgroup")
    memberships = Path("/proc/self/cgroup").read_text().splitlines()
    group = next((line[3:] for line in memberships if line.startswith("0::")), "/")
    cgroup = cgroup_root / group.lstrip("/")
    limits = {}
    for filename in ("cpu.max", "memory.max"):
        for directory in (cgroup, cgroup_root):
            if (directory / filename).is_file():
                limits[filename] = (directory / filename).read_text().strip()
                break

    root = Path(__file__).resolve().parents[2]
    return {
        "commit": command_output(["git", "rev-parse", "HEAD"], cwd=root),
        "captured_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "runner": "GitLab CI" if os.environ.get("GITLAB_CI") == "true" else "Local PC",
        "runner_arch": os.environ.get("CI_RUNNER_EXECUTABLE_ARCH"),
        "runner_image": os.environ.get("CI_JOB_IMAGE"),
        "cpu": cpu.get("Model name", "Unavailable"),
        "architecture": platform.machine(),
        "cores_per_socket": cpu.get("Core(s) per socket"),
        "sockets": cpu.get("Socket(s)"),
        "threads_per_core": cpu.get("Thread(s) per core"),
        "logical_cpus": cpu.get("CPU(s)"),
        "available_cpus": len(os.sched_getaffinity(0)),
        "memory_kib": int(memory),
        "limits": limits,
        "os": platform.freedesktop_os_release().get("PRETTY_NAME", "Linux"),
        "kernel": platform.release(),
        "compiler": command_output([cache["CMAKE_CXX_COMPILER"], "--version"]).splitlines()[0],
        "build_type": cache["CMAKE_BUILD_TYPE"],
        "hip_disabled": cache.get("CMAKE_DISABLE_FIND_PACKAGE_hip") == "ON",
        "repetitions": REPETITIONS,
        "workloads": {
            target: {
                "args": WORKLOADS[target][0],
                "flags": [flag for flag in args if flag.startswith(("-O", "-D", "-U", "-std=", "-f", "-m", "-g"))],
            }
            for target, args in sorted(commands.items())
        },
    }


def measure(build, artifacts, target):
    args, patterns = WORKLOADS[target]
    log_dir = artifacts / "logs"
    log_dir.mkdir(exist_ok=True)
    samples = {}
    for run in range(1, REPETITIONS + 1):
        output = run_benchmark(build, log_dir / f"{target}-{run}.log", target, args, timeout=180)
        seen = set()
        for case, pattern in patterns.items():
            matches = [match for line in output if (match := re.match(pattern, line))]
            if not matches:
                raise ValueError(f"{target}: missing measurement for {case}")
            for match in matches:
                fields = match.groupdict()
                name = case.format(**fields)
                key = (name, fields.get("unit", "s"))
                value = float(fields["value"])
                if key in seen or not math.isfinite(value) or value <= 0:
                    raise ValueError(f"{target}: duplicate or invalid measurement: {match.string}")
                seen.add(key)
                samples.setdefault(key, []).append((value, match.string))

    with (artifacts / f"{target}.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(("case", "value", "unit", "output", "samples"))
        for (case, unit), observations in samples.items():
            values = [value for value, _ in observations]
            if len(values) != REPETITIONS:
                print(f"{target}: {case} missing from some repetitions; omitting its median", file=sys.stderr)
                continue
            value = median(values)
            output = next(line for sample, line in observations if sample == value)
            writer.writerow((case, value, unit, output, " ".join(map(str, values))))


def main(build, artifacts):
    commands = benchmark_commands(build)
    if missing := commands.keys() - WORKLOADS.keys():
        raise ValueError(f"No performance workload configured: {', '.join(sorted(missing))}")
    artifacts.mkdir(parents=True, exist_ok=True)
    if any(artifacts.iterdir()):
        raise ValueError(f"{artifacts}: use an empty capture directory")
    metadata = capture_metadata(build, commands)
    for target in sorted(commands):
        measure(build, artifacts, target)
    (artifacts / "machine.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("build", type=Path)
    parser.add_argument("artifacts", type=Path)
    options = parser.parse_args()
    try:
        main(options.build.resolve(), options.artifacts)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
