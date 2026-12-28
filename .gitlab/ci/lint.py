import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path

FORMAT_PATHS = [f":(top,glob)**/*.{ext}" for ext in ("c", "cc", "cpp", "cxx", "h", "hh", "hpp", "hxx")]
FORMAT_PATHS.append(":(top,exclude,glob)external/**")
TIDY_SCOPES = ("src/cli", "src/link", "src/tui")
TIDY_FINDING = re.compile(r"^(.+):(\d+):(\d+): (warning|error|fatal error): (.*?)(?: \[([^\]]+)\])?$")
PUBLIC_HEADERS = Path("include/wengine")
HEADER_SUFFIXES = {".h", ".hh", ".hpp", ".hxx", ".ipp", ".tpp", ".txx"}
ROS2_HEADERS = {
    "include/wengine/ros2/rclcpp_transport.hpp": "Requires rclcpp and generated SignalBlock headers from the ROS2 build.",
    "include/wengine/ros2/ros_control.hpp": "Requires rclcpp and generated SigCommand headers from the ROS2 build.",
}


def git(*args, cwd=None, check=True, stderr=None):
    return subprocess.run(["git", *args], cwd=cwd, stdout=subprocess.PIPE, stderr=stderr, check=check)


def ci_base():
    if os.environ.get("CI_PIPELINE_SOURCE") == "merge_request_event":
        return os.environ.get("CI_MERGE_REQUEST_DIFF_BASE_SHA", "")
    return os.environ.get("CI_COMMIT_BEFORE_SHA", "")


def format_files(root, base, head, full):
    resolved_base = None
    if not full and base.strip("0"):
        # Peel tags separately so an existing non-commit also counts as an unusable base.
        probe = git(
            "rev-parse", "--verify", "--quiet", "--end-of-options", f"{base}^{{}}",
            cwd=root, check=False, stderr=subprocess.PIPE,
        )
        if probe.returncode == 0:
            candidate = probe.stdout.decode("ascii").strip()
            if git("cat-file", "-t", candidate, cwd=root).stdout == b"commit\n":
                resolved_base = candidate
        elif probe.returncode != 1 or probe.stderr:
            sys.stderr.write(os.fsdecode(probe.stderr))
            probe.check_returncode()

    if resolved_base is None:
        print("format: full tracked tree" if full else f"format: no usable base {base!r}; checking full tracked tree",
              flush=True)
        listing = git("ls-files", "-z", "--deduplicate", "--", *FORMAT_PATHS, cwd=root)
    else:
        head_probe = git("rev-parse", "--verify", "--end-of-options", f"{head}^{{commit}}", cwd=root)
        resolved_head = head_probe.stdout.decode("ascii").strip()
        print(f"format: comparing {resolved_base} to {resolved_head}", flush=True)
        listing = git(
            "diff", "--name-only", "-z", "--no-renames", "--diff-filter=ACMR",
            resolved_base, resolved_head, "--", *FORMAT_PATHS, cwd=root,
        )
    return [f"./{os.fsdecode(path)}" for path in listing.stdout.split(b"\0") if path]


def compile_path(root, entry):
    # Match LLVM 19's compile database path normalization before building its regex filters.
    return os.path.abspath(root / entry["directory"] / entry["file"])


def tidy_files(root, build, database):
    paths = {compile_path(root, entry) for entry in database}
    selected = set()
    missing = []
    for scope in TIDY_SCOPES:
        matches = {path for path in paths if root / scope in Path(path).parents}
        if matches:
            selected.update(matches)
        else:
            missing.append(scope)
    if missing:
        raise ValueError(f"{build / 'compile_commands.json'}: no tidy files for {', '.join(missing)}")
    return sorted(selected)


def write_manifest(path, files):
    path.write_text("".join(f"{json.dumps(file)}\n" for file in files), encoding="utf-8")
    print(f"selected {len(files)} files: {path}", flush=True)


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def relative_path(root, path):
    return os.path.relpath(root / path, root)


def public_headers(root):
    listing = git("ls-files", "-z", "--deduplicate", "--", str(PUBLIC_HEADERS), cwd=root)
    paths = os.fsdecode(listing.stdout).split("\0")
    headers = sorted(path for path in paths if Path(path).suffix in HEADER_SUFFIXES)
    if not headers or set(ROS2_HEADERS) - set(headers):
        raise ValueError(f"{PUBLIC_HEADERS}: empty inventory or stale header exclusion")
    return headers


