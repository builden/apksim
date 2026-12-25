#!/usr/bin/env python3
"""Check --prepare-startup against a fresh APK and an update with a changed DEX."""
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "testapks" / "manifest-fixture"
APP = FIXTURE / "manifest-fixture.apk"
TEST = FIXTURE / "manifest-fixture-test.apk"
PKG = "dev.apksim.manifestfixture"
ORIGINAL = b"manifest fixture"
UPDATED = b"startup fixture!"
NATIVE_PAYLOAD = bytes(range(256)) * 1025 + b"tail"


def launch(state, *args, expected=0):
    env = dict(os.environ, APKSIM_HOME=str(state), APKSIM_STANDBY="0", APKSIM_APK_AOT_AUTO="0",
               APKSIM_DEVICE_PROFILE="", APKSIM_NO_DEFAULTS="1", APKSIM_NO_CORE="1")
    offline = ["--no-network"] if sys.platform == "darwin" else []
    result = subprocess.run([os.environ.get("APKSIM_LAUNCHER", ROOT / "apksim"), *offline, *args],
                            env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
    assert result.returncode == expected, result.stdout
    return result.stdout


def ready(state, apk, *options):
    output = launch(state, "--prepare-startup", *options, apk)
    assert list((state / "cache").glob("*/lib/.extracted")), output
    assert "missing from their pack ahead" not in output, output
    assert "framework-ready" not in output and "first-frame" not in output, output
    assert not (state / "cache" / "data" / PKG).exists(), output
    return output


def pack_files(state):
    return sorted((state / "cache" / "classes").rglob("*.pack"))


def check_partial_fill(state, apk, label, *options):
    old_packs = {pack: pack.read_bytes() for pack in pack_files(state)}
    assert "startup classes ready" in ready(state, apk, *options)
    packs = {pack: pack.read_bytes() for pack in pack_files(state)}
    created = packs.keys() - old_packs.keys()
    assert created and any(label in packs[pack] for pack in created)
    assert all(packs[pack] == data for pack, data in old_packs.items())
    assert all(struct.unpack_from(">I", packs[pack], 12)[0] == 0 for pack in created)
    assert "startup classes ready" in ready(state, apk, *options)
    assert {pack: pack.read_bytes() for pack in pack_files(state)} == packs
    assert "first-frame" in launch(state, "--headless", "--exit-after-first-frame", apk)
    return created


def write_update(path):
    # Change the fixture's on-screen text while keeping its package and startup class names.
    assert len(ORIGINAL) == len(UPDATED)
    with zipfile.ZipFile(APP) as base, zipfile.ZipFile(path, "w") as update:
        for entry in base.infolist():
            data = base.read(entry)
            if entry.filename == "classes.dex":
                assert data.count(ORIGINAL) == 1
                dex = bytearray(data.replace(ORIGINAL, UPDATED))
                dex[12:32] = hashlib.sha1(dex[32:]).digest()
                struct.pack_into("<I", dex, 8, zlib.adler32(dex[12:]))
                data = bytes(dex)
            update.writestr(entry, data)
        for abi in ("arm64-v8a", "x86_64"):
            update.writestr(f"lib/{abi}/nested/ignored.so", b"ignored")
            update.writestr(f"lib/{abi}/libprepare-stored.so", NATIVE_PAYLOAD, zipfile.ZIP_STORED)
            update.writestr(f"lib/{abi}/libprepare-deflated.so", NATIVE_PAYLOAD, zipfile.ZIP_DEFLATED)


def check(out):
    profile = out / "recorded startup-prof.txt"
    main = f"L{PKG.replace('.', '/')}/Main;"
    profile.write_text(f"# recorded classes\nHSP{main}\nP{main}\n"
                       f"S{main}->onCreate()V\nH{main}->getTitle()Ljava/lang/String;\nX{main}\n[{main}\n"
                       "Lother/package/Unrelated;\n")
    profiled = out / "profiled"
    output = ready(profiled, APP, "--prepare-profile", os.path.relpath(profile))
    assert "1 of 1 startup classes ready" in output, output
    assert "profile matched 2 of 3 class rules" in output, output
    assert "prepare-enter" not in output and "prepare-classes-flushed" not in output, output
    assert any(ORIGINAL in pack.read_bytes() for pack in pack_files(profiled))
    assert not list((profiled / "cache" / "classes").rglob("*.classes"))
    assert "--prepare-profile requires --prepare-startup" in launch(
        out / "wrong-mode", "--prepare-profile", profile, APP, expected=2)
    unrelated = out / "unrelated.txt"
    unrelated.write_text("Lother/package/Unrelated;\n")
    assert "no class rules in the profile match this APK" in launch(
        out / "wrong-profile", "--prepare-startup", "--prepare-profile", unrelated, APP, expected=1)

    blocked = out / "blocked"
    (blocked / "cache").mkdir(parents=True)
    (blocked / "cache/classes").touch()
    for state, options, reason in ((blocked, [], "could not save"),
                                   (out / "disabled", ["--jvm", "-Dapksim.classCache=false"], "class cache is off")):
        output = launch(state, "--prepare-startup", "--prepare-profile", profile, *options, APP, expected=1)
        assert reason in output and "startup classes ready" not in output, output

    offline = out / "offline"
    output = ready(offline, APP, "--jvm", "-Dapksim.prepare=false", "--jvm", "-Dapksim.prepareStartup=false",
                   "--exit-after-first-frame")
    assert "no compatible startup class hints" in output, output
    dex, = (offline / "cache").glob("*/dex")
    dex.rename(offline / "saved-dex")
    dex.touch()
    output = launch(offline, "--prepare-startup", APP, expected=1)
    assert "could not save the DEX cache" in output and "APK cache ready" not in output, output

    fresh = out / "fresh"
    assert "no compatible startup class hints" in ready(fresh, APP)
    assert not pack_files(fresh)

    output = launch(fresh, "--headless", "--exit-after-first-frame", APP)
    assert "first-frame" in output, output
    hints, = (fresh / "cache" / "classes").rglob(f"{PKG}.classes")
    assert f"{PKG.replace('.', '/')}/Main" in hints.read_text().splitlines()

    explicit = out / "profile-plus-hints"
    existing = explicit / hints.relative_to(fresh)
    existing.parent.mkdir(parents=True)
    old_hint = f"{PKG.replace('.', '/')}/LowLauncher\n"
    existing.write_text(old_hint)
    output = ready(explicit, APP, "--prepare-profile", profile, "--jvm", "-Dapksim.prepareThreads=2",
                   "--jvm", "-Dapksim.timing=verbose")
    assert "2 of 2 startup classes ready" in output, output
    stages = ["prepare-enter", "prepare-cache-start", "apkcache", "appinfo", "appclasses", "apk-indexed",
              "prepare-native", "prepare-translated", "prepare-dex-flushed", "prepare-classes-flushed"]
    actual = re.findall(r"^\[apksim\][ \t]+([a-z-]+)[ \t]+\d+ ms[ \t]+cpu[ \t]+\d+ ms", output, re.M)
    assert [name for name in actual if name in stages] == stages, output
    assert existing.read_text() == old_hint

    same = out / "same"
    version_two = out / "update.apk"
    write_update(version_two)
    # The original profile is also usable with changed bytecode while its old pack is still present.
    check_partial_fill(profiled, version_two, UPDATED, "--prepare-profile", profile)
    changed = out / "changed"
    incompatible = out / "incompatible"
    for state in (same, changed, incompatible):
        target = state / hints.relative_to(fresh)
        target.parent.mkdir(parents=True)
        shutil.copy2(hints, target)
    (incompatible / hints.relative_to(fresh)).write_text("a/different/Start\na/different/Other\n")
    assert "no compatible startup class hints" in ready(incompatible, APP)
    assert not pack_files(incompatible)

    check_partial_fill(same, APP, ORIGINAL)
    for old in (same / "cache" / "classes").rglob("*"):
        if old.suffix in (".pack", ".index"):
            shutil.copy2(old, changed / old.relative_to(same))
    updated = check_partial_fill(changed, version_two, UPDATED)
    libraries, = (changed / "cache").glob("update.apk-*/lib")
    assert not (libraries / "nested").exists() and not (libraries / "ignored.so").exists()
    for name in ("libprepare-stored.so", "libprepare-deflated.so"):
        assert (libraries / name).read_bytes() == NATIVE_PAYLOAD

    cold = out / "native-ahead"
    launch_options = ("--headless", "--exit-after-first-frame", "--jvm", "-Dapksim.timing=verbose")
    output = launch(cold, *launch_options, version_two)
    assert "native-extract-ahead" in output, output
    assert output.index("native-extract-ahead") < output.index("native-lib-dir-done") < output.index("first-frame"), output
    libraries, = (cold / "cache").glob("update.apk-*/lib")
    assert (libraries / "libprepare-deflated.so").read_bytes() == NATIVE_PAYLOAD
    output = launch(cold, *launch_options, version_two)
    assert "native-extract-ahead" not in output and "first-frame" in output, output

    output = launch(changed, "--prepare", "--jvm", "-Dapksim.prepareStartup=true",
                    "--jvm", "-Dapksim.prepareThreads=0", version_two)
    assert re.search(r"[1-9]\d* classes of .* DEX files translated", output), output
    assert all(struct.unpack_from(">I", pack.read_bytes(), 12)[0] == 1 for pack in updated)
    assert "--prepare-startup cannot be used with --instrument" in launch(
        out / "both", "--prepare-startup", "--instrument", TEST, APP, expected=2)
    assert "cannot be used" in launch(out / "worker", "--prepare-startup", "--test-worker", APP, expected=2)
    assert "choose one of --prepare and --prepare-startup" in launch(
        out / "two-modes", "--prepare-startup", "--prepare", APP, expected=2)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="apksim-prepare-startup-") as temp:
        check(Path(temp))
    print("startup preparation: profile rules, cache reuse, changed DEX, native extraction, and full fill passed")
