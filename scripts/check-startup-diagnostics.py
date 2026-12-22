#!/usr/bin/env python3
"""Exercise startup diagnostics at the launcher interface with the existing APK fixtures."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from startup_native_frames import module_ranges, sample_apk_frames

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "testapks"


def check_sample():
    # `sample` reports cumulative branch counts. Two samples end in the
    # ELF frame itself and four continue into the host's sleep function.
    sample = """Process:         java [100]
Call graph:
    6 Thread_42: Java: SDK 37 Main Thread
    + 6 JNI call (in libelfloader.dylib) [0x1000]
    +   6 ??? (in <unknown binary>) [0x4018]
    +     ! 4 nanosleep (in libsystem_kernel.dylib) [0x8000]
    5 Thread_99: Java: worker
    + 5 ??? (in <unknown binary>) [0x9000]
Total number in stack (recursive counted multiple, when >=5):
"""
    events = [{"stage": "elf-mapped", "pid": 100, "module": "libfixture.so", "build_id": "1234"}]
    modules = module_ranges("0x4000 0x100 lib/arm64-v8a/libfixture.so\n", events, 100)
    frames = sample_apk_frames(sample, 100, modules)
    assert frames == [{
        "tid": 42, "sample_count": 6, "apk_frames": [{
            "module": "lib/arm64-v8a/libfixture.so", "build_id": "1234", "offset": "0x18",
            "stack_samples": 6, "leaf_samples": 2,
        }],
    }], frames
    assert sample_apk_frames(sample, 101, modules) == []
    other = dict(events[0], build_id="5678")
    duplicate = "0x4000 0x100 lib/arm64-v8a/libfixture.so\n0x5000 0x100 lib/arm64-v8a/libfixture.so\n"
    assert sample_apk_frames(sample, 100, module_ranges(duplicate, events + [other], 100))[0][
        "apk_frames"][0]["build_id"] is None


def check(out):
    check_sample()
    launcher = os.environ.get("APKSIM_LAUNCHER", str(ROOT / "apksim"))
    offline = ["--no-network"] if sys.platform == "darwin" else []

    def diagnose(name, apk, expected, *args):
        directory = out / name
        command = [sys.executable, str(ROOT / "scripts/diagnose-startup.py"),
                   "--launcher", launcher, "--timeout", "8", str(directory),
                   str(FIXTURES / apk), "--", *offline, *args]
        result = subprocess.run(command, capture_output=True, text=True, timeout=30)
        assert result.returncode == expected, result.stdout + result.stderr
        report = json.loads((directory / "startup.json").read_text())
        assert report["exit_status"] == expected, report
        assert report["events"], report
        return report

    apk = "native-activity-fixture/fixture.apk"
    background = diagnose("no-activity", apk, 124, "--no-activity")
    assert any(e["stage"] == "framework-ready" for e in background["events"]), background
    assert not any(e["stage"] == "activity-resumed" for e in background["events"]), background
    assert "[apksim] activity-resumed " not in (out / "no-activity" / "launch.log").read_text()

    stalled = diagnose("timeout", "startup-fixture/startup-fixture.apk", 124, "--anr-timeout", "0")
    assert any(e["module"] == "libstartupfixture.so" and e["detail"].startswith("DT_INIT_ARRAY[")
               and e["offset"] is not None for e in stalled["unfinished"]), stalled
    assert not any(e["stage"] == "first-frame" for e in stalled["events"]), stalled
    assert stalled["milestones"]["java_libraries_loaded"] == [], stalled

    crashed = diagnose("crash", "gaps-fixture/gaps-fixture.apk", 134, "--feature", "gapsfixture.crash")
    assert crashed["crash"]["signal"] == "SIGSEGV", crashed
    assert crashed["crash"]["apk_frames"][0]["module"].endswith("/libgapsfixture.so"), crashed
    calls = [e["detail"] for e in crashed["crash"]["thread_events"] if e["stage"] == "unsupported"]
    assert calls[-2:] == ["apksim_fixture_missing_one", "apksim_fixture_missing_two"], crashed
    assert any(e["stage"] == "elf-mapped" and e["module"] == "libgapsfixture.so"
               for e in crashed["crash"]["thread_events"]), crashed
    assert crashed["milestones"]["java_libraries_loaded"] == ["libgapsfixture.so"], crashed
    assert not crashed["unfinished"], crashed

    onload = diagnose("jni-onload", "gaps-fixture/gaps-fixture.apk", 0,
                      "--feature", "gapsfixture.jni-onload", "--exit-after-first-frame")
    assert onload["milestones"]["java_libraries_loaded"] == ["libonload_valid.so"], onload
    results = [(e["module"], e["result"]) for e in onload["events"]
               if e["stage"] == "jni-onload" and e["state"] == "end"]
    assert results == [("libonload_valid.so", 0x00010004), ("libonload_invalid.so", 0x00010008)], results

    observed = diagnose("frame", apk, 0, "--exit-after-first-frame")
    stages = {e["stage"] for e in observed["events"]}
    assert {"activity-resumed", "first-frame", "native-surface-submitted"} <= stages, observed
    assert observed["milestones"] == {
        "java_libraries_loaded": [], "activities_resumed": ["android.app.NativeActivity"],
        "framework_first_frame": True, "native_surface": "software",
    }, observed
    assert not observed["unfinished"], observed
    env = dict(os.environ, APKSIM_HOME=str(out / "plain-state"), APKSIM_STANDBY="0")
    env.pop("APKSIM_STARTUP_TRACE", None)
    plain = subprocess.run([launcher, "--headless", "--timeout", "8", "--exit-after-first-frame",
                            *offline, str(FIXTURES / apk)], env=env, capture_output=True,
                           text=True, timeout=20)
    assert plain.returncode == 0 and "[apksim] first-frame " in plain.stderr, plain.stderr
    print("startup diagnostics recovered a stalled initializer and the faulting thread, and preserved first frame")


if __name__ == "__main__":
    if len(sys.argv) == 2:
        check(Path(sys.argv[1]).resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="apksim-startup-diagnostics-") as path:
            check(Path(path))
