import json
import shlex
import sys
from itertools import pairwise
from pathlib import Path


def has_target_define(entry: dict, object_file: str, flag: str) -> bool:
    arguments = shlex.split(entry["command"])
    output = entry.get("output")
    if output is None:
        output = next((value for option, value in pairwise(arguments) if option == "-o"), None)
    return output == object_file and flag in arguments


def main() -> int:
    database = Path(sys.argv[1])
    commands = json.loads(database.read_text(encoding="utf-8"))
    required = (
        ("wengine_cli", "src/cli/logic_draw_sdl.cpp", "WENGINE_HAVE_SDL2"),
        ("test_cli_args", "tests/cli/test_cli_args.cpp", "WENGINE_TEST_HAVE_SDL2"),
    )
    missing = []
    for target, source, define in required:
        object_file = f"CMakeFiles/{target}.dir/{source}.o"
        flag = f"-D{define}=1"
        if not any(has_target_define(entry, object_file, flag) for entry in commands):
            missing.append(f"{target} ({source}): expected {flag} in its compile command")
    if missing:
        sys.exit(f"{database}: SDL2 CLI coverage required:\n" + "\n".join(missing))
    print("SDL2 enabled in the CLI renderer and BMP tests")
    return 0


if __name__ == "__main__":
    sys.exit(main())
