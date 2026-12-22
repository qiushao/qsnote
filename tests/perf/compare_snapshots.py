"""Compare isolated captures against the committed A04 views and A05 layout data."""
import argparse
from html.parser import HTMLParser
from itertools import zip_longest
import json
from pathlib import Path
import re

from PIL import Image, ImageChops

RESULTS = Path(__file__).resolve().parent / "results"
VIEWS = RESULTS / "A04-8dd84b5-linux"
LAYOUT = RESULTS / "A05-94894c3-linux"


class Markup(HTMLParser):
    def __init__(self, text):
        super().__init__()
        self.nodes = []
        self.feed(text)
        self.close()

    def handle_starttag(self, tag, attrs):
        self.nodes.append((tag, sorted(attrs)))

    def handle_endtag(self, tag):
        self.nodes.append(("/" + tag,))

    def handle_data(self, text):
        self.nodes.append(("text", text))

    def handle_comment(self, text):
        self.nodes.append(("comment", text))

    def handle_decl(self, decl):
        self.nodes.append(("declaration", decl))


def content(path):
    text = path.read_text(encoding="utf-8")
    if path.name == "export-error.txt":
        return re.sub(r"(?m)^渲染日志：.*\.log$", "渲染日志：<log>", text).splitlines()
    if path.suffix == ".html":
        if path.name == "reading.html":
            text = re.sub(r'href="file://[^"]*/qsnote-perf-[\w-]+/', 'href="file:///', text)
        return Markup(text).nodes
    if path.suffix == ".json":
        return [(key, value) for key, field in sorted(json.loads(text).items())
                for value in (field if key in ("blocks", "images") else [field])]
    return text.splitlines(keepends=True)


def difference(expected, actual, diff):
    if not actual.is_file():
        return "missing"
    if expected.suffix == ".png":
        with Image.open(expected) as a, Image.open(actual) as b:
            if a.size != b.size:
                return f"size {a.size} -> {b.size}"
            delta = ImageChops.difference(a.convert("RGBA"), b.convert("RGBA"))
            bounds = delta.getbbox(alpha_only=False)
            if bounds:
                diff.parent.mkdir(parents=True, exist_ok=True)
                rgb = delta.convert("RGB")
                rgb.paste("white", mask=delta.getchannel("A"))
                rgb.save(diff)
                return f"pixels {bounds}, see {diff}"
        return None
    for index, (a, b) in enumerate(zip_longest(content(expected), content(actual))):
        if a != b:
            return f"item {index}: {str(a)[:200]} -> {str(b)[:200]}"
    return None


def compare(capture, diff):
    errors = []
    checked = 0
    for case in ("book", "cards", "diagrams", "error", "long", "outline"):
        folder = VIEWS / case
        expected = list(folder.iterdir())
        for mode in ("reading", "edit", "livePreview", "export"):
            if case != "error" or mode != "export":
                expected.append(LAYOUT / case / f"{mode}.json")
        for path in sorted(expected, key=lambda p: (p.suffix == ".png", p.name)):
            name = Path(folder.name) / path.name
            reason = difference(path, capture / name, diff / name)
            if reason:
                errors.append(f"{name}: {reason}")
            checked += 1
        if folder.name == "error" and (capture / "error/export.html").exists():
            errors.append("error/export.html: strict export unexpectedly succeeded")
    for error in errors:
        print(error)
    print(f"{checked} comparisons, {len(errors)} differences")
    return bool(errors)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--diff", type=Path)
    args = parser.parse_args()
    raise SystemExit(compare(args.capture, args.diff or args.capture / "diff"))
