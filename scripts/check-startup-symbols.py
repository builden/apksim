#!/usr/bin/env python3
"""Check the startup report symbolization interface without a local LLVM install."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
BUILD_ID = "1234567890abcdef"
OTHER_ID = "1122334455667788"


def main():
    with tempfile.TemporaryDirectory(prefix="apksim-symbols-") as directory:
        root = Path(directory)
        report = root / "startup.json"
        frame = {"module": "lib/arm64-v8a/libfixture.so", "build_id": BUILD_ID, "offset": "0x100",
                 "symbols": [{"function": "old_location"}]}
        unknown = dict(frame, build_id=None, offset="0x200")
        contents = json.dumps({"schema_version": 1, "unfinished": [frame], "last_completed": None,
                               "crash": {"pc": "0x0", "apk_frames": [dict(frame), unknown]},
                               "samples": [{"apk_threads": [{"tid": 42, "apk_frames": [dict(frame)]}]}]})
        report.write_text(contents)
        good = root / "symbols matching.debug"
        good.write_text(BUILD_ID)
        wrong = root / "symbols stale.debug"
        wrong.write_text(OTHER_ID)
        observed = root / "symbolizer-called"
        readelf = root / "llvm-readelf"
        readelf.write_text("#!/usr/bin/env python3\n"
                           "from pathlib import Path\n"
                           "import sys\n"
                           'print("  Build ID:", Path(sys.argv[-1]).read_text())\n')
        symbolizer = root / "llvm-symbolizer"
        symbolizer.write_text("#!/usr/bin/env python3\n"
                              "import json, sys\n"
                              "from pathlib import Path\n"
                              f"assert Path(sys.argv[1].split('=',1)[1]).read_text() == {BUILD_ID!r}\n"
                              "assert '--no-debuginfod' in sys.argv\n"
                              f"Path({str(observed)!r}).write_text('called')\n"
                              "print(json.dumps([dict(Address=address, Symbol=[dict("
                              "FunctionName='fixture_start', FileName='fixture.c', Line=18, Column=5)]) "
                              "for address in sys.argv[4:]]))\n")
        readelf.chmod(0o700)
        symbolizer.chmod(0o700)
        env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ.get("PATH", ""))

        def enrich(*files):
            command = [sys.executable, str(ROOT / "symbolize-startup.py"), str(report)]
            for file in files:
                command.extend(["--symbol", str(file)])
            result = subprocess.run(command, capture_output=True, text=True, env=env, timeout=10)
            assert result.returncode == 0, result.stderr
            assert report.read_text() == contents, "the source report was changed"
            return json.loads(result.stdout)

        absent = enrich()
        stale = enrich(wrong)
        for result in (absent, stale):
            assert result["symbolization"]["missing_build_ids"] == [BUILD_ID], result
            assert "symbols" not in result["unfinished"][0], result
        assert not observed.exists()

        found = enrich(wrong, good)
        annotated = found["unfinished"][0]["symbols"]
        assert annotated == [{"function": "fixture_start", "file": "fixture.c", "line": 18, "column": 5}], found
        assert found["crash"]["pc"] == "0x0", found
        assert found["crash"]["apk_frames"][0]["symbols"] == annotated, found
        assert "symbols" not in found["crash"]["apk_frames"][1], found
        assert found["samples"][0]["apk_threads"][0]["apk_frames"][0]["symbols"] == annotated, found
        assert found["symbolization"]["missing_build_ids"] == [], found
        assert found["symbolization"]["unidentified_frames"] == 1, found
        print("startup symbolization accepts matching identities and preserves unresolved frames")


if __name__ == "__main__":
    main()
