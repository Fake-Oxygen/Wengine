import csv
import json
import math
import shutil
from html import escape
from pathlib import Path


def publish_download(path, destination, folder, downloads):
    relative = Path(folder) / path.name
    (destination / folder).mkdir(parents=True, exist_ok=True)
    shutil.copyfile(path, destination / relative)
    downloads.add(Path("benchmarks") / relative)
    return relative.as_posix()


def read_measurements(path):
    measurements = {}
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            case, unit, value = row["case"], row["unit"], float(row["value"])
            if not case or case in measurements or not unit or not math.isfinite(value) or value <= 0:
                raise ValueError(f"{path}: duplicate or invalid measurement for {case!r}")
            measurements[case] = (value, unit)
    if not measurements:
        raise ValueError(f"{path}: no measurements")
    return measurements


def format_measurement(value, unit, *, signed=False):
    precision = "+.5g" if signed else ".6g"
    if unit == "/s" and abs(value) >= 1_000_000:
        value /= 1_000_000
        unit = "M/s"
    return f"{value:{precision}} {escape(unit)}"


def compare(reference, current, mismatch):
    if not reference:
        return "No baseline measurement"
    if not current:
        return "No CI measurement"
    baseline, baseline_unit = reference
    result, unit = current
    if baseline_unit != unit:
        return "Units differ"
    if mismatch:
        return mismatch
    change = result - baseline
    if change == 0:
        return "No change"
    percent = 100 * (change / baseline)
    better = change > 0 if unit == "/s" else change < 0
    css, label = ("better", "▲ Better") if better else ("worse", "▼ Worse")
    relative = f"{percent:+.1f}%" if abs(percent) >= 0.05 else f"{percent:+.2g}%"
    return (
        f'<div class="benchmark-delta"><strong>{relative}</strong>'
        f'<span class="benchmark-badge benchmark-{css}">{label}</span></div>'
        f'<span class="benchmark-detail">{format_measurement(change, unit, signed=True)}</span>'
        f'<meter class="benchmark-{css}" min="0" max="100" value="{min(abs(percent), 100):.6g}" '
        f'aria-hidden="true"></meter>'
    )


def machine_cards(baseline, ci, links):
    def details(data):
        if not data:
            return {}
        return {
            "CPU": f'{data["cpu"]} ({data["architecture"]})',
            "CPU topology": (
                f'{data["sockets"]} socket(s) × {data["cores_per_socket"]} cores × '
                f'{data["threads_per_core"]} threads; '
                f'{data["available_cpus"]} of {data["logical_cpus"]} logical CPUs available'
            ),
            "Memory visible to OS": f'{data["memory_kib"] / 2**20:.1f} GiB',
            "Cgroup limits": ", ".join(f"{key}={value}" for key, value in data["limits"].items()) or "Unavailable",
            "OS / kernel": f'{data["os"]} / {data["kernel"]}',
            "Runner architecture / image": " / ".join(
                item for item in (data.get("runner_arch"), data.get("runner_image")) if item
            ) or "—",
            "Compiler": data["compiler"],
            "Build / repetitions": f'{data["build_type"]} · {data["repetitions"]} runs per benchmark',
            "Capture timestamp (UTC)": data["captured_at"],
            "Commit": data["commit"],
        }

    left, right = details(baseline), details(ci)
    rows = []
    hardware = ("CPU", "CPU topology", "Memory visible to OS", "Cgroup limits")
    software = ("OS / kernel", "Runner architecture / image", "Compiler", "Build / repetitions")
    if left and right and any(left[field] != right[field] for field in hardware):
        rows.append("<p><strong>Hardware or resource limits differ.</strong> The deltas include those differences.</p>")
    if left and right:
        differences = ", ".join(field for field in software if left[field] != right[field])
        if differences:
            rows.append(f"<p><strong>Runner configuration differs:</strong> {differences}.</p>")
    rows.append('<div class="benchmark-machines">')
    for label, data, fields, folder in (
        ("Local baseline", baseline, left, "baseline"),
        ("CI run", ci, right, "current"),
    ):
        rows.append(f'<section class="benchmark-panel benchmark-machine"><h3>{label}</h3>')
        if fields:
            rows.extend([
                f'<p class="benchmark-cpu">{escape(data["cpu"])}</p>',
                f'<p>{fields["Memory visible to OS"]} · {data["available_cpus"]} logical CPUs available</p>',
                f'<p>{escape(fields["Compiler"])}</p>',
                '<details><summary>Full hardware and build details</summary><dl>',
            ])
            for name, value in fields.items():
                rows.append(f"<dt>{name}</dt><dd>{escape(value)}</dd>")
            rows.append(f'</dl><p><a href="{links[folder]}" download>Download {label} metadata (JSON)</a></p>')
            rows.append("</details>")
        else:
            rows.append("<p>Machine metadata unavailable.</p>")
        rows.append("</section>")
    return "\n".join([*rows, "</div>"])


