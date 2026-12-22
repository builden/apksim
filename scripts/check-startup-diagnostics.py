#!/usr/bin/env python3
"""Exercise startup diagnostics at the launcher interface with the existing APK fixtures."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "testapks"


def check(out):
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

    stalled = diagnose("timeout", "startup-fixture/startup-fixture.apk", 124, "--anr-timeout", "0")
    assert any(e["module"] == "libstartupfixture.so" and e["detail"].startswith("DT_INIT_ARRAY[")
               and e["offset"] is not None for e in stalled["unfinished"]), stalled
    assert not any(e["stage"] == "first-frame" for e in stalled["events"]), stalled

    crashed = diagnose("crash", "gaps-fixture/gaps-fixture.apk", 134, "--feature", "gapsfixture.crash")
    assert crashed["crash"]["signal"] == "SIGSEGV", crashed
    calls = [e["detail"] for e in crashed["crash"]["thread_events"] if e["stage"] == "unsupported"]
    assert calls[-2:] == ["apksim_fixture_missing_one", "apksim_fixture_missing_two"], crashed
    assert any(e["stage"] == "elf-mapped" and e["module"] == "libgapsfixture.so"
               for e in crashed["crash"]["thread_events"]), crashed
    assert not crashed["unfinished"], crashed

    apk = "native-activity-fixture/fixture.apk"
    observed = diagnose("frame", apk, 0, "--exit-after-first-frame")
    stages = {e["stage"] for e in observed["events"]}
    assert {"activity-resumed", "first-frame", "native-surface-submitted"} <= stages, observed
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
