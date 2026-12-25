#!/usr/bin/env python3
"""Compare direct cold launches with cold launches after APK preparation.

Usage: bench-prepare.py APK [--prepare-profile FILE] [--rounds N] [--journey LOCAL.py] [--output FILE]
Run from a built and trained checkout on macOS. Each launch gets an empty APK cache and data directory.
Both arms reuse the trained framework AOT and any framework cache files available in the checkout.
The preparation arm uses --prepare by default and --prepare-startup when given an existing profile.
A local journey can define exercise(process, state, started, row, evidence) to drive an app past first frame
using --control. It must quit the instance when done. Its numeric *_ms fields are included in the summary.
"""
import argparse
from functools import partial
import json
import math
import os
from pathlib import Path
import re
import runpy
import shutil
import statistics
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
MARK = re.compile(r"^\[apksim\] ([a-z][a-z-]+)\s+(\d+) ms$", re.MULTILINE)
FRAMEWORK_CACHE_FILE = re.compile(r"cp-[0-9a-f]+\.idx|fontmap-[0-9a-f]+\.bin|resources-[0-9a-f]+-\d+\.arsc")


def framework_cache():
    archive = ROOT / "work" / "app.aot"
    stamp = ROOT / "work" / "app.aot.root"
    runtime = ROOT / "work" / "apksim.jar"
    try:
        info = archive.stat()
        if stamp.read_text().strip() == str(ROOT) and info.st_size and info.st_mtime_ns >= runtime.stat().st_mtime_ns:
            return archive, stamp
    except OSError:
        pass
    raise RuntimeError(f"missing or stale framework AOT for {ROOT}; run scripts/train.sh from that path")


def seed_framework_cache(state):
    for path in framework_cache():
        shutil.copy2(path, state / path.name)
    source = ROOT / "work" / "cache" / "framework"
    files = [path for path in source.glob("*") if FRAMEWORK_CACHE_FILE.fullmatch(path.name)
             and not path.is_symlink() and path.is_file()]
    if files:
        destination = state / "cache" / "framework"
        destination.mkdir(parents=True)
        for path in files:
            shutil.copy2(path, destination / path.name)
    return len(files)


def elapsed_ms(started):
    return round((time.monotonic() - started) * 1000)


def prepare(args, apk, state, env, row, *, profile=None):
    options = ["--prepare"] if profile is None else ["--prepare-startup", "--prepare-profile", profile]
    started = time.monotonic()
    result = subprocess.run(args + options + [apk], env=env, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE, text=True, errors="replace", timeout=60)
    row["prepare_ms"] = elapsed_ms(started)
    row["prepare_mode"] = options[0].removeprefix("--")
    row["prepare_status"] = result.returncode
    row["prepare_detail"] = next((line for line in result.stderr.splitlines()
                                  if line.startswith("[apksim] prepare: ")), None)
    cache = state / "cache"
    framework = cache / "framework"
    row["prepared_cache_bytes"] = sum(path.stat().st_size for path in cache.rglob("*")
                                      if not path.is_relative_to(framework) and path.is_file())
    if result.returncode:
        raise RuntimeError(f"{options[0]} exited {result.returncode}")


