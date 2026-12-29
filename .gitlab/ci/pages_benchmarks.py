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
        f'<strong class="benchmark-{css}">{label}</strong> {relative} ({change:+.5g} {escape(unit)})'
        f'<meter class="benchmark-{css}" min="0" max="100" value="{min(abs(percent), 100):.6g}" '
        f'aria-hidden="true"></meter>'
    )


def machine_table(baseline, ci):
    def details(data):
        if not data:
            return {}
        return {
            "Run": data["runner"],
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
    rows.extend([
        '<div class="table-wrapper"><table class="docutils benchmark-machines">',
        "<thead><tr><th>Environment</th><th>Local baseline</th><th>CI run</th></tr></thead><tbody>",
    ])
    for label in left or right:
        before, after = left.get(label, "Unavailable"), right.get(label, "Unavailable")
        rows.append(f'<tr><th scope="row">{label}</th><td>{escape(before)}</td><td>{escape(after)}</td></tr>')
    return "\n".join([*rows, "</tbody></table></div>"])


def performance_report(reference, current, destination, targets):
    downloads = set()
    rows = ["```{raw} html"]
    metadata = {}
    for label, source, folder in (("Local baseline", reference, "baseline"), ("CI run", current, "current")):
        path = source / "machine.json"
        metadata[folder] = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}
        if metadata[folder]:
            url = publish_download(path, destination, folder, downloads)
            rows.append(f'<p><a href="{url}" download>{label} metadata (JSON)</a></p>')
    baseline, ci = metadata["baseline"], metadata["current"]
    if baseline or ci:
        rows.append(machine_table(baseline, ci))
    if not baseline or not ci:
        rows.append("<p>Benchmark metadata is missing; a full comparison is unavailable.</p>")
    rows.extend([
        '<div class="table-wrapper"><table class="docutils benchmark-comparison">',
        "<thead><tr><th>Benchmark / case</th><th>Local median</th><th>CI median</th>"
        "<th>CI change vs. local</th></tr></thead>",
    ])
    for target in sorted(targets | {path.stem for path in reference.glob("bench_*.csv")}):
        rows.append("<tbody>")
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
        args = f"<code>{escape((after or before)['args'])}</code>" if after or before else ""
        if not before or not after:
            mismatch = "Workload metadata missing"
        elif before["args"] != after["args"]:
            mismatch = "Workload differs"
            args = f"Local: <code>{escape(before['args'])}</code> · CI: {args}"
        elif baseline["repetitions"] != ci["repetitions"] or baseline["hip_disabled"] != ci["hip_disabled"]:
            mismatch = "Measurement protocol or HIP configuration differs"
        else:
            mismatch = ""
        flags = " · Build flags differ" if before and after and before["flags"] != after["flags"] else ""
        links = " · ".join(csv_links)
        rows.append(f'<tr><th colspan="4" scope="rowgroup">{escape(target)} {args} {links}{flags}</th></tr>')
        if not left and not right:
            rows.append('<tr><td colspan="4">No baseline or CI measurements</td></tr>')
        for case in left | right:
            local, result = left.get(case), right.get(case)
            local_text = f"{local[0]:.6g} {escape(local[1])}" if local else "—"
            result_text = f"{result[0]:.6g} {escape(result[1])}" if result else "—"
            change = compare(local, result, mismatch)
            rows.append(f'<tr><th scope="row">{escape(case)}</th><td>{local_text}</td>'
                        f'<td>{result_text}</td><td>{change}</td></tr>')
        rows.append("</tbody>")
    rows.extend(["</table></div>", "```"])
    return "\n".join(rows) + "\n", downloads
