"""Compare forward and reverse scroll positions on a 1,500-section article."""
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
        result = subprocess.run([args.build.resolve() / "src/qsnote_perf", "reading-scroll", backend],
                                cwd=root, env=env, check=True, timeout=90, text=True, stdout=subprocess.PIPE)
        print(backend, "target y line reverse", flush=True)
        print(result.stdout, end="", flush=True)
        return [list(map(int, line.split())) for line in result.stdout.splitlines()]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    args = parser.parse_args()
    web = capture("web")
    native = capture("native")
    assert len(web) == len(native) == 40
    for a, b in zip(web, native):
        assert a[0] == b[0] == a[2] == b[2] and a[3] == b[3], (a, b)
        assert abs(a[1] - b[1]) <= 1, (a, b)
