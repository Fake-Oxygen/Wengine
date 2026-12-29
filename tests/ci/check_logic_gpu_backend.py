import argparse
import json
import shlex
from itertools import pairwise
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser(description="Check the configured logic GPU backend.")
    parser.add_argument("database", type=Path)
    parser.add_argument("expected", choices=("stub", "hip"))
    args = parser.parse_args()

    commands = json.loads(args.database.read_text(encoding="utf-8"))
    backends = {}
    for entry in commands:
        source = Path(entry["file"])
        if source.parts[-3:] in (("src", "logic", "gpu_stub.cpp"), ("src", "logic", "gpu_hip.cpp")):
            backends[source.name] = shlex.split(entry["command"])

    expected_source = f"gpu_{args.expected}.cpp"
    if backends.keys() != {expected_source}:
        found = ", ".join(sorted(backends)) or "neither backend"
        parser.exit(1, f"{args.database}: expected {expected_source}, found {found}\n")

    if args.expected == "stub":
        print("Logic GPU backend: src/logic/gpu_stub.cpp (CPU fallback coverage)")
        return

    command = backends[expected_source]
    if ("-x", "hip") not in pairwise(command) or "--offload-arch=gfx1030" not in command:
        parser.exit(1, f"{args.database}: expected gpu_hip.cpp compiled as HIP for gfx1030\n")
    print("Logic GPU backend: src/logic/gpu_hip.cpp (HIP gfx1030 compile-only check)")


if __name__ == "__main__":
    main()
