"""Run the Linux editor benchmark in a fresh, private profile for each case."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

MARKDOWN = b"## heading\n\nthis is **bold** text.\n\n"
TEXT = b"a string of sample text with enough words to display a test and foo bar abcdefghijklmnopqrstu0123456\n"
CASES = {
    "md300": (".md", MARKDOWN, 300),
    "md3000": (".md", MARKDOWN, 3000),
    "md10000": (".md", MARKDOWN, 10000),
    "cpp": (".cpp", b"int foo(int x) { return x + 1; }\n", 5000),
    "txt": (".txt", TEXT, 100000),
    "big": (".txt", TEXT, 1000000),
}


def run(binary, name):
    suffix, block, count = CASES[name]
    with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
        root = Path(home)
        path = root / (name + suffix)
        with path.open("wb") as stream:
            for start in range(0, count, 10000):
                stream.write(block * min(count - start, 10000))
        env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=str(root / "config"),
                   XDG_CACHE_HOME=str(root / "cache"), XDG_DATA_HOME=str(root / "data"),
                   QT_QPA_PLATFORM="offscreen", QTWEBENGINE_CHROMIUM_FLAGS="--disable-gpu")
        print(name, path.stat().st_size, "bytes", flush=True)
        subprocess.run([binary, path], cwd=root, env=env, check=True, timeout=120)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("cases", nargs="*", help=", ".join(CASES))
    args = parser.parse_args()
    for case in args.cases or CASES:
        if case not in CASES:
            parser.error(f"unknown case {case}")
        run(args.build.resolve() / "src/qsnote_perf", case)
