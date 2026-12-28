import json
import sys
from pathlib import Path


def main():
    required = Path(sys.argv[1]).read_text().split()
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
    if failures:
        sys.exit("\n".join(failures))


if __name__ == "__main__":
    main()
