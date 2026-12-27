import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

FORMAT_PATHS = [f":(top,glob)**/*.{ext}" for ext in ("c", "cc", "cpp", "cxx", "h", "hh", "hpp", "hxx")]
FORMAT_PATHS.append(":(top,exclude,glob)external/**")
TIDY_SCOPES = ("src/cli", "src/link", "src/tui")
TIDY_FINDING = re.compile(r":[0-9]+:[0-9]+: (warning|error):")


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


def tidy_files(root, build):
    database = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    # Match LLVM 19's compile database path normalization before building its regex filters.
    paths = {os.path.abspath(os.path.join(root, entry["directory"], entry["file"])) for entry in database}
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


def require_clang_19(name):
    tool = shutil.which(name)
    if not tool:
        raise FileNotFoundError(f"{name} not found in PATH")
    version = subprocess.check_output([tool, "--version"], text=True)
    print(version, end="", flush=True)
    if not re.search(r"\bversion 19\.", version):
        raise ValueError(f"{name} must be version 19")
    return tool


def run_tidy(root, build, files):
    tidy = require_clang_19("clang-tidy-19")
    patterns = [rf"\A{re.escape(file)}\Z" for file in files]
    command = ["run-clang-tidy-19", "-p", str(build), "-clang-tidy-binary", tidy, *patterns]
    findings = False
    with subprocess.Popen(
        command, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace"
    ) as process:
        for line in process.stdout:
            print(line, end="", flush=True)
            findings |= bool(TIDY_FINDING.search(line))
        status = process.wait()
    if findings:
        print("clang-tidy findings above (config: .clang-tidy)", file=sys.stderr)
    return int(status != 0 or findings)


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

        build = args.build_dir.resolve()
        files = tidy_files(root, build)
        write_manifest(args.files, files)
        return run_tidy(root, build, files)
    except (OSError, ValueError, TypeError, KeyError, subprocess.CalledProcessError) as error:
        print(f"{args.mode}: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