def run_trial(apk, preparation=None, journey=None, evidence=None):
    row = {"mode": "prepare" if preparation else "direct", "prepare_ms": 0, "ok": False}
    with tempfile.TemporaryDirectory(prefix="apksim-prepare-bench-") as temp:
        state = Path(temp).resolve()
        row["framework_cache_files"] = seed_framework_cache(state)
        env = {name: value for name, value in os.environ.items() if not name.startswith("APKSIM_")}
        env.update(APKSIM_HOME=str(state), APKSIM_STANDBY="0", APKSIM_NO_DEFAULTS="1",
                   APKSIM_DEVICE_PROFILE="", APKSIM_APK_AOT_AUTO="0", APKSIM_NO_CORE="1")
        args = [ROOT / "apksim", "--headless", "--no-network", "--no-relaunch-on-exit"]
        try:
            if preparation:
                preparation(args, apk, state, env, row)
            mode = ["--control", "auto"] if journey else ["--exit-after-first-frame"]
            row["load"] = round(os.getloadavg()[0], 2)
            log = state / "launch.log"
            with log.open("wb") as output:
                started = time.monotonic()
                env["APKSIM_T0"] = str(time.time_ns() // 1_000_000)
                process = subprocess.Popen(args + mode + ["--timeout", "55", apk],
                                           env=env, stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT)
            try:
                if journey:
                    journey(process, state, started, row, evidence)
                row["exit_status"] = process.wait(timeout=60)
                if row["exit_status"] != 0:
                    raise RuntimeError(f"APKSim exited {row['exit_status']}")
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=4)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                raw = log.read_text(errors="replace")
                row["launch_marks"] = {name: int(ms) for name, ms in MARK.findall(raw)}
            frame = row["launch_marks"].get("first-frame")
            if frame is None:
                raise RuntimeError("APKSim did not report first-frame")
            row["first_frame_ms"] = frame
            row["prepare_plus_first_frame_ms"] = row["prepare_ms"] + frame
            row["ok"] = True
        except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
            row["error"] = str(error)
    return row


def summarize(rows):
    summary = {}
    for mode in ("direct", "prepare"):
        attempts = [row for row in rows if row["mode"] == mode]
        passed = [row for row in attempts if row["ok"]]
        keys = {key for row in passed for key in row if key.endswith("_ms") or key == "prepared_cache_bytes"}
        metrics = {}
        for key in sorted(keys):
            values = sorted(row[key] for row in passed if isinstance(row.get(key), (int, float)))
            if values:
                metrics[key] = {"p50": statistics.median(values), "p95": values[math.ceil(len(values) * .95) - 1]}
        summary[mode] = {"passed": len(passed), "total": len(attempts), "metrics": metrics}
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("apk", type=Path)
    parser.add_argument("--prepare-profile", type=Path, help="compare with startup preparation using this profile")
    parser.add_argument("--rounds", type=int, default=8, help="number of alternating pairs (default: 8)")
    parser.add_argument("--journey", type=Path, help="trusted local Python file defining exercise()")
    parser.add_argument("--output", type=Path, help="write the full JSON results to this file")
    args = parser.parse_args()
    if args.rounds < 1 or not args.apk.is_file():
        parser.error("supply an existing APK and at least one round")
    if args.output and args.output.exists() and any(
            source and source.exists() and args.output.samefile(source)
            for source in (args.apk, args.prepare_profile, args.journey)):
        parser.error("--output must not overwrite an input file")
    if args.prepare_profile and not args.prepare_profile.is_file():
        parser.error("--prepare-profile needs an existing profile file")
    try:
        framework_cache()
    except RuntimeError as error:
        parser.error(str(error))
    journey = runpy.run_path(str(args.journey)).get("exercise") if args.journey else None
    if args.journey and not callable(journey):
        parser.error("the journey must define exercise(process, state, started, row, evidence)")
    preparation = partial(prepare, profile=args.prepare_profile.resolve()) if args.prepare_profile else prepare
    rows = []
    for i in range(1, args.rounds + 1):
        order = (False, True) if i % 2 else (True, False)
        for prepared in order:
            row = dict(run=i, **run_trial(args.apk.resolve(), preparation if prepared else None, journey))
            print(json.dumps(row, ensure_ascii=False), flush=True)
            rows.append(row)
    summary = summarize(rows)
    print(json.dumps(summary, indent=2, ensure_ascii=False))
    if args.output:
        args.output.write_text(json.dumps({"rounds": rows, "summary": summary}, indent=2, ensure_ascii=False) + "\n")
    return 0 if all(row["ok"] for row in rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
