"""Verify supported Mermaid pie charts and whole-article fallback."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image, ImageChops, ImageFilter

from mermaid_baseline import samples
from mermaid_flow_export import fence
from run import launch


baseline = samples()
pies = {
    "docs": baseline["pie"],
    "showdata": fence(
        "pie showData\n"
        "    title Key elements\n"
        '    "Calcium" : 42.96\n'
        '    "Potassium" : 50.05\n'
        '    "Magnesium" : 10.01\n'
        '    "Iron" : 5'
    ),
    "notitle": fence('pie\n    "Alpha" : 75\n    "Beta" : 25'),
    "single": fence('pie title All\n    "Only" : 100'),
    "tiny": fence('pie title Tiny\n    "Big" : 995\n    "Micro" : 3\n    "Zero" : 0'),
    "duplicate": fence('pie title Dup\n    "A" : 3\n    "B" : 7\n    "A" : 99'),
    "twelve": fence(
        "pie title Twelve\n"
        + "\n".join(f'    "S{i}" : 1' for i in range(1, 13))
    ),
    "longtitle": fence('pie title A Very Long Pie Chart Title Exceeding Default Width By Quite A Bit\n    "A" : 1\n    "B" : 1'),
    "multi": baseline["pie"] + "\nText\n\n" + baseline["gantt"],
}
fallback = {
    "init": fence("%%{init: {'pie': {'textPosition': 0.5}}}%%\npie\n    \"A\" : 1\n    \"B\" : 1"),
    "frontmatter": fence("---\nconfig:\n  pie:\n    textPosition: 0.5\n---\npie\n    \"A\" : 1\n    \"B\" : 1"),
    "mixed-state": baseline["pie"] + "\n```mermaid\nstateDiagram-v2\n    [*] --> Active\n```\n",
    "negative": fence('pie\n    "Bad" : -5\n    "Good" : 10'),
    "error": fence("pie\n    not valid syntax"),
}


def check_pie_pixels(first, second):
    def masks(path):
        image = Image.open(path).convert("RGBA")
        r, g, b, a = image.split()
        # Separate black/dark outlines and labels from filled slice/legend areas.
        ink = ImageChops.multiply(a, ImageChops.lighter(r, ImageChops.lighter(g, b)).point(lambda v: 255 if v < 120 else 0)).point(lambda v: 255 if v > 128 else 0)
        fill = ImageChops.multiply(a, ImageChops.lighter(r, ImageChops.lighter(g, b)).point(lambda v: 255 if v >= 120 else 0)).point(lambda v: 255 if v > 128 else 0)
        return image, ink, fill
    im1, ink1, fill1 = masks(first)
    im2, ink2, fill2 = masks(second)
    for idx, (a, b) in enumerate(((ink1, ink2), (fill1, fill2))):
        for src, dst in ((a, b), (b, a)):
            diff = ImageChops.subtract(src, dst.filter(ImageFilter.MaxFilter(5)))
            assert src.getbbox() and not diff.getbbox(), (first.name, idx, diff.getbbox())
    # Verify interior slice and legend fill colors match (ignoring 2px border/text edges).
    edge = ImageChops.lighter(ink1, ink2).filter(ImageFilter.MaxFilter(7))
    interior = ImageChops.subtract(ImageChops.darker(fill1, fill2), edge)
    rgb_diff = ImageChops.difference(im1.convert("RGB"), im2.convert("RGB")).convert("L").point(lambda v: 255 if v > 8 else 0)
    color_mismatch = ImageChops.darker(interior, rgb_diff)
    assert not color_mismatch.getbbox(), (first.name, "color", color_mismatch.getbbox())


def capture(folder, cases, force):
    folder.mkdir(parents=True)
    for name, content in cases.items():
        (folder / f"{name}.md").write_text(content)
    result = json.loads(launch(binary, folder, "article-filter-web" if force else "article-filter"))
    (folder / "data.json").write_text(json.dumps(result, ensure_ascii=False))
    records = {}
    for name in cases:
        for mode in ("strict", "loose"):
            item = result[name + ".md"][mode]
            body = item["output"]
            invalid = name in ("negative", "error")
            assert item["ok"] == (not invalid or mode != "strict"), (name, mode, body[:120])
            diagrams = []
            if invalid:
                assert "Negative" in body or "Error" in body or "error" in body
                if mode == "loose":
                    article = ElementTree.fromstring(body)
                    assert article.findtext(".//{*}p[@class='render-error']")
            else:
                for index, div in enumerate(ElementTree.fromstring(body).findall(".//{*}div[@class='diagram']")):
                    image, = div
                    w, h = (int(image.get(k)) for k in ("width", "height"))
                    assert image.get("alt") == "Mermaid 图表" and image.get("style") == f"width: {w}px;"
                    png = base64.b64decode(image.get("src").split(",")[1])
                    assert Image.open(BytesIO(png)).size == (2 * w, 2 * h)
                    diagrams.append((div.get("id"), w, h))
                    (folder / f"{name}-{mode}-{index}.png").write_bytes(png)
                assert len(diagrams) == {"multi": 2, "mixed-state": 2}.get(name, 1)
            print(folder.name, name, mode, item["page"], diagrams, flush=True)
            records[name, mode] = (item["page"], diagrams)
    return records


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    binary = args.build.resolve() / "src/qsnote_perf"
    root = args.output.resolve()
    for group, cases in [("pies", pies)] + [(key, {key: value}) for key, value in fallback.items()]:
        web, native = (root / group / b for b in ("web", "native"))
        reference = capture(web, cases, True)
        actual = capture(native, cases, False)
        for key, (page, sizes) in reference.items():
            assert page and actual[key] == (group in fallback, sizes), (key, sizes, actual[key])
            if group not in fallback:
                for i in range(len(sizes)):
                    filename = f"{key[0]}-{key[1]}-{i}.png"
                    if key[0] == "multi" and i == 1:
                        from mermaid_gantt_export import check_gantt_pixels
                        check_gantt_pixels(web / filename, native / filename)
                    else:
                        check_pie_pixels(web / filename, native / filename)
