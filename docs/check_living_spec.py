"""Check README inventories and local documentation links against the checkout."""

import json
import os
import posixpath
import re
import shlex
import subprocess
import sys
from functools import cache
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.parse import unquote, urlsplit

from audit_catalogs import REPO_ROOT, benchmark_inventory
from audit_catalogs import main as audit_catalogs

sys.path.insert(0, str(REPO_ROOT / "tests" / "ci"))

from benchmark_smoke import SMOKE_CASES, enabled_benchmarks


def run(*args, env=None):
    result = subprocess.run(args, cwd=REPO_ROOT, env=env, text=True, capture_output=True, check=False)
    if result.returncode:
        raise ValueError(f"{shlex.join(args)} failed:\n{result.stdout}{result.stderr}")
    return result.stdout


def read(path):
    return (REPO_ROOT / path).read_text(encoding="utf-8")


def compare_set(location, documented, actual, errors):
    for label, difference in (("missing", actual - documented), ("stale", documented - actual)):
        if difference:
            errors.append(f"{location}: {label}: {', '.join(sorted(difference))}")


def check_commands(readme, errors):
    registry = read("include/wengine/cli/command_registry.hpp")
    registered = re.search(r"\busing\s+CliRegistry\s*=\s*Registry\s*<([^>]+)>", registry)
    if not registered:
        raise ValueError("include/wengine/cli/command_registry.hpp: cannot read CliRegistry")
    declarations = read("include/wengine/cli/commands.hpp")
    commands = set()
    for spec in registered[1].split(","):
        name = spec.strip().removeprefix("commands::")
        match = re.search(rf'\bstruct\s+{re.escape(name)}\s*\{{[^{{}}]*\bkName\s*=\s*"([^"]+)"', declarations)
        if not match:
            raise ValueError(f"command registry: cannot read kName for {name} in commands.hpp")
        commands.add(match[1])

    match = re.search(r"plus registered commands\s*\(([^)]+)\)", readme)
    listed = set(re.findall(r"`([^`]+)`", match[1])) if match else set()
    compare_set("README.md REPL commands", listed, commands, errors)
    guide = "docs/user/cli-commands.md"
    guide_text = read(guide)
    headings = set(re.findall(r"^#{2,3} `?([\w-]+)`? —", guide_text, re.MULTILINE))
    compare_set(f"{guide} command headings", headings, commands, errors)

    for path, text in (("README.md", readme), (guide, guide_text)):
        for line, content in enumerate(text.splitlines(), 1):
            for match in re.finditer(r"\bPhysicsSimApp[ \t]+(?:help[ \t]+)?([a-zA-Z0-9_][\w-]*)(?![\w-])", content):
                command = match[1]
                if command not in commands | {"help", "exit", "quit"}:
                    errors.append(f"{path}:{line}: unknown CLI command {command!r}")


def check_ctest_inventory(preset, build, errors):
    expected = {path.stem.removeprefix("test_") for path in (REPO_ROOT / "tests").rglob("test_*.cpp")}
    expected.update({"tui_pty_smoke", "logic_pty_smoke", "repl_pty_smoke", "assert_probe", "assert_probe_rejections"})
    inventory = json.loads(run("ctest", "--test-dir", str(build), "--show-only=json-v1"))
    tests = {test["name"]: test for test in inventory["tests"]}
    location = f"{preset} CTest inventory"
    compare_set(location, tests.keys(), expected, errors)
    for name in sorted(expected & tests.keys()):
        if any(prop["name"] == "DISABLED" and prop["value"] for prop in tests[name].get("properties", [])):
            errors.append(f"{location}: disabled: {name}")


def read_table(text, row_pattern):
    rows = {}
    for line in text.splitlines():
        if not line.startswith("|"):
            continue
        key, *columns = [value.strip() for value in line.strip("|").split("|")]
        if re.fullmatch(row_pattern, key):
            if key in rows:
                raise ValueError(f"README.md: duplicate table row for {key}")
            rows[key] = columns
    return rows


