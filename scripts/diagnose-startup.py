#!/usr/bin/env python3
"""Run one cold APKSim launch and collect its startup events outside the JVM."""
import argparse
import json
import os
from pathlib import Path
import re
import signal
import stat
import subprocess
import sys
import time
import uuid

from startup_native_frames import crash_apk_frames, module_ranges, sample_apk_frames

ROOT = Path(__file__).resolve().parents[1]
FAULT = re.compile(r"^#\s+(SIG[A-Z0-9]+) .*? at pc=(0x[0-9a-f]+), pid=(\d+), tid=(\d+)")


def captured_text(path, limit):
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        with os.fdopen(fd, "rb") as stream:
            if stat.S_ISREG(os.fstat(fd).st_mode):
                return stream.read(limit).decode("utf-8", errors="replace")
    except OSError:
        pass
    return ""


def read_events(path):
    events = []
    incomplete = 0
    # The journal caps native records and named Java milestones independently.
    for line in captured_text(path, 4 * 1024 * 1024).splitlines(keepends=True):
        try:
            if not line.endswith("\n"):
                raise ValueError("incomplete record")
            t, pid, tid, crash_tid, stage, state, module, space, build_id, offset, detail, result = line[:-1].split("\t")
            events.append({
                "at_ns": int(t), "pid": int(pid), "tid": tid, "crash_tid": int(crash_tid) or None,
                "stage": stage, "state": state, "module": optional(module), "loader": int(space),
                "build_id": optional(build_id), "offset": optional(offset), "detail": optional(detail),
                "result": int(result) if stage in {"jni-onload", "dlopen", "dlsym"} and state != "begin" else None,
            })
        except ValueError:
            incomplete += 1
    return sorted(events, key=lambda e: e["at_ns"]), incomplete


def optional(value):
    return None if value == "-" else value


def milestones(events):
    instants = [event for event in events if event["state"] == "instant"]
    return {
        "java_libraries_loaded": list(dict.fromkeys(e["detail"] for e in instants
                                                    if e["stage"] == "java-library-loaded" and e["detail"])),
        "activities_resumed": list(dict.fromkeys(e["detail"] for e in instants
                                                 if e["stage"] == "activity-resumed" and e["detail"])),
        "framework_first_frame": any(e["stage"] == "first-frame" for e in instants),
        "native_surface": next((e["detail"] for e in instants if e["stage"] == "native-surface-submitted"), None),
    }


def unfinished_phases(events):
    pending = {}
    for event in events:
        # Recursion can produce indistinguishable frames; each completion closes only its own entry.
        key = tuple(event[name] for name in ("pid", "tid", "stage", "module", "loader", "offset", "detail"))
        if event["state"] == "begin":
            pending.setdefault(key, []).append(event)
        elif event["state"] == "end" and pending.get(key):
            pending[key].pop()
    return sorted((e for stack in pending.values() for e in stack), key=lambda e: e["at_ns"])


def read_crash(directory, pid, events, modules):
    lines = captured_text(directory / f"hs_err_pid{pid}.log", 64 * 1024).splitlines()
    match = next((m for line in lines if (m := FAULT.match(line))), None)
    if match is None or int(match[3]) != pid:
        return None
    fault = next((m[1] for line in lines if line.startswith("siginfo:")
                  and (m := re.search(r"si_addr:\s*(0x[0-9a-f]+)", line))), None)
    crash_tid = int(match[4])
    same_thread = [e for e in events if e["pid"] == pid and e["crash_tid"] == crash_tid]
    return {"signal": match[1], "pc": match[2], "fault_address": fault, "pid": pid,
            "crash_tid": crash_tid, "thread_events": same_thread[-24:],
            "apk_frames": crash_apk_frames(lines, modules)}


def sample_process(proc, out, offsets, started):
    samples = []
    for offset in sorted(set(offsets)):
        try:
            proc.wait(timeout=max(0, started + offset - time.monotonic()))
            break
        except subprocess.TimeoutExpired:
            path = out / f"sample-{offset:g}s.txt"
            try:
                result = subprocess.run(["/usr/bin/sample", str(proc.pid), "1", "10", "-file", str(path)],
                                        capture_output=True, text=True, timeout=4)
                status = result.returncode
            except (OSError, subprocess.TimeoutExpired):
                status = None
            samples.append({"after_seconds": offset, "status": status, "file": path.name if path.exists() else None})
    return samples


def stop_process(proc):
    if proc.poll() is not None:
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
        proc.wait(timeout=3)
    except ProcessLookupError:
        proc.wait()
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait()