def performance_report(reference, current, destination, targets):
    downloads = set()
    rows = ["```{raw} html"]
    metadata = {}
    metadata_links = {}
    for source, folder in ((reference, "baseline"), (current, "current")):
        path = source / "machine.json"
        metadata[folder] = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}
        if metadata[folder]:
            metadata_links[folder] = publish_download(path, destination, folder, downloads)
    baseline, ci = metadata["baseline"], metadata["current"]
    targets = sorted(targets | {path.stem for path in reference.glob("bench_*.csv")})
    rows.extend(['<nav class="benchmark-jump" aria-label="Jump to a benchmark">',
                 '<ul><li><a href="#machine-details">Machines</a></li>'])
    for target in targets:
        rows.append(f'<li><a href="#{escape(target)}">{escape(target.removeprefix("bench_"))}</a></li>')
    rows.append("</ul></nav>")
    for target in targets:
        csv_links = []
        samples = []
        for label, source, folder in (("Baseline CSV", reference, "baseline"), ("CI CSV", current, "current")):
            path = source / f"{target}.csv"
            samples.append(read_measurements(path) if path.is_file() else {})
            if path.is_file():
                url = publish_download(path, destination, folder, downloads)
                csv_links.append(f'<a href="{url}" download>{label}</a>')
        left, right = samples
        before = baseline.get("workloads", {}).get(target)
        after = ci.get("workloads", {}).get(target)
        command = f'{target} {(after or before)["args"]}' if after or before else ""
        workload = f'<code>{escape(command)}</code>' if command else ""
        if not before or not after:
            mismatch = "Workload metadata missing"
        elif before["args"] != after["args"]:
            mismatch = "Workload differs"
            local_command = f'{target} {before["args"]}'
            workload = f"Local: <code>{escape(local_command)}</code><br>CI: {workload}"
        elif baseline["repetitions"] != ci["repetitions"] or baseline["hip_disabled"] != ci["hip_disabled"]:
            mismatch = "Measurement protocol or HIP configuration differs"
        else:
            mismatch = ""
        cases = left | right
        expanded = " open" if len(cases) <= 8 else ""
        count = f"{len(cases)} {'case' if len(cases) == 1 else 'cases'}"
        rows.append(
            f'<details class="benchmark-panel benchmark-group" id="{escape(target)}"{expanded}>'
            f'<summary><code>{escape(target)}</code><span>{count}</span></summary>'
        )
        if workload:
            rows.append(f'<p class="benchmark-workload">{workload}</p>')
        if csv_links:
            rows.append(f'<p class="benchmark-links">{" ".join(csv_links)}</p>')
        if before and after and before["flags"] != after["flags"]:
            rows.append('<p class="benchmark-detail">Build flags differ.</p>')
        if not cases:
            rows.append("<p>No baseline or CI measurements.</p>")
        for case in cases:
            local, result = left.get(case), right.get(case)
            name, *context = case.split(" · ")
            local_text = format_measurement(*local) if local else "—"
            result_text = format_measurement(*result) if result else "—"
            change = compare(local, result, mismatch)
            case_context = f'<p class="benchmark-detail">{escape(" · ".join(context))}</p>' if context else ""
            rows.extend([
                '<div class="benchmark-case">',
                f'<div><p><strong>{escape(name)}</strong></p>{case_context}</div>',
                '<dl class="simple benchmark-stats">',
                f'<div><dt>Local median</dt><dd>{local_text}</dd></div>',
                f'<div><dt>CI median</dt><dd>{result_text}</dd></div>',
                f'<div class="benchmark-change"><dt>Change vs. local</dt><dd>{change}</dd></div>',
                "</dl></div>",
            ])
        rows.append("</details>")
    rows.extend(["```", "", "## Machine details", "", "```{raw} html"])
    rows.extend([machine_cards(baseline, ci, metadata_links), "```"])
    return "\n".join(rows) + "\n", downloads
