"""Compare forward and reverse scroll positions and reflow after image or font size changes."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from run import launch_environment


def capture(backend):
    with tempfile.TemporaryDirectory(prefix="qsnote-scroll-") as home:
        root = Path(home)
        env = launch_environment(root)
        env.update(QT_QPA_PLATFORM=args.platform, QT_STYLE_OVERRIDE="Fusion", QT_FONT_DPI="96", QT_SCALE_FACTOR="1")
        mode = "reading-position" if args.reflow else "reading-scroll"
        result = subprocess.run([args.build.resolve() / "src/qsnote_perf", mode, backend],
                                cwd=root, env=env, check=True, timeout=90, text=True, stdout=subprocess.PIPE)
        print(backend, "phase line y imageHeight" if args.reflow else "target y line reverse", flush=True)
        print(result.stdout, end="", flush=True)
        return [line.split() for line in result.stdout.splitlines()]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--reflow", action="store_true")
    args = parser.parse_args()
    web = capture("web")
    native = capture("native")
    assert len(web) == len(native) == (9 if args.reflow else 40)
    for a, b in zip(web, native):
        if args.reflow:
            assert a[:2] == b[:2] and abs(int(a[2]) - int(b[2])) <= 1 and a[3] == b[3], (a, b)
        else:
            assert a[0] == b[0] == a[2] == b[2] and a[3] == b[3], (a, b)
            assert abs(int(a[1]) - int(b[1])) <= 1, (a, b)
