#!/usr/bin/env python3
"""Symbolize an existing startup report using local ELF files with matching GNU Build IDs."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
import subprocess
import sys

BUILD_ID = re.compile(r"(?:[0-9a-f]{2}){1,64}", re.IGNORECASE)
BUILD_ID_NOTE = re.compile(r"^\s*Build ID:\s*([0-9a-f]+)\s*$", re.IGNORECASE | re.MULTILINE)
OFFSET = re.compile(r"0x[0-9a-f]{1,16}", re.IGNORECASE)


def llvm_output(tool, *args):
    result = subprocess.run([tool, *args], capture_output=True, text=True, errors="replace", timeout=15)
    if result.returncode:
        reason = result.stderr.strip().splitlines()
        raise ValueError(reason[-1] if reason else f"{tool} exited {result.returncode}")
    return result.stdout


def report_frames(report):
    if report.get("last_completed"):
        yield report["last_completed"]
    yield from report.get("unfinished", ())
    if report.get("crash"):
        yield from report["crash"].get("apk_frames", ())
    for sample in report.get("samples", ()):
        for thread in sample.get("apk_threads", ()):
            yield from thread.get("apk_frames", ())


def load_symbol_files(paths):
    files = {}
    for path in paths:
        path = path.resolve(strict=True)
        if not path.is_file():
            raise ValueError(f"{path}: expected an ELF symbol file")
        ids = set(BUILD_ID_NOTE.findall(llvm_output("llvm-readelf", "--notes", str(path)).lower()))
        if len(ids) != 1 or not BUILD_ID.fullmatch(next(iter(ids))):
            raise ValueError(f"{path}: expected a GNU Build ID")
        files.setdefault(ids.pop(), path)
    return files


def symbolize_file(path, offsets):
    # The loader places each PT_LOAD at module base + p_vaddr, so these offsets are ELF virtual addresses.
    result = llvm_output("llvm-symbolizer", f"--obj={path}", "--no-debuginfod", "--output-style=JSON",
                         *map(hex, sorted(offsets)))
    entries = json.loads(result)
    if not isinstance(entries, list):
        raise ValueError(f"{path}: expected an LLVM symbolizer result array")
    locations = {}
    for entry in entries:
        if "Error" in entry:
            raise ValueError(f"{path}: {entry['Error']['Message']}")
        offset = int(entry["Address"], 16)
        if offset not in offsets:
            continue
        symbols = []
        for symbol in entry.get("Symbol", ()):
            function = symbol.get("FunctionName")
            file = symbol.get("FileName")
            if function == "??":
                function = None
            if file == "??":
                file = None
            if not function and not file:
                continue
            symbols.append({"function": function or None, "file": file or None,
                            "line": symbol.get("Line") or None, "column": symbol.get("Column") or None})
        if symbols:
            locations[offset] = symbols
    return locations


def symbolize(report, symbol_files):
    frames = defaultdict(lambda: defaultdict(list))
    unidentified = 0
    for frame in report_frames(report):
        frame.pop("symbols", None)
        offset = frame.get("offset") or ""
        if not frame.get("module") or not OFFSET.fullmatch(offset):
            continue
        build_id = frame.get("build_id") or ""
        if not BUILD_ID.fullmatch(build_id):
            unidentified += 1
            continue
        frames[build_id.lower()][int(offset, 16)].append(frame)
    matched = sorted(frames.keys() & symbol_files.keys())
    resolved = 0
    for build_id in matched:
        offsets = frames[build_id]
        for offset, symbols in symbolize_file(symbol_files[build_id], offsets).items():
            resolved += 1
            for frame in offsets[offset]:
                frame["symbols"] = symbols
    report["symbolization"] = {
        "matched_build_ids": matched,
        "missing_build_ids": sorted(frames.keys() - symbol_files.keys()),
        "unidentified_frames": unidentified,
        "resolved_locations": resolved,
    }
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path, help="existing startup.json")
    parser.add_argument("--symbol", type=Path, action="append", default=[],
                        help="unstripped ELF or separate debug file (repeatable)")
    args = parser.parse_args()
    try:
        report = json.loads(args.report.read_text(encoding="utf-8"))
        if not isinstance(report, dict) or report.get("schema_version") != 1:
            raise ValueError("expected a schema version 1 startup diagnostic report")
        print(json.dumps(symbolize(report, load_symbol_files(args.symbol)), indent=2))
    except (OSError, ValueError, TypeError, KeyError, AttributeError, subprocess.TimeoutExpired) as error:
        parser.exit(2, f"symbolize-startup: {error}\n")


if __name__ == "__main__":
    main()
