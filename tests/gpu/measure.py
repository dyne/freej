"""Tiny replay metric checks; also usable to validate retained benchmark JSON."""
import copy
import datetime
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

SCENES = ("one-movie", "two-videos-logo-caption", "eight-translucent-tiles", "no-clear-feedback")
METRICS = {"preparation_ns", "filters_ns", "controls_ns", "placement_ns", "blend_ns", "compose_ns",
           "clear_ns", "cpu_materialization_ns", "completion_ns", "cpu_ns", "cadence_wait_ns",
           "injected_wait_ns", "submit_ns", "presentation_wait_ns", "upload_bytes", "download_bytes", "late_ns"}


def verify(report):
    assert {"schema", "scene", "width", "height", "mode", "samples", "warmup", "period_ns",
            "delay_ns", "delay_kind", "cold_setup_ns", "cold_setup_cpu_ns", "inputs", "frames",
            "percentiles", "late_frames", "peak_rss_bytes", "output_sha256", "percentile_method",
            "clock", "stage_contract", "unavailable"} <= report.keys(), "missing report fields"
    assert report["schema"] == 1 and report["samples"] > 0
    assert report["scene"] in SCENES and report["mode"] in ("paced", "unpaced")
    assert set(report["percentiles"]) == METRICS, "missing percentile fields"
    frames = report["frames"]
    assert len(frames) == 1 + report["warmup"] + report["samples"], "sample count mismatch"
    assert frames[0]["kind"] == "cold"
    assert sum(f["kind"] == "warmup" for f in frames) == report["warmup"]
    measured = [f for f in frames if f["kind"] == "measured"]
    assert len(measured) == report["samples"]
    assert report["late_frames"] == sum(f["late"] for f in measured)
    assert report["cold_setup_ns"] > 0 and report["cold_setup_cpu_ns"] >= 0
    assert report["peak_rss_bytes"] is None or report["peak_rss_bytes"] > 0
    for tick, frame in enumerate(frames):
        assert frame["kind"] == ("cold" if tick == 0 else "warmup" if tick <= report["warmup"] else "measured")
        assert frame["tick"] == tick and frame["output_generation"] == tick + 1
        assert (frame["clock_num"], frame["clock_den"]) == (tick, 25)
        metrics = frame["metrics"]
        assert set(metrics) == METRICS, "missing metric fields"
        assert all(isinstance(n, int) and n >= 0 for n in metrics.values())
        assert frame["complete_ns"] >= frame["begin_ns"] >= frame["release_ns"]
        assert frame["deadline_ns"] - frame["release_ns"] == report["period_ns"]
        assert frame["late"] == (frame["complete_ns"] > frame["deadline_ns"])
        assert metrics["completion_ns"] == frame["complete_ns"] - frame["begin_ns"]
        assert metrics["late_ns"] == max(0, frame["complete_ns"] - frame["deadline_ns"])
        assert metrics["compose_ns"] >= metrics["placement_ns"] + metrics["blend_ns"]
        assert (metrics["clear_ns"] == 0) == (report["scene"] == "no-clear-feedback")
        count = 1 if report["scene"] == "one-movie" else 4 if report["scene"] == "two-videos-logo-caption" else 8
        movies = min(2, count) if report["scene"] in SCENES[:2] else 0
        assert frame["filter_calls"] == (movies if tick else 0)
        assert (metrics["filters_ns"] > 0) == (frame["filter_calls"] > 0)
        assert frame["placement_calls"] == count and 0 < frame["blend_calls"] <= count
        assert all(metrics[key] == 0 for key in ("submit_ns", "presentation_wait_ns", "upload_bytes", "download_bytes"))
        if report["mode"] == "paced":
            assert frame["release_ns"] == tick * report["period_ns"]
        else:
            assert metrics["cadence_wait_ns"] == 0
        if frame["delay_injected"]:
            assert metrics["injected_wait_ns"] >= report["delay_ns"]
            assert metrics["completion_ns"] >= metrics["injected_wait_ns"]
            if report["delay_ns"] > report["period_ns"]:
                assert frame["late"], "deliberate delay exceeding deadline escaped detection"
        else:
            assert metrics["injected_wait_ns"] == 0
    for key, summary in report["percentiles"].items():
        ordered = sorted(f["metrics"][key] for f in measured)
        assert summary == dict(count=len(ordered), p50=ordered[math.ceil(.5 * len(ordered)) - 1],
                               p95=ordered[math.ceil(.95 * len(ordered)) - 1],
                               p99=ordered[math.ceil(.99 * len(ordered)) - 1])
    assert len(report["inputs"]) == count
    assert all(len(source["sha256"]) == 64 and source["input_stride"] >= source["width"] * 4
               for source in report["inputs"])
    assert len(report["output_sha256"]) == 64


