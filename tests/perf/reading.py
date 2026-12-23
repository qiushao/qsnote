"""Compare selectable paragraphs at split and reading widths in separate processes."""
import argparse
from itertools import groupby
import json
import os
from pathlib import Path
import shutil
import tempfile

from PIL import Image, ImageChops

from run import launch


def ink_bounds(image, scale):
    # Exclude the surface and the subtle inline-code background.
    surface = Image.new("RGB", image.size, image.getpixel((0, 0)))
    mask = ImageChops.difference(image, surface).convert("L").point(lambda x: 255 if x > 28 else 0)
    bounds = []
    y = 0
    for painted, rows in groupby(mask.getprojection()[1]):
        end = y + len(list(rows))
        if painted:
            left, _, right, _ = mask.crop((0, y, image.width, end)).getbbox()
            bounds.append([v / scale for v in (left, y, right, end)])
        y = end
    return bounds


def capture(binary, output, backend, theme, width, scale):
    os.environ.update(QT_SCALE_FACTOR=str(scale), QT_FONT_DPI="96", QT_STYLE_OVERRIDE="Fusion")
    with tempfile.TemporaryDirectory(prefix="qsnote-reading-") as home:
        root = Path(home)
        shutil.copyfile(Path(__file__).parent / "risk/mixed.md", root / "source.md")
        result = json.loads(launch(binary, root, "reading", backend, theme, str(width)))
        target = output / f"{theme}-{width}-{scale}-{backend}.png"
        shutil.copyfile(root / "reading.png", target)
        with Image.open(target) as image:
            assert image.size == (width * scale, 200 * scale)
            rgb = image.convert("RGB")
            result["surface"] = rgb.getpixel((0, 0))
            result["ink"] = ink_bounds(rgb, scale)
            colors = {color for count, color in rgb.getcolors(rgb.width * rgb.height) if count > 100}
            assert ((40, 44, 52) if theme == "dark" else (252, 250, 242)) in colors
        return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    for theme in ("light", "dark", "warm"):
        for width in (460, 900):
            for scale in (1, 2):
                web, native = [capture(binary, args.output, name, theme, width, scale) for name in ("web", "native")]
                print(json.dumps([theme, width, scale, web, native], ensure_ascii=False), flush=True)
                assert web["selected"] and web["selected"] == web["clipboard"] == native["selected"] == native["clipboard"]
                assert web["lines"] == native["lines"] and not native["missing"]
                assert web["surface"] == native["surface"]
                assert len(web["ink"]) == len(native["ink"]) == len(web["lines"])
                for a, b in zip(web["ink"], native["ink"]):
                    assert max(abs(x - y) for x, y in zip(a, b)) <= 1, (a, b)