def dependencies(root, entry):
    directory = root / entry["directory"]
    command = entry.get("arguments") or shlex.split(entry["command"])
    result = subprocess.check_output(
        [*command, "-M", "-MF", "/dev/stdout", "-MT", "lint"], cwd=directory, text=True,
    )
    if not result.startswith("lint:"):
        raise ValueError(f"no compiler dependencies for {entry['file']}")
    make_paths = result.removeprefix("lint:").replace("\\\n", "").replace("$$", "$")
    tokens = re.findall(r"(?:\\.|[^\s\\])+", make_paths)
    return {relative_path(root, directory / re.sub(r"\\([ \t#\\])", r"\1", path)) for path in tokens}


def standalone_entries(root, directory, headers):
    entries = []
    for index, header in enumerate(headers):
        include = Path(header).relative_to("include")
        if any(character in str(include) for character in ">\n\r"):
            raise ValueError(f"cannot generate a translation unit for {header!r}")
        source = directory / f"header-{index}.cpp"
        source.write_text(f"#include <{include}>\n", encoding="utf-8")
        command = ["c++", "-std=c++20", "-I", str(root / "include"), "-isystem", str(root / "external/glm")]
        entries.append({
            "directory": str(root), "file": str(source), "arguments": [*command, "-c", str(source)],
        })
    return entries


def require_clang_19(name):
    tool = shutil.which(name)
    if not tool:
        raise FileNotFoundError(f"{name} not found in PATH")
    version = subprocess.check_output([tool, "--version"], text=True)
    print(version, end="", flush=True)
    if not re.search(r"\bversion 19\.", version):
        raise ValueError(f"{name} must be version 19")
    return tool


def run_tidy(root, args, headers):
    tidy = require_clang_19("clang-tidy-19")
    build = args.build_dir.resolve()
    database = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    files = tidy_files(root, build, database)
    write_manifest(args.files, files)
    selected = [entry for entry in database if compile_path(root, entry) in files]
    with ThreadPoolExecutor(args.jobs) as pool:
        reached = set().union(*pool.map(lambda entry: dependencies(root, entry), selected))
    missing = sorted(set(headers) - reached - set(ROS2_HEADERS))
    scope = {
        "source_translation_units": [relative_path(root, file) for file in files],
        "headers_from_source_translation_units": sorted(set(headers) & reached),
        "headers_from_standalone_translation_units": missing,
        "excluded_headers": {header: reason for header, reason in ROS2_HEADERS.items() if header not in reached},
    }
    write_json(args.scope, scope)
    print(f"clang-tidy: {len(files)} source TUs, {len(missing)} standalone header TUs", flush=True)

    findings = {}
    with tempfile.TemporaryDirectory(prefix="tidy-", dir=build) as temp:
        directory = Path(temp)
        supplements = standalone_entries(root, directory, missing)
        write_json(directory / "compile_commands.json", [*selected, *supplements])
        patterns = [rf"\A{re.escape(file)}\Z" for file in [*files, *(entry["file"] for entry in supplements)]]
        command = [
            "run-clang-tidy-19", "-p", temp, "-clang-tidy-binary", tidy, *patterns,
            "-config-file", str(root / ".clang-tidy"), "-j", str(args.jobs), "-use-color=false",
            "-warnings-as-errors=-*",
        ]
        with subprocess.Popen(
            command, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
        ) as process:
            for line in process.stdout:
                print(line, end="", flush=True)
                match = TIDY_FINDING.fullmatch(line.rstrip("\n"))
                if match:
                    file, row, column, severity, message, check = match.groups()
                    location = f"{relative_path(root, file)}:{row}:{column}"
                    key = (check or "unclassified", location, message)
                    if key not in findings or severity != "warning":
                        findings[key] = severity
            status = process.wait()
    publish_findings(args.diagnostics, args.code_quality, findings)
    return int(bool(findings) or status != 0)


def run_cppcheck(root, args, headers):
    subprocess.run(["cppcheck", "--version"], cwd=root, check=True)
    headers = sorted(set(headers) - set(ROS2_HEADERS))
    write_json(args.scope, {"source_tree": "src/", "headers": headers, "excluded_headers": ROS2_HEADERS})
    print(f"cppcheck: src/ and {len(headers)} public headers", flush=True)
    command = [
        "cppcheck", "--enable=warning", "--std=c++20", "-Iinclude",
        "-j", str(args.jobs), "--quiet", "--xml", "--xml-version=2", "src/", *headers,
    ]
    result = subprocess.run(command, cwd=root, stderr=subprocess.PIPE)
    args.xml.write_bytes(result.stderr)
    report = ET.fromstring(result.stderr)
    errors = report.find("errors")
    if report.tag != "results" or errors is None:
        raise ValueError("cppcheck did not produce an XML diagnostic report")
    unique = {}
    for error in list(errors):
        primary = error.find("location")
        location = "<no location>"
        if primary is not None:
            file = relative_path(root, primary.attrib["file"])
            primary.set("file", file)
            location = f"{file}:{primary.get('line', '0')}:{primary.get('column', '0')}"
        key = (error.attrib["id"], location, error.attrib["msg"])
        if key not in unique or error.attrib["severity"] != "warning":
            unique[key] = error
    errors[:] = [unique[key] for key in sorted(unique)]
    findings = {key: error.attrib["severity"] for key, error in unique.items()}
    ET.ElementTree(report).write(args.xml, encoding="utf-8", xml_declaration=True)
    publish_findings(args.diagnostics, args.code_quality, findings)
    return int(bool(findings) or result.returncode != 0)


