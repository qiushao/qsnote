"""Capture the current renderer in a new directory, keeping previous runs intact."""
import argparse
import os
from pathlib import Path
import shutil
import tempfile

from run import launch


def capture(build, output):
    os.environ.update(QT_SCALE_FACTOR="1", QT_FONT_DPI="96", QT_STYLE_OVERRIDE="Fusion")
    output.mkdir(parents=True)
    fixtures = Path(__file__).resolve().parent / "fixtures"
    cases = {p.stem: p.read_text(encoding="utf-8") for p in sorted(fixtures.glob("*.md"))}
    section = "## 第 {} 节\n\n正文 **中文 🌱** 和 $x^2$。\n\n- 项目\n  - 嵌套\n\n"
    cases["long"] = "# 混合长文\n\n" + "".join(section.format(i) for i in range(1, 81)) + cases["diagrams"]
    for name, source in cases.items():
        dest = output / name
        dest.mkdir()
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            root = Path(home)
            (root / "source.md").write_text(source, encoding="utf-8")
            if name == "cards":
                shutil.copyfile(fixtures.parents[2] / "src/resources/icons/qsnote.png", root / "icon.png")
            if name == "book":
                (root / "child.md").write_text("# Target\n\n章节内容。\n", encoding="utf-8")
            print(launch(build / "src/qsnote_perf", root, "snapshots", name), end="", flush=True)
            for path in root.iterdir():
                if path.suffix in (".md", ".png", ".html", ".txt", ".json"):
                    shutil.copyfile(path, dest / path.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    capture(args.build.resolve(), args.output)
