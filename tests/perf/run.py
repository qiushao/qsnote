"""Run the Linux editor benchmark in a fresh, private profile for each case."""
import argparse
from collections import defaultdict
import math
import json
from datetime import date, timedelta
import platform
from statistics import median
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

MARKDOWN = b"## heading\n\nthis is **bold** text.\n\n"
TEXT = b"a string of sample text with enough words to display a test and foo bar abcdefghijklmnopqrstu0123456\n"
CASES = {
    "md300": (".md", MARKDOWN, 300),
    "md3000": (".md", MARKDOWN, 3000),
    "md10000": (".md", MARKDOWN, 10000),
    "cpp": (".cpp", b"int foo(int x) { return x + 1; }\n", 5000),
    "cpp20000": (".cpp", b"int foo(int x) { return x + 1; }\n", 20000),
    "txt": (".txt", TEXT, 100000),
    "big": (".txt", TEXT, 1000000),
    "bigbook": (".txt", TEXT, 1000000),
    "gb": (".txt", TEXT, 10000000),
}
PREVIEW_CASES = {"card-cache": ("card-cache",), "inplace": ("inplace",), "preview": ("preview",), "preview-native": ("preview-native",), "cycles": ("cycles",), "tabs-empty": ("tabs", "empty", "0")}
for backend in ("native", "web"):
    PREVIEW_CASES[f"reading-tasks-{backend}"] = ("reading-tasks", backend)
    PREVIEW_CASES[f"reading-actions-{backend}"] = ("reading-actions", backend)
    PREVIEW_CASES[f"reading-modes-{backend}"] = ("reading-modes", backend)
    PREVIEW_CASES[f"reading-graphics-{backend}"] = ("reading-graphics", backend)
    PREVIEW_CASES[f"reading-find-{backend}"] = ("reading-find", backend)
for kind in ("plain", "cpp", "math"):
    for count in ("1", "3", "8"):
        PREVIEW_CASES[f"tabs-{kind}-{count}"] = ("tabs", kind, count)


def launch_environment(root):
    env = dict(os.environ, HOME=str(root), XDG_CONFIG_HOME=str(root / "config"),
               XDG_CACHE_HOME=str(root / "cache"), XDG_DATA_HOME=str(root / "data"),
               QT_QPA_PLATFORM="offscreen", QTWEBENGINE_CHROMIUM_FLAGS="--disable-gpu")
    env["QSNOTE_LAUNCH_NS"] = str(time.monotonic_ns())
    return env


def launch(binary, root, *paths):
    result = subprocess.run([binary, *paths], cwd=root, env=launch_environment(root), check=True, timeout=120,
                            stdout=subprocess.PIPE, text=True)
    return result.stdout


def measure(binary, root, *paths):
    for row in launch(binary, root, *paths).splitlines():
        operation, ms, kib = row.split()
        yield operation, float(ms), int(kib)


def check_export_cache(root, format_name):
    group = "sites" if format_name == "site" else "notebooks"
    log, = root.rglob(f"{group}-*.log")
    cold, warm, edit, asset, failure = log.read_text().split("Renderer started:")[1:]
    ids = [f"source/_posts/Notes/Article {i}.md" if format_name == "site" else str(i) for i in range(100)]
    first = ids[0]
    if format_name == "site":
        ids.extend(f"source/{page}/index.md" for page in ("about", "categories", "links", "tags"))
    completed = [line.split("Article completed: ")[1] for line in cold.splitlines() if "Article completed: " in line]
    assert sorted(completed) == sorted(ids) and cold.count("Cache miss;") == len(ids)
    print(format_name, "cold", len(ids), "misses,", cold.count("Rendering native article"), "native", file=sys.stderr)
    for phase, text, changed in (("warm", warm, set()), ("edit", edit, {first}), ("asset", asset, set())):
        hits = [line.split("Cache hit: ")[1] for line in text.splitlines() if "Cache hit: " in line]
        assert sorted(hits) == sorted(set(ids) - changed) and text.count("Cache miss;") == len(changed), phase
        print(format_name, phase, len(hits), "hits, rerendered", sorted(changed), file=sys.stderr)
    assert f"Article completed: {first}\n" in edit and f"Article failed: {first} error=" in failure


