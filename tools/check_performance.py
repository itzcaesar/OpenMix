"""Compare a repeatable offline mix with the last successful main build."""
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile

METRICS = {"p50": "Median callback (us)", "p99": "99th percentile (us)",
           "cpuPct": "Process CPU (% of one core)", "impulseFrames": "Impulse delay (frames)"}


def measure(exe):
    output = subprocess.check_output([exe, "--regression"], text=True, errors="replace")
    print(output)
    runs = [dict(re.findall(r"(\w+)=([\d.]+)", line))
            for line in output.splitlines() if line.startswith("burst frames=128 ")]
    if len(runs) != 3:
        raise ValueError("Expected three audio measurements")
    values = {k: statistics.median(float(run[k]) for run in runs) for k in ("p50", "p99", "cpuPct")}
    values["impulseFrames"] = int(re.search(r"impulseFrames=(-?\d+)", output)[1])
    if not all(math.isfinite(v) and v > 0 for v in values.values()):
        raise ValueError("Invalid audio measurement")
    return values


def previous():
    # Only trust artifacts produced by successful main pushes, never PR jobs.
    runs = json.loads(subprocess.check_output([
        "gh", "run", "list", "--workflow", "build.yml", "--branch", "main",
        "--event", "push", "--status", "success", "--limit", "5", "--json", "databaseId"]))
    for run in runs:
        rid = str(run["databaseId"])
        artifacts = json.loads(subprocess.check_output([
            "gh", "api", f"repos/{os.environ['GITHUB_REPOSITORY']}/actions/runs/{rid}/artifacts"]))
        if not any(a["name"] == "Audio-performance" and not a["expired"] for a in artifacts["artifacts"]):
            continue
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run(["gh", "run", "download", rid, "-n", "Audio-performance", "-D", folder], check=True)
            return rid, json.loads((Path(folder) / "performance.json").read_text())
    return None, {}


def main():
    values = measure(sys.argv[1])
    Path("performance.json").write_text(json.dumps(values, indent=2))
    rid, old = previous()
    baseline = f"Compared with main run {rid}" if rid else "First baseline. No retained main measurements."
    rows = ["### Offline mixer performance", "", baseline, "",
            "48 kHz, 128 frames, 4 strips, 2 processed, 3 buses. Median of three runs.",
            "Impulse includes 5 ms of compressor lookahead and the true peak limiter.", "",
            "| Measurement | Current | Previous | Change |", "|---|---:|---:|---:|"]
    for metric, name in METRICS.items():
        value = values[metric]
        before = old.get(metric)
        delta = value / before - 1 if before else None
        change = f"{delta:+.1%}" if before else "-"
        rows.append(f"| {name} | {value:.2f} | {before or '-'} | {change} |")
        if delta is not None and delta > 0.30 and metric != "impulseFrames":
            print(f"::warning::{name} increased {change}. Compare runner load before attributing the change to code.")
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf8") as summary:
        print("\n".join(rows), file=summary)
    if values["impulseFrames"] != 247 or values["impulseFrames"] > old.get("impulseFrames", 247):
        raise SystemExit("Reference signal latency changed")
    if values["p99"] >= 1e6 * 128 / 48000:
        raise SystemExit("99th-percentile callback missed the block deadline in at least two runs")


if __name__ == "__main__":
    main()
