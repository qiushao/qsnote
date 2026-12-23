"""Capture outline, alert and step cards in isolated editors."""
import argparse
import os
from pathlib import Path
import shutil
import tempfile

from run import launch


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--web", action="store_true")
    args = parser.parse_args()
    output = args.output
    os.environ.update(QT_SCALE_FACTOR="1", QT_FONT_DPI="96", QT_STYLE_OVERRIDE="Fusion")
    for theme in ("light", "dark"):
        target = output / theme
        target.mkdir(parents=True)
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            root = Path(home)
            try:
                print(theme, launch(Path("build-perf/src/qsnote_perf").resolve(), root, "article-cards", theme, "web" if args.web else "native"), end="")
            finally:
                for path in root.glob("*.png"):
                    shutil.copyfile(path, target / path.name)
    if not args.web:
        from PIL import Image, ImageChops
        for theme in ("light", "dark"):
            target = output / theme

            def card(name):
                return Image.open(target / (name + ".png")).convert("RGBA")

            for i, name in enumerate(("alert0", "steps0", "toc0")):
                assert card(name).tobytes() == card(f"session{i}").tobytes()
            change = ImageChops.difference(card("toc0").getchannel("A"), card("changed0").getchannel("A")).getbbox()
            assert change and change[1] >= 80 and change[3] <= 136, change
            key = (224, 108, 117, 255) if theme == "dark" else (185, 58, 28, 255)
            assert card("steps0").getpixel((4, 24)) == key
            assert card("tight0").getpixel((4, 24)) != key
            print(theme, "title edit", change, "key border", key)