def check_presets(readme, errors):
    presets = json.loads(read("CMakePresets.json"))["configurePresets"]
    names = {f"`{preset['name']}`" for preset in presets if not preset.get("hidden")}
    _, _, section = readme.partition("### Build configurations (presets)")
    rows = read_table(section.partition("\n### ")[0], r"`[\w-]+`")
    compare_set("README.md preset table", rows.keys(), names, errors)

    with TemporaryDirectory(prefix="wengine-docs-") as temp:
        for name in sorted(names & rows.keys()):
            preset = name.strip("`")
            build = Path(temp) / preset
            env = {key: value for key, value in os.environ.items() if key not in {"CXXFLAGS", "CFLAGS", "LDFLAGS"}}
            run("cmake", "--preset", preset, "-B", str(build), "-DCMAKE_CXX_COMPILER=g++", env=env)
            if preset in {"dev", "test-opt"}:
                check_ctest_inventory(preset, build, errors)
            if preset == "bench":
                sources = benchmark_inventory().keys()
                compare_set("bench preset targets", set(enabled_benchmarks(build)), sources, errors)
                compare_set("benchmark smoke cases", SMOKE_CASES.keys(), sources, errors)
            cache_text = (build / "CMakeCache.txt").read_text()
            cmake_cache = dict(re.findall(r"^(\w+):\w+=(.*)$", cache_text, re.MULTILINE))
            keys = ("CMAKE_BUILD_TYPE", "BUILD_TESTS", "BUILD_BENCHMARKS", "BUILD_GUI")
            expected = [f"`{cmake_cache[keys[0]]}`", *(cmake_cache[key] for key in keys[1:])]
            if len(rows[name]) != 6 or rows[name][:4] != expected:
                errors.append(f"README.md {name}: expected build type/options {' | '.join(expected)}")
                continue
            database = json.loads((build / "compile_commands.json").read_text())
            for target_pattern, column, enabled, label in (
                (r"test_\w+|assert_fail_probe", 4, expected[1], "test"),
                (r"bench_\w+", 5, expected[2], "benchmark"),
            ):
                observed = {}
                for entry in database:
                    args = shlex.split(entry["command"])
                    target = re.search(rf"CMakeFiles/({target_pattern})\.dir/", args[args.index("-o") + 1])
                    if target:
                        flags = " ".join(arg for arg in args if re.fullmatch(r"-O\w*|-[DU]NDEBUG(?:=.*)?", arg))
                        observed.setdefault(f"`{flags}`" if flags else "—", target[1])
                if bool(observed) != (enabled == "ON"):
                    errors.append(f"{preset}: {label} target presence in compile_commands.json disagrees with cache")
                if not observed:
                    observed = {"—": "no targets"}
                for flags, target in observed.items():
                    if flags != rows[name][column]:
                        errors.append(f"README.md {name} {label} flags: {target} uses {flags}, "
                                      f"documented as {rows[name][column]}")


def check_submodules(readme, errors):
    versions = {
        "external/glm": ("glm/detail/setup.hpp", r'#define\s+GLM_VERSION_MESSAGE\s+"GLM: version ([^"]+)"'),
        "external/imgui": ("imgui.h", r'#define\s+IMGUI_VERSION\s+"([^"]+)"'),
        "external/lua": ("lua.h", r'#define\s+LUA_VERSION_(?:MAJOR|MINOR|RELEASE)\s+"(\d+)"'),
        "external/yaml-cpp": ("CMakeLists.txt", r"project\(YAML_CPP\s+VERSION\s+([^\s)]+)"),
    }
    configured = {line.split(maxsplit=1)[1] for line in
                  run("git", "config", "-f", ".gitmodules", "--get-regexp", r"^submodule\..*\.path$").splitlines()}
    gitlinks = {}
    for entry in run("git", "ls-files", "-s", "-z").split("\0"):
        if entry.startswith("160000 "):
            fields, path = entry.split("\t", 1)
            gitlinks[path] = fields.split()[1]
    rows = read_table(readme, r"`external/[^`]+`")
    documented = {key.strip("`"): value for key, value in rows.items()}
    compare_set(".gitmodules versus gitlinks", configured, gitlinks.keys(), errors)
    compare_set("README.md submodule table", documented.keys(), gitlinks.keys(), errors)
    compare_set("submodule version readers", versions.keys(), gitlinks.keys(), errors)
    for path in sorted(documented.keys() & versions.keys() & gitlinks.keys()):
        commit = gitlinks[path]
        filename, pattern = versions[path]
        parts = re.findall(pattern, run("git", "-C", path, "show", f"{commit}:{filename}"))
        if len(parts) != (3 if path == "external/lua" else 1):
            errors.append(f"{path}:{filename}: could not read version at {commit}")
            continue
        version = ".".join(parts)
        if documented[path] != [f"`{version}`", f"`{commit}`"]:
            errors.append(f"README.md {path}: expected version `{version}` and gitlink `{commit}`")


