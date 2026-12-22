"""Compare the current rendering paths with offline Qt candidates."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile

from run import launch


def probe(output):
    output.mkdir(parents=True)
    fixtures = Path(__file__).resolve().parent / "risk"
    with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
        root = Path(home)
        (root / "public").mkdir()
        shutil.copyfile(fixtures / "index.html", root / "public/index.html")
        shutil.copyfile(fixtures / "chapter.xhtml", root / "chapter.xhtml")
        for md in fixtures.glob("*.md"):
            shutil.copyfile(md, root / md.name)
        rows = "".join(f"| Row{i:03} | 中英文 Markdown |\n" for i in range(1, 81))
        (root / "table.md").write_text("| Index | 内容 |\n| --- | --- |\n" + rows, encoding="utf-8")
        with zipfile.ZipFile(root / "css.epub", "w") as book:
            book.writestr("mimetype", "application/epub+zip")
            book.writestr("META-INF/container.xml", '<container><rootfiles><rootfile full-path="book.opf"/></rootfiles></container>')
            book.writestr("book.opf", '<package><manifest><item id="c" href="chapter.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="c"/></spine></package>')
            book.write(root / "chapter.xhtml", "chapter.xhtml")
        print(launch(Path("build-perf/src/qsnote_perf").resolve(), root, "risk"), end="")
        for pdf in root.glob("*.pdf"):
            subprocess.run(["pdftotext", "-layout", pdf, pdf.with_suffix(".txt")], check=True)
        for path in root.iterdir():
            if path.is_file():
                shutil.copyfile(path, output / path.name)
        shutil.copyfile(root / "public/index.html", output / "index.html")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    probe(parser.parse_args().output)
