"""Capture raw code cards and their views and exercise keyboard editing."""
import argparse
import os
from pathlib import Path
import shutil
import tempfile

from run import launch


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    output = parser.parse_args().output
    os.environ.update(QT_SCALE_FACTOR="1", QT_FONT_DPI="96", QT_STYLE_OVERRIDE="Fusion")
    for theme in ("light", "dark"):
        target = output / theme
        target.mkdir(parents=True)
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            root = Path(home)
            try:
                print(theme, launch(Path("build-perf/src/qsnote_perf").resolve(), root, "code-cards", theme), end="")
            finally:
                for path in root.glob("*.png"):
                    shutil.copyfile(path, target / path.name)