def markdown_lines(path):
    fence = None
    toctree = False
    for number, line in enumerate(read(path).splitlines(), 1):
        marker = re.match(r"\s*(`{3,}|~{3,})(.*)", line)
        if fence:
            if marker and marker[1].startswith(fence) and not marker[2].strip():
                fence = None
            elif toctree and line.strip() and not line.lstrip().startswith(":"):
                yield number, line.strip(), True
        elif marker:
            fence = marker[1]
            toctree = marker[2].strip() == "{toctree}"
        else:
            yield number, line, False


@cache
def anchors(path):
    result = set()
    for _, line, toctree in markdown_lines(path):
        if toctree:
            continue
        heading = re.match(r"^ {0,3}#{1,6}\s+(.*?)(?:\s+#+)?\s*$", line)
        if heading:
            slug = re.sub(r"[^\w -]", "", heading[1].lower().replace("\t", " ")).replace(" ", "-")
            anchor = slug
            suffix = 0
            while anchor in result:
                suffix += 1
                anchor = f"{slug}-{suffix}"
            result.add(anchor)
        result.update(re.findall(r"""<a\b[^>]*(?:id|name)=["']([^"']+)["']""", line))
        label = re.match(r"^\(([^)]+)\)=$", line)
        if label:
            result.add(label[1])
    return result


def check_links(errors):
    files = set(run("git", "ls-files", "-z", "--cached", "--others", "--exclude-standard").split("\0"))
    pages = {"README.md", "AGENTS.md", "GLOSSARY.md"}
    # Hub links resolve against the assembled Pages site.
    pages.update(path for path in files if path.startswith("docs/") and not path.startswith("docs/hub/")
                 and path.endswith(".md"))
    targets = files | {parent.as_posix() for path in files for parent in Path(path).parents}
    destination = r"(?:<([^>\n]+)>|((?:[^\s()]|\([^()\n]*\))+))"
    inline = re.compile(r"(?<!\\)\]\(\s*" + destination + r"""(?:\s+["'][^"']*["'])?\s*\)""")
    reference = re.compile(r"^ {0,3}\[[^]]+\]:\s*" + destination)
    for page in sorted(pages):
        for number, line, toctree in markdown_lines(page):
            if toctree:
                title = re.fullmatch(r".+\s<([^>]+)>", line)
                links = [title[1] if title else line]
            else:
                prose = re.sub(r"(`+).*?\1(?!`)", "", line)
                links = [match[1] or match[2] for pattern in (inline, reference)
                         for match in pattern.finditer(prose)]
            for link in links:
                url = urlsplit(link)
                if url.scheme or url.netloc or (toctree and link == "self"):
                    continue
                path = unquote(url.path)
                base = ("docs" if toctree else "") if path.startswith("/") else posixpath.dirname(page)
                target = posixpath.normpath(posixpath.join(base, path.lstrip("/"))) if path else page
                if toctree and not posixpath.splitext(target)[1]:
                    target += ".md"
                if target not in targets or not (REPO_ROOT / target).exists():
                    errors.append(f"{page}:{number}: broken local link {link!r} (missing {target})")
                elif url.fragment and target.endswith(".md") and unquote(url.fragment) not in anchors(target):
                    errors.append(f"{page}:{number}: broken local link {link!r} (missing anchor in {target})")


def main():
    errors = []
    try:
        readme = read("README.md")
        check_commands(readme, errors)
        if audit_catalogs(["audit_catalogs.py"]):
            errors.append("docs catalogs: audit failed (see missing or stale entries above)")
        check_submodules(readme, errors)
        check_links(errors)
        check_presets(readme, errors)
    except (OSError, ValueError, KeyError) as error:
        errors.append(str(error))
    for error in errors:
        print(error, file=sys.stderr)
    if errors:
        return 1
    print("Living spec checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