def run(args, launch_options):
    out = args.output.resolve()
    out.mkdir(mode=0o700, parents=True)
    state = out / "state"
    state.mkdir()
    journal = state / "startup.tsv"
    env = dict(os.environ, APKSIM_HOME=str(state), APKSIM_STANDBY="0", APKSIM_APK_AOT_AUTO="0",
               APKSIM_STARTUP_TRACE=str(journal))
    env.pop("APKSIM_STARTUP_CALLS", None)
    if args.calls:
        env["APKSIM_STARTUP_CALLS"] = "1"
    log = out / "launch.log"
    timed_out = False
    with log.open("wb") as stream:
        command = [args.launcher, "--headless", "--timeout", str(args.timeout), *launch_options,
                   str(args.apk.resolve())]
        started = time.monotonic()
        proc = subprocess.Popen(command, env=env, stdout=stream, stderr=subprocess.STDOUT, start_new_session=True)
        try:
            samples = sample_process(proc, out, args.sample_at, started)
            code = proc.wait(timeout=max(0, started + args.timeout + 8 - time.monotonic()))
        except subprocess.TimeoutExpired:
            code = 124
            timed_out = True
        finally:
            stop_process(proc)
    code = code if code >= 0 else 128 - code
    events, incomplete = read_events(journal)
    scratch = state / "tmp" / str(proc.pid)
    modules = [] if scratch.is_symlink() else module_ranges(
        captured_text(scratch / "elf-modules", 1024 * 1024), events, proc.pid)
    crash = None if scratch.is_symlink() else read_crash(scratch, proc.pid, events, modules)
    for sample in samples:
        if sample["file"]:
            text = captured_text(out / sample["file"], 4 * 1024 * 1024)
            sample["apk_threads"] = sample_apk_frames(text, proc.pid, modules)
    unfinished = unfinished_phases(events)
    completed = next((e for e in reversed(events) if e["state"] == "end"
                      or e["state"] == "instant" and e["stage"] not in {"unsupported", "trace-limit"}), None)
    report = {
        "schema_version": 1, "launch_id": uuid.uuid4().hex, "host": sys.platform, "exit_status": code,
        "collector_timeout": timed_out, "incomplete_records": incomplete, "events": events,
        "milestones": milestones(events), "last_completed": completed, "unfinished": unfinished,
        "crash": crash, "samples": samples,
    }
    (out / "startup.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"APKSim exit {code}, {len(events)} startup events, report {out / 'startup.json'}")
    for phase in unfinished[-4:]:
        print(f"  {phase['module']} {phase['detail'] or phase['stage']} at {phase['offset']} is still active")
    if crash is not None:
        print(f"  {crash['signal']} at {crash['pc']}, thread {crash['crash_tid']}, "
              f"{len(crash['thread_events'])} preceding events retained")
        if crash["apk_frames"]:
            frame = crash["apk_frames"][0]
            print(f"  first APK stack frame: {frame['module']}+{frame['offset']}")
    return code


def main(argv):
    forwarded = []
    if "--" in argv:
        index = argv.index("--")
        argv, forwarded = argv[:index], argv[index + 1:]
    parser = argparse.ArgumentParser(description=__doc__, epilog="APKSim options follow --.")
    parser.add_argument("output", type=Path, help="new private directory for the report and launch log")
    parser.add_argument("apk", type=Path)
    parser.add_argument("--launcher", default=str(ROOT / "apksim"), help="path to a local APKSim launcher")
    parser.add_argument("--timeout", type=int, default=30, help="launch timeout in seconds")
    parser.add_argument("--calls", action="store_true", help="include public dlopen and dlsym outcomes")
    parser.add_argument("--sample-at", type=float, action="append", default=[],
                        help="sample the macOS process for one second at this many seconds from launch (repeatable)")
    args = parser.parse_args(argv)
    if not args.apk.is_file():
        parser.error("APK must be a local file")
    if args.timeout <= 0 or any(not 0 < t < args.timeout for t in args.sample_at):
        parser.error("timeout must be positive and sample times must fall within it")
    if args.sample_at and sys.platform != "darwin":
        parser.error("--sample-at requires macOS")
    if any(option in forwarded for option in ("--timeout", "--engine", "--instrument", "--no-sandbox")):
        parser.error("the diagnostic launch uses its own timeout, engine and sandbox settings")
    try:
        return run(args, forwarded)
    except OSError as error:
        parser.exit(2, f"diagnose-startup: {error}\n")


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
