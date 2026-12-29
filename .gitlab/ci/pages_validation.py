from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import quote, unquote, urljoin, urlsplit


class PageLinks(HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.anchors = set()
        self.links = set()
        self.references = set()
        self.feed(path.read_text(encoding="utf-8"))
        self.close()

    def handle_starttag(self, tag, attrs):
        for attr, value in attrs:
            if not value:
                continue
            if attr == "id" or (tag == "a" and attr == "name"):
                self.anchors.add(value)
            if tag == "a" and attr == "href":
                self.links.add(value)
            if attr in ("href", "src"):
                self.references.add(value)


def require_files(site, paths):
    for path in sorted(paths):
        file = site / path
        if not file.is_file() or file.stat().st_size == 0:
            raise ValueError(f"Missing or empty Pages file: {path}")


def validate_site(site, site_url, benchmark_downloads, release_links):
    root = Path("index.html")
    docs = Path("docs/index.html")
    coverage = Path("coverage/index.html")
    benchmarks = Path("benchmarks/index.html")
    ci = Path("ci/index.html")
    required_links = {
        root: {docs, coverage, benchmarks, ci},
        docs: {root},
        coverage: {root},
        benchmarks: {root, *benchmark_downloads},
        ci: {root, benchmarks},
    }
    require_files(site, {
        *required_links, *benchmark_downloads, Path("_static/hub.css"), Path("_static/bootstrap-utilities.min.css"),
    })
    base = urlsplit(site_url.rstrip("/") + "/")
    pages = {file.relative_to(site): PageLinks(file) for file in site.rglob("*.html")}
    paths = {file.relative_to(site) for file in site.rglob("*") if file.is_file() and file.stat().st_size}
    coverage_links = {}

    for path, page in sorted(pages.items()):
        relative = quote(path.as_posix())
        if path.name == "index.html":
            relative = relative.removesuffix("index.html")
        page_url = urljoin(base.geturl(), relative)
        destinations = set()
        for reference in sorted(page.references):
            target = urlsplit(urljoin(page_url, reference))
            if (target.scheme, target.netloc) != (base.scheme, base.netloc):
                continue
            target_path = unquote(target.path)
            if not target_path.startswith(base.path):
                raise ValueError(f"{path}: Pages URL leaves the site: {reference}")
            target_path = Path(target_path.removeprefix(base.path))
            if target.path.endswith("/"):
                target_path /= "index.html"
            elif target_path not in paths and (target_path / "index.html") in paths:
                target_path /= "index.html"
            if target_path not in paths:
                raise ValueError(f"{path}: missing Pages link target: {reference}")
            if target.fragment and target_path in pages and unquote(target.fragment) not in pages[target_path].anchors:
                raise ValueError(f"{path}: missing Pages anchor: {reference}")
            if reference in page.links:
                destinations.add(target_path)

        expected = required_links.get(path, set())
        if path.parts[0] in ("docs", "coverage"):
            expected = expected | {root}
        missing = expected - destinations
        if missing:
            raise ValueError(f"{path}: missing navigation to {', '.join(map(str, sorted(missing)))}")
        if path in (root, benchmarks, ci) and not release_links <= page.links:
            raise ValueError(f"{path}: missing published commit or pipeline link")
        if path.parts[0] == "coverage":
            coverage_links[path] = destinations

    pending = {coverage}
    reachable = set()
    while pending:
        page = pending.pop()
        reachable.add(page)
        pending.update((coverage_links[page] & coverage_links.keys()) - reachable)
    annotated_sources = {path for path in coverage_links if path.name.endswith(".gcov.html")}
    if not annotated_sources:
        raise ValueError("Coverage report has no annotated source pages")
    if annotated_sources - reachable:
        raise ValueError(f"Unreachable coverage source: {min(annotated_sources - reachable)}")
