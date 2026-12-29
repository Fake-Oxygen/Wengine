import os

project = "WEngine"
author = "WEngine contributors"
copyright = "2026, WEngine contributors"

extensions = [
    "myst_parser",
    "breathe",
    "sphinx.ext.extlinks",
    "sphinx_copybutton",
]

repository = "https://github.com/Fake-Oxygen/Wengine"
repository_ref = "main"
if os.environ.get("GITLAB_CI") == "true":
    repository = f'{os.environ["CI_PROJECT_URL"]}/-'
    repository_ref = os.environ["CI_COMMIT_SHA"]
extlinks = {
    "repo": (f"{repository}/blob/{repository_ref}/%s", "%s"),
    "repo-tree": (f"{repository}/tree/{repository_ref}/%s", "%s"),
}

# --- Sources ---------------------------------------------------------------
source_suffix = ".md"
root_doc = "index"
exclude_patterns = ["hub"]

# --- Theme -----------------------------------------------------------------
# furo: audience-oriented sidebar, per-page outline, built-in search
# (research R2).
html_theme = "furo"
html_title = "WEngine documentation"

# --- Breathe / Doxygen bridge -----------------------------------------------
# XML path is relative to this file's directory; the Doxyfile writes its
# XML there (XML_OUTPUT="." inside OUTPUT_DIRECTORY=build/docs/doxygen-xml).
breathe_projects = {"wengine": "../build/docs/doxygen-xml"}
breathe_default_project = "wengine"
breathe_default_members = ()

# --- Domain -----------------------------------------------------------------
# C++ is the site's primary language; the API reference lives in the cpp
# domain.
primary_domain = "cpp"
highlight_language = "cpp"

# --- MyST --------------------------------------------------------------------
# Explicit anchors for headings up to level 3 make catalog entries
# (`## test_<name>`, `## bench_<name>`) deep-linkable (NC4).
myst_heading_anchors = 3

# Curated entities also appear in the complete namespace listings.
suppress_warnings = ["duplicate_declaration.cpp"]