def samples(binary, name):
    if name == "sources":
        sources = {
            "c": "int sample(void) { return 0; }",
            "cpp": "int sample() { return 0; }",
            "java": "class sample { void method() {} }",
            "py": "def sample():\n    return 0",
            "js": "function sample() { return 0; }",
            "ts": "function sample(): number { return 0; }",
            "tsx": "function sample() { return <div/>; }",
            "sh": "sample() { echo hi; }",
        }
        for suffix, body in sources.items():
            with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
                path = Path(home) / ("sample." + suffix)
                comment = "#" if suffix in ("py", "sh") else "//"
                path.write_text(f"{comment} 中文 🔍\n{body}\n", encoding="utf-8")
                yield from measure(binary, path.parent, path, "sources")
        return
    if name == "replay":
        fixtures = [
            ("random.md", b"# test\n\ntext\n", None),
            ("mixed.txt", b"one\r\ntwo\nthree\rfour", b"lead\r\none\r\ntwo\nthree\rfour"),
            ("unicode.txt", b"\xff\xfe" + "中文🔎\r\n".encode("utf-16le"),
             b"\xff\xfe" + "lead\r\n中文🔎\r\n".encode("utf-16le")),
        ]
        for filename, data, expected in fixtures:
            with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
                path = Path(home) / filename
                path.write_bytes(data)
                yield from measure(binary, path.parent, path, "replay")
                if expected is not None and path.read_bytes() != expected:
                    raise RuntimeError(f"Incorrect saved bytes in {filename}")
        return
    if name == "readers":
        from readers import create_books
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            create_books(Path(home))
            for mode in ("epub-reader", "chm", "pdf"):
                yield from measure(binary, Path(home), mode)
        return
    if name == "todo":
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            root = Path(home) / "todo"
            (root / "默认").mkdir(parents=True)
            notes = []
            for i in range(10000):
                title = f"task {i}"
                path = f"默认/{title}.md"
                (root / path).write_bytes(b"description")
                created = date(2022, 1, 1) + timedelta(days=i % 300)
                due = date(2022, 1, 1) + timedelta(days=i % 400)
                notes.append(dict(id=str(i), title=title, path=path,
                                  metadata=dict(priority=i % 3, created=f"{created}T12:30:00",
                                                due=due.isoformat() if i % 5 else "")))
            (root / "_index.json").write_text(json.dumps(dict(id="todo", name="todo", type="todo", notes=notes)))
            yield from measure(binary, Path(home), "todo")
        return
    if name in ("export", "chm-export"):
        formats = ("chm-export",) if name == "chm-export" else ("site", "html", "epub")
        for format_name in formats:
            with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
                yield from measure(binary, Path(home), format_name)
                check_export_cache(Path(home), format_name)
        return
    if name in ("find", "windowed"):
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            yield from measure(binary, Path(home), name)
        return
    if name in ("session", "directory", "search"):
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            root = Path(home)
            for d in range(100):
                folder = root / "book" / f"d{d}"
                folder.mkdir(parents=True)
                for i in range(40):
                    (folder / f"n{i}.md").write_bytes(b"# abc\nhello world\n")
            launch(binary, root, "prepare")
            if name == "search":
                yield from measure(binary, root, "cancel")
            for _ in range(3 if name == "session" else 1):
                yield from measure(binary, root, name)
        return
    if name == "startup":
        for _ in range(7):
            with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
                for phase in ("fresh", "reused"):
                    for op, ms, kib in measure(binary, Path(home)):
                        yield op + "-" + phase, ms, kib
        return

    suffix, block, count = CASES["big" if name in ("layout", "prototype") else name]
    with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
        root = Path(home)
        if name == "bigbook":
            (root / "book").mkdir()
        path = (root / "book" if name == "bigbook" else root) / (name + suffix)
        with path.open("wb") as stream:
            for start in range(0, count, 10000):
                stream.write(block * min(count - start, 10000))
        if name == "bigbook":
            launch(binary, root, "prepareBig")
        if name == "prototype":
            for mode in ("prototype-full", "prototype-paged"):
                yield from measure(binary, root, path, mode)
        elif name == "layout":
            yield from measure(binary, root, path, "layout")
        else:
            yield from measure(binary, root, path)


def report(binary, name):
    groups = defaultdict(list)
    for operation, ms, kib in samples(binary, name):
        groups[operation].append((ms, kib))
    if not groups:
        raise RuntimeError("No samples")
    for operation, values in groups.items():
        times = sorted(ms for ms, _ in values)
        peak = max(kib for _, kib in values) / 1024
        p95 = times[math.ceil(len(times) * .95) - 1]
        print(f"{name},{operation},{len(times)},{median(times):.3f},{p95:.3f},{times[-1]:.3f},{peak:.1f}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("cases", nargs="*", help="startup, session, directory, find, search, export, chm-export, todo, readers, layout, prototype, windowed, replay, sources, " + ", ".join([*PREVIEW_CASES, *CASES]))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    revision = subprocess.check_output(["git", "describe", "--always", "--dirty"], cwd=root, text=True).strip()
    print(f"# {revision} {platform.platform()} {platform.machine()} offscreen GPU=off OS-cache=uncontrolled")
    if len(args.cases) == 1 and args.cases[0] in PREVIEW_CASES:
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            print(launch(args.build.resolve() / "src/qsnote_perf", Path(home), *PREVIEW_CASES[args.cases[0]]), end="")
        raise SystemExit
    print("case,operation,n,median_ms,p95_ms,max_ms,peak_rss_MiB")
    for case in args.cases or ["startup", *(case for case in CASES if case != "gb")]:
        if case not in ("startup", "session", "directory", "find", "search", "export", "chm-export", "todo", "readers", "layout", "prototype", "windowed", "replay", "sources") and case not in CASES:
            parser.error(f"unknown case {case}")
        report(args.build.resolve() / "src/qsnote_perf", case)
