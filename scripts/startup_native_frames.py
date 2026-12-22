"""Map native diagnostics to APK library offsets using the loader's address ranges."""
from collections import Counter, defaultdict
from pathlib import PurePosixPath
import re

THREAD = re.compile(r"^\s*(\d+) Thread_(\d+)\b")
NODE = re.compile(r"^\s*\+([ !:|+]*)(\d+)\s+")
ADDRESS = re.compile(r"\[0x([0-9a-fA-F]+)\]\s*$")
CRASH_FRAME = re.compile(r"^C\s+0x([0-9a-fA-F]+)(?:\s|$)")


def module_ranges(text, events, pid):
    ids = defaultdict(list)
    for event in events:
        if event["pid"] == pid and event["stage"] == "elf-mapped":
            ids[event["module"]].append(event["build_id"])
    ranges = []
    for line in text.splitlines():
        try:
            base, size, path = line.split(maxsplit=2)
            base, size = int(base, 16), int(size, 16)
        except ValueError:
            continue
        if base > 0 and size > 0 and path.startswith("lib/"):
            ranges.append((base, base + size, path, PurePosixPath(path).name))
    named = Counter(name for _, _, _, name in ranges)
    # If a basename belongs to several loaders, only attach an ID when they all agree.
    return [(start, end, path, ids[name][0] if len(ids[name]) == named[name]
             and len(set(ids[name])) == 1 else None) for start, end, path, name in ranges]


def frame_at(address, modules):
    matches = [(start, path, build_id) for start, end, path, build_id in modules if start <= address < end]
    if len(matches) != 1:
        return None
    start, path, build_id = matches[0]
    return path, address - start, build_id


def describe(frame):
    path, offset, build_id = frame
    return {"module": path, "build_id": build_id, "offset": hex(offset)}


def crash_apk_frames(lines, modules):
    frames = []
    in_stack = False
    for line in lines:
        if line.startswith("Native frames:"):
            in_stack = True
        elif in_stack:
            if not line or line.startswith("Java frames:"):
                break
            address = CRASH_FRAME.match(line)
            frame = frame_at(int(address[1], 16), modules) if address else None
            if frame:
                frames.append(describe(frame))
                if len(frames) == 16:
                    break
    return frames


def sample_apk_frames(text, pid, modules):
    header, marker, graph = text.partition("Call graph:\n")
    process = re.search(r"^Process:\s+.*\[(\d+)\]\s*$", header, re.MULTILINE)
    if not marker or not process or int(process[1]) != pid or not modules:
        return []
    threads = []
    stack = []
    innermost = Counter()
    leaves = Counter()
    thread_id = thread_count = 0

    def finish_node():
        _, count, frame, apk_frame = stack.pop()
        if count > 0 and apk_frame:
            innermost[apk_frame] += count
            if frame:
                leaves[frame] += count

    def finish_thread():
        while stack:
            finish_node()
        if innermost:
            threads.append({
                "tid": thread_id, "sample_count": thread_count,
                "apk_frames": [dict(describe(frame), stack_samples=count, leaf_samples=leaves[frame])
                               for frame, count in innermost.most_common()],
            })
        innermost.clear()
        leaves.clear()

    for line in graph.splitlines():
        if line.startswith(("Total number in stack", "Sort by top of stack", "Binary Images")):
            break
        thread = THREAD.match(line)
        if thread:
            finish_thread()
            thread_count, thread_id = int(thread[1]), int(thread[2])
            continue
        node = NODE.match(line)
        if not node or not thread_id:
            continue
        depth, count = len(node[1]), int(node[2])
        while stack and stack[-1][0] >= depth:
            finish_node()
        address = ADDRESS.search(line)
        frame = frame_at(int(address[1], 16), modules) if address else None
        if stack:
            stack[-1][1] -= count
        stack.append([depth, count, frame, frame or (stack[-1][3] if stack else None)])
    finish_thread()
    return threads
