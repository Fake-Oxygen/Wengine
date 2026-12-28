#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

missing=()

if command -v doxygen >/dev/null 2>&1; then
    dox_version="$(doxygen --version | head -n1 | grep -oE '^[0-9]+(\.[0-9]+)+' || true)"
    if [ -n "$dox_version" ]; then
        lowest="$(printf '%s\n' "1.9.2" "$dox_version" | sort -V | head -n1)"
        if [ "$lowest" != "1.9.2" ]; then
            missing+=("doxygen >= 1.9.2 (Breathe requirement; found ${dox_version})")
        fi
    else
        missing+=("doxygen (version could not be parsed)")
    fi
else
    missing+=("doxygen (>= 1.9.2; system package)")
fi

command -v sphinx-build >/dev/null 2>&1 \
    || missing+=("sphinx-build (pip install -r docs/requirements.txt)")
command -v python3 >/dev/null 2>&1 \
    || missing+=("python3 (>= 3.9)")

python3 - <<'EOF' || missing+=("python modules (pip install -r docs/requirements.txt)")
import sys

required = {
    "sphinx": "9.1.1",
    "myst_parser": "5.1.0",
    "breathe": "5.1.0",
    "furo": "2025.12.19",
    "sphinx_copybutton": "0.5.2",
}

absent = []
resolved = []
try:
    from importlib import metadata

    for module, pin in required.items():
        try:
            version = metadata.version(module)
        except metadata.PackageNotFoundError:
            absent.append(f"{module}=={pin}")
            continue
        resolved.append(f"{module} {version}")
except Exception as exc:  # pragma: no cover - defensive
    print(f"python module check failed: {exc}", file=sys.stderr)
    sys.exit(1)

if absent:
    print(
        "missing python modules: " + ", ".join(absent)
        + " (pip install -r docs/requirements.txt)",
        file=sys.stderr,
    )
    sys.exit(1)

print("python modules: " + ", ".join(resolved))
EOF

if [ "${#missing[@]}" -gt 0 ]; then
    echo "docs/build.sh: missing prerequisites:" >&2
    for entry in "${missing[@]}"; do
        echo "  - $entry" >&2
    done
    echo "Install them, then re-run docs/build.sh." >&2
    exit 1
fi

# doxygen creates only the output leaf, not parent directories.
mkdir -p build/docs/doxygen-xml
dox_diagnostics="$(mktemp build/docs/doxygen.XXXXXX)"
trap 'rm -f -- "$dox_diagnostics"' EXIT
echo "==> doxygen: extracting include/wengine/ -> build/docs/doxygen-xml/"
if ! doxygen docs/Doxyfile 2>"$dox_diagnostics" || [ -s "$dox_diagnostics" ]; then
    cat "$dox_diagnostics" >&2
    echo "docs/build.sh: Doxygen extraction failed or reported diagnostics" >&2
    exit 1
fi

if [ ! -s build/docs/doxygen-xml/index.xml ]; then
    echo "docs/build.sh: doxygen produced no XML (expected build/docs/doxygen-xml/index.xml)" >&2
    exit 1
fi

python3 docs/check_api_coverage.py

echo "==> sphinx-build: rendering docs/ -> build/docs/html/"
sphinx-build -W -b html -d build/docs/doctrees docs build/docs/html

if [ ! -s build/docs/html/index.html ]; then
    echo "docs/build.sh: sphinx produced no site (expected build/docs/html/index.html)" >&2
    exit 1
fi

echo "==> documentation suite built:"
echo "    build/docs/html/index.html"
