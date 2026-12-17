"""Summarize one or more PresentMon 2.x CSVs (the A/B of the flip meter checkbox).

Usage:
    python summarize.py metrics/unchecked_*.csv metrics/checked_*.csv

Only the standard library is used. Column names differ between PresentMon builds, so every
metric is located by a case-insensitive substring instead of an exact name; whatever was not
found is simply reported as missing.
"""

import csv
import glob
import os
import statistics
import sys

# metric key -> substrings to look for in the CSV header (lower case, in order of preference)
METRICS = {
    "fps": ["fps"],
    "between_presents_ms": ["msbetweenpresents", "betweenpresents"],
    "until_displayed_ms": ["msuntildisplayed", "untildisplayed"],
    "between_display_change_ms": ["msbetweendisplaychange", "betweendisplaychange"],
    "in_present_api_ms": ["msinpresentapi", "inpresentapi"],
    "gpu_latency_ms": ["msgpulatency", "gpulaten"],
    "click_to_photon_ms": ["msclicktophotonlatency", "clicktophoton"],
    "all_input_to_photon_ms": ["msallinputtophotonlatency", "allinputtophoton"],
    "display_latency_ms": ["displaylatency"],
}

PERCENTILES = (0.50, 0.95, 0.99)


def percentile(sorted_values, q):
    if not sorted_values:
        return float("nan")
    k = (len(sorted_values) - 1) * q
    lo, hi = int(k), min(int(k) + 1, len(sorted_values) - 1)
    return sorted_values[lo] + (sorted_values[hi] - sorted_values[lo]) * (k - lo)


def pick_column(header, needles):
    lowered = {h.lower().strip(): h for h in header}
    for needle in needles:
        for low, original in lowered.items():
            if needle in low:
                return original
    return None


def to_float(text):
    try:
        value = float(text)
    except (TypeError, ValueError):
        return None
    if value != value or value in (float("inf"), float("-inf")):
        return None
    return value


def summarize(path):
    with open(path, newline="", encoding="utf-8-sig") as handle:
        rows = list(csv.DictReader(handle))

    if not rows:
        print(f"== {os.path.basename(path)}: empty")
        return

    header = list(rows[0].keys())
    columns = {key: pick_column(header, needles) for key, needles in METRICS.items()}
    chain_col = pick_column(header, ["swapchainaddress", "swapchain"])
    app_col = pick_column(header, ["application", "processname"])
    pid_col = pick_column(header, ["processid"])
    time_col = pick_column(header, ["timeinseconds", "time"])
    mode_col = pick_column(header, ["presentmode"])
    frame_col = pick_column(header, ["frame"])

    if app_col is None and chain_col is None:
        print(f"== {os.path.basename(path)}: no PresentMon columns found, header: {header[:12]}")
        return

    groups = {}
    for row in rows:
        key = (
            row.get(app_col, "?") if app_col else "?",
            row.get(pid_col, "?") if pid_col else "?",
            row.get(chain_col, "?") if chain_col else "?",
        )
        groups.setdefault(key, []).append(row)

    print(f"== {os.path.basename(path)}  ({len(rows)} rows, {len(groups)} swapchain group(s))")
    found = ", ".join(k for k, v in columns.items() if v)
    print("   metrics found: " + (found or "(none)"))

    # The output swapchain is the one PresentMon logged the most frames on
    ranked = sorted(groups.items(), key=lambda item: len(item[1]), reverse=True)
    for (app, pid, chain), group in ranked[:3]:
        header_bits = [f"{app} pid {pid}", f"swapchain {chain}", f"{len(group)} frames"]
        if mode_col:
            modes = sorted({r.get(mode_col, "") for r in group if r.get(mode_col)})
            if modes:
                header_bits.append("mode " + "/".join(modes))
        print("\n   " + " | ".join(header_bits))

        if time_col:
            times = [to_float(r.get(time_col)) for r in group]
            times = [t for t in times if t is not None]
            if len(times) >= 2 and times[-1] > times[0]:
                span = times[-1] - times[0]
                print(f"     span {span:.2f} s -> {len(group) / span:.1f} frames/s")

        for key, column in columns.items():
            if column is None or key == "fps":
                continue
            values = sorted(v for v in (to_float(r.get(column)) for r in group) if v is not None)
            if not values:
                continue
            mean = statistics.fmean(values)
            p50, p95, p99 = (percentile(values, q) for q in PERCENTILES)
            print(
                f"     {key:<26} n={len(values):<5} mean={mean:6.2f}  p50={p50:6.2f}  "
                f"p95={p95:6.2f}  p99={p99:6.2f}  max={values[-1]:6.2f}"
            )
    print()


def expand(argv):
    # glob treats backslash as an escape character, so "..\..\metrics\*.csv" from PowerShell finds
    # nothing; normalize the separators first and only fall back to a literal path when there is no
    # wildcard in the argument
    paths = []
    for arg in argv:
        normalized = arg.replace("\\", "/")
        if any(ch in normalized for ch in "*?["):
            paths.extend(sorted(glob.glob(normalized)))
        elif os.path.isfile(normalized):
            paths.append(normalized)
    return paths


def main(argv):
    paths = expand(argv)
    if not paths:
        print(__doc__)
        return 1
    for path in paths:
        summarize(path)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
