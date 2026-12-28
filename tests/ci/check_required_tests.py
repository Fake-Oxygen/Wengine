import argparse
import json
import sys
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description="Check required tests in a CTest JSON inventory from stdin")
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("manifest", type=Path, nargs="?", help="file listing required tests")
    selection.add_argument("--only", nargs="+", metavar="TEST", help="require exactly these tests")
    args = parser.parse_args()

    required = args.only if args.only else args.manifest.read_text().split()
    if not required:
        sys.exit("Required CI test list is empty")

    tests = {test["name"]: test for test in json.load(sys.stdin)["tests"]}
    failures = []
    for name in required:
        if name not in tests:
            failures.append(f"Missing required CTest test: {name}")
        elif any(prop["name"] == "DISABLED" and prop["value"] for prop in tests[name].get("properties", [])):
            failures.append(f"Required CTest test is disabled: {name}")
        else:
            print(f"Registered required CTest test: {name}")
    if args.only:
        for name in sorted(tests.keys() - set(required)):
            failures.append(f"Unexpected CTest test: {name}")
    if failures:
        sys.exit("\n".join(failures))


if __name__ == "__main__":
    main()
