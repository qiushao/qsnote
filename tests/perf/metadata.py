"""Capture the raw metadata card and both click states in isolated editors."""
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
    for scale in ("1", "2"):
        os.environ.update(QT_SCALE_FACTOR=scale, QT_FONT_DPI="96", QT_STYLE_OVERRIDE="Fusion")
        target = output / scale
        target.mkdir(parents=True)
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            root = Path(home)
            print(scale, launch(Path("build-perf/src/qsnote_perf").resolve(), root, "metadata"), end="")
            for path in root.glob("*.png"):
                shutil.copyfile(path, target / path.name)
