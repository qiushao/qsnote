"""Exercise Markmap reading with real mouse input and context menus."""
import argparse
import math
from pathlib import Path
import subprocess

from PIL import Image, ImageChops
from run import launch_environment


def run(folder, backend):
    folder.mkdir(parents=True)
    env = launch_environment(folder)
    env["QT_QPA_PLATFORM"] = args.platform
    binary = args.build.resolve() / "src/qsnote_perf"
    with (folder / "stdout.txt").open("w") as out, (folder / "stderr.log").open("w") as err:
        subprocess.run([binary, "reading-markmap", backend] + ([args.variant] if args.variant else []), cwd=folder, env=env,
                       stdout=out, stderr=err, check=True, timeout=90)
    text = (folder / "stdout.txt").read_text()
    print(backend, text, flush=True)
    return {row.split()[0]: list(map(float, row.split()[1:])) for row in text.splitlines()}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--only", choices=("web", "native"))
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--mindmap", dest="variant", action="store_const", const="mindmap")
    variants.add_argument("--rich", dest="variant", action="store_const", const="rich")
    variants.add_argument("--cards-theme", dest="variant", action="store_const", const="cards")
    args = parser.parse_args()
    root = args.output.resolve()
    results = {b: run(root / b, b) for b in ([args.only] if args.only else ["web", "native"])}

    def branches(folder, name, rect):
        im = Image.open(folder / f"{name}.png").convert("RGB")
        scale = im.width / (480 if name in ("multi", "wheel", "narrow") else 700)
        x, y, w, h = rect
        box = tuple(round(value * scale) for value in (x, y, x + w, y + h))
        r, g, b = im.crop(box).split()
        high = ImageChops.lighter(r, ImageChops.lighter(g, b))
        low = ImageChops.darker(r, ImageChops.darker(g, b))
        mask = ImageChops.subtract(high, low).point(lambda c: 255 if c > 70 else 0)
        # Chromium LCD text edges are also chromatic. Keep continuous horizontal
        # strokes so a colored fringe on one glyph cannot stand in for a branch.
        for step in (1, 2, 4):
            mask = ImageChops.darker(mask, ImageChops.offset(mask, step, 0))
        return tuple(value / scale for value in mask.getbbox())

    for backend, rows in results.items():
        folder = root / backend
        copied = Image.open(folder / "copied.png").convert("RGBA")
        saved = Image.open(folder / "saved.png").convert("RGBA")
        expected = (2 * math.ceil(results.get("web", rows)["drag-folded"][2]), 640)
        assert copied.size == saved.size == expected, (backend, copied.size, saved.size, expected)
        assert copied.getbbox() and copied.tobytes() == saved.tobytes()
        assert all(abs(row[3] - 320) <= 1 for row in rows.values())
        geometry = {name: branches(folder, name, rect) for name, rect in rows.items()}
        print(backend, "branches", geometry, "PNG", saved.getbbox())
        assert geometry["folded"][2] < geometry["initial"][2] - 150
        assert geometry["drag-folded"][2] < geometry["dragged"][2] - 150
        assert geometry["initial"] == geometry["expanded"]
        for a, b, delta in zip(geometry["initial"], geometry["dragged"], (12, 36, 12, 36)):
            assert abs(b - a - delta) <= 1, (backend, a, b, delta)

    if not args.only:
        for name, web in results["web"].items():
            native = results["native"][name]
            for a, b in zip(web, native):
                assert abs(a - b) <= 1, (name, web, native)
            w = branches(root / "web", name, web)
            n = branches(root / "native", name, native)
            assert all(abs(a - b) <= 1 for a, b in zip(w, n)), (name, w, n)
        web = Image.open(root / "web/saved.png")
        native = Image.open(root / "native/saved.png")
        assert all(abs(a - b) <= 2 for a, b in zip(web.getbbox(), native.getbbox()))