def code_quality_report(diagnostics):
    severities = {"fatal error": "blocker", "error": "major", "warning": "minor"}
    located = set()
    for diagnostic in diagnostics:
        if diagnostic.get("reviewed"):
            continue
        location = re.fullmatch(r"(.+):([0-9]+):([0-9]+)", diagnostic["location"], re.DOTALL)
        if location is None:
            continue
        file, row, column = location.groups()
        line = int(row)
        path = Path(file)
        if line == 0 or not path.parts or path.is_absolute() or ".." in path.parts:
            continue
        located.add((file, line, int(column), diagnostic["check"], diagnostic["message"], diagnostic["severity"]))

    occurrences = Counter()
    report = []
    for file, line, _, check, message, severity in sorted(located):
        identity = (file, check, message)
        # Use source order to distinguish repeated findings without hashing their line positions.
        occurrences[identity] += 1
        fingerprint = sha256(json.dumps((*identity, occurrences[identity])).encode("utf-8")).hexdigest()
        report.append({
            "description": message,
            "check_name": check,
            "fingerprint": fingerprint,
            "severity": severities.get(severity, "info"),
            "location": {"path": file, "lines": {"begin": line}},
        })
    return report


def publish_findings(path, code_quality, findings):
    counts = Counter(check for check, _, _ in findings)
    diagnostics = []
    for (check, location, message), severity in sorted(findings.items()):
        diagnostics.append({"check": check, "location": location, "message": message, "severity": severity})
        print(f"{location}: {severity}: {message} [{check}]", file=sys.stderr)
    write_json(path, {"counts": counts, "diagnostics": diagnostics})
    write_json(code_quality, code_quality_report(diagnostics))
    print(f"{len(findings)} unique findings: {path}", flush=True)


def main():
    parser = argparse.ArgumentParser(description="Run the same C/C++ lint selection as GitLab CI.")
    modes = parser.add_subparsers(dest="mode", required=True)
    fmt = modes.add_parser("format")
    fmt.add_argument("--files", type=Path, default=os.environ.get("FORMAT_FILES", "ci-format-files.txt"))
    fmt.add_argument("--base", default=ci_base(), help="diff base (defaults to the CI event's base, if set)")
    fmt.add_argument("--head", default=os.environ.get("CI_COMMIT_SHA", "HEAD"))
    fmt.add_argument("--full", action="store_true", default=os.environ.get("FORCE_FULL_TREE") == "1")
    tidy = modes.add_parser("tidy")
    tidy.add_argument("--files", type=Path, default=os.environ.get("TIDY_FILES", "ci-tidy-files.txt"))
    tidy.add_argument("--build-dir", type=Path, default=Path("build-dev"))
    cppcheck = modes.add_parser("cppcheck")
    cppcheck.add_argument("--xml", type=Path, default=os.environ.get("CPPCHECK_XML", "ci-cppcheck.xml"))
    for mode, name in [(tidy, "tidy"), (cppcheck, "cppcheck")]:
        mode.add_argument("--scope", type=Path, default=Path(f"ci-{name}-scope.json"))
        mode.add_argument("--diagnostics", type=Path, default=Path(f"ci-{name}-diagnostics.json"))
        mode.add_argument("--code-quality", type=Path, default=Path(f"ci-{name}-code-quality.json"))
        mode.add_argument("--jobs", type=int, default=min(12, os.cpu_count() or 1))
    args = parser.parse_args()

    try:
        root = Path(os.fsdecode(git("rev-parse", "--show-toplevel").stdout.removesuffix(b"\n")))
        if args.mode == "format":
            files = format_files(root, args.base, args.head, args.full)
            write_manifest(args.files, files)
            if files:
                tool = require_clang_19("clang-format-19")
                subprocess.run([tool, "--dry-run", "--Werror", "--style=file", "--", *files], cwd=root, check=True)
            else:
                print("no C/C++ files to check")
            return 0

        if args.jobs < 1:
            raise ValueError("--jobs must be positive")
        headers = public_headers(root)
        runner = run_tidy if args.mode == "tidy" else run_cppcheck
        return runner(root, args, headers)
    except (OSError, ValueError, TypeError, KeyError, ET.ParseError, subprocess.CalledProcessError) as error:
        print(f"{args.mode}: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
