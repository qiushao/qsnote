"""Check heading jumps and nested folding against the WebEngine preview."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from PIL import Image

from reading import ink_bounds
from run import launch_environment


def capture(backend):
    with tempfile.TemporaryDirectory(prefix="qsnote-headings-") as home:
        root = Path(home)
        env = launch_environment(root)
        env.update(QT_QPA_PLATFORM=args.platform, QT_STYLE_OVERRIDE="Fusion", QT_FONT_DPI="96", QT_SCALE_FACTOR="1")
        result = subprocess.run([args.build.resolve() / "src/qsnote_perf", "reading-headings", backend],
                                cwd=root, env=env, check=True, timeout=60, text=True, stdout=subprocess.PIPE)
        for row in result.stdout.splitlines():
            phase, line, y = row.split()
            target = args.output / f"{backend}-{phase}.png"
            shutil.copyfile(root / f"{phase}.png", target)
            with Image.open(target) as image:
                bounds = ink_bounds(image.crop((0, 0, image.width - 8, 400)).convert("RGB"), 1)
                print(backend, row, bounds, flush=True)
                yield phase, line, int(y), bounds


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    web = list(capture("web"))
    native = list(capture("native"))
    assert len(web) == len(native) == 9
    for a, b in zip(web, native):
        assert a[:2] == b[:2] and abs(a[2] - b[2]) <= 1, (a, b)
        assert len(a[3]) == len(b[3]) > 0, (a, b)
        for expected, actual in zip(a[3], b[3]):
            assert max(abs(x - y) for x, y in zip(expected, actual)) <= 1, (a[0], expected, actual)
