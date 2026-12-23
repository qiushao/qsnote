"""Check the actual workspace backend, reading and split views with isolated profiles."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from PIL import Image

from reading import ink_bounds
from run import launch_environment


def capture(backend):
    with tempfile.TemporaryDirectory(prefix="qsnote-workspace-") as home:
        root = Path(home)
        (root / "note").mkdir()
        shutil.copyfile(Path(__file__).parent / "risk/reading-article.md", root / "note/source.md")
        env = launch_environment(root)
        env.update(QT_QPA_PLATFORM=args.platform, QT_STYLE_OVERRIDE="Fusion", QT_FONT_DPI="96", QT_SCALE_FACTOR="1")
        subprocess.run([args.build.resolve() / "src/qsnote_perf", "reading-workspace", backend],
                       cwd=root, env=env, check=True, timeout=60)
        for mode in ("previewMode", "splitMode"):
            target = args.output / f"{backend}-{mode}.png"
            shutil.copyfile(root / f"{mode}.png", target)
            with Image.open(target) as image:
                # Ignore the scrollbar and the partially visible code panel below the table.
                bounds = ink_bounds(image.crop((0, 0, image.width - 8, 525)).convert("RGB"), 1)
                print(target.name, image.size, bounds, flush=True)
                assert len(bounds) == (9 if mode == "previewMode" else 10)
                left, top, right, _ = bounds[-3]
                assert image.getpixel((int(left + 1), int(top + 1)))[:3] == (38, 135, 84)
                yield image.size, bounds


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    web = list(capture("web"))
    native = list(capture("native"))
    for (size, expected), (actual, bounds) in zip(web, native):
        assert size == actual
        for a, b in zip(expected, bounds):
            assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (a, b)