def capture(driver, root, scene, width, height, samples, warmup, mode, period_us, delay_us=0, delay_kind="none", label=None):
    name = label or scene + "-" + mode
    output = root / (name + ".json")
    log = root / (name + ".log")
    command = [str(driver), str(output), scene, str(width), str(height), str(samples), str(warmup),
               mode, str(period_us), str(delay_us), delay_kind]
    driver_hash = hashlib.sha256(driver.read_bytes()).hexdigest()
    start = datetime.datetime.now(datetime.timezone.utc).isoformat()
    with log.open("wb") as stream:
        result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, timeout=120)
    end = datetime.datetime.now(datetime.timezone.utc).isoformat()
    entry = dict(command=command, cwd=str(Path.cwd()), exit=result.returncode, startedAt=start, observedAt=end,
                 driver_sha256=driver_hash,
                 log=str(log), log_sha256=hashlib.sha256(log.read_bytes()).hexdigest())
    if result.returncode:
        raise AssertionError(f"replay exited {result.returncode}; diagnostic={log}")
    report = json.loads(output.read_text())
    verify(report)
    entry.update(report=str(output), sha256=hashlib.sha256(output.read_bytes()).hexdigest(),
                 counts=dict(total=len(report["frames"]), cold=1, warmup=warmup, measured=samples))
    return report, entry


def accounting_controls(report):
    for corruption in ("count", "percentile", "metric", "category", "filter", "pacing"):
        bad = copy.deepcopy(report)
        if corruption == "count": bad["samples"] += 1
        elif corruption == "percentile": bad["percentiles"]["completion_ns"]["count"] += 1
        elif corruption == "metric": bad["frames"][0]["metrics"].pop("blend_ns")
        elif corruption == "category": bad["frames"][1]["kind"] = "measured"
        elif corruption == "filter": bad["frames"][1]["filter_calls"] += 1
        else: bad["frames"][0]["metrics"]["cadence_wait_ns"] = 1
        try:
            verify(bad)
        except AssertionError:
            pass
        else:
            raise AssertionError(f"corrupt {corruption} accounting escaped detection")
    return 6


def main():
    driver, scratch = map(Path, sys.argv[1:])
    scratch.mkdir(parents=True, exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="run-", dir=scratch))
    checks = []
    for scene in SCENES:
        pair = []
        for mode in ("unpaced", "paced"):
            report, entry = capture(driver, run, scene, 17, 11, 5, 2, mode, 1000)
            pair.append(report)
            checks.append(entry)
        assert pair[0]["inputs"] == pair[1]["inputs"] and pair[0]["output_sha256"] == pair[1]["output_sha256"]
    for phase in ("warmup", "measured"):
        report, entry = capture(driver, run, "one-movie", 17, 11, 5, 2, "unpaced", 1000, 5000, phase, "delay-" + phase)
        checks.append(entry)
        injected = [f for f in report["frames"] if f["delay_injected"]]
        assert len(injected) == 1 and injected[0]["kind"] == phase
        assert accounting_controls(report) == 6
    (run / "checks.json").write_text(json.dumps(checks, indent=2) + "\n")
    summary = dict(evidence=str(run), driver_runs=len(checks), frames=sum(c["counts"]["total"] for c in checks),
                   measured_samples=sum(c["counts"]["measured"] for c in checks),
                   warmup_excluded=sum(c["counts"]["warmup"] for c in checks), cold_excluded=len(checks),
                   delay_controls=2, accounting_controls=12, percentile_qualification="smoke only")
    (scratch / "latest.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary, sort_keys=True))


if __name__ == "__main__":
    main()
