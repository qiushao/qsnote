"""Verify supported Mermaid xychart diagrams and whole-article fallback."""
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
xycharts = {
    "docs": baseline["xychart"],
    "beta": fence(
        "xychart-beta\n"
        '    title "Sales Revenue"\n'
        "    x-axis [jan, feb, mar, apr]\n"
        '    y-axis "Revenue" 4000 --> 11000\n'
        "    bar [5000, 6000, 7500, 8200]\n"
        "    line [5500, 6500, 7000, 9000]"
    ),
    "horizontal": fence(
        "xychart horizontal\n"
        '    title "Team Score"\n'
        '    x-axis "Dept" ["Eng", "Ops", "QA"]\n'
        '    y-axis "Score" 0 --> 100\n'
        "    bar [80, 65, 90]\n"
        "    line [75, 70, 85]"
    ),
    "linear-x": fence(
        "xychart\n"
        '    title "Temperature"\n'
        '    x-axis "Hour" 0 --> 10\n'
        '    y-axis "Celsius" -10 --> 30\n'
        "    line [-5, 5, 18, 25, 15, 2]"
    ),
    "named-series": fence(
        "xychart\n"
        '    title "Quarterly"\n'
        '    x-axis ["Q1", "Q2", "Q3", "Q4"]\n'
        "    y-axis 0 --> 50\n"
        '    bar "Plan" [20, 30, 25, 40]\n'
        '    line "Actual" [18, 34, 28, 45]'
    ),
    "no-axes": fence(
        "xychart\n"
        "    bar [10, 20, 15, 30]"
    ),
    "multi-series": fence(
        "xychart\n"
        '    x-axis ["A", "B", "C"]\n'
        "    y-axis 0 --> 20\n"
        "    bar [12, 16, 10]\n"
        "    bar [6, 9, 5]\n"
        "    line [14, 18, 12]\n"
        "    line [4, 7, 15]"
    ),
    "multi": baseline["xychart"] + "\nText\n\n" + baseline["pie"],
}
fallback = {
    "init": fence("%%{init: {'xyChart': {'width': 500}}}%%\nxychart\n    bar [1, 2, 3]"),
    "frontmatter": fence("---\nconfig:\n  xyChart:\n    showDataLabel: true\n---\nxychart\n    bar [1, 2, 3]"),
    "mixed-state": baseline["xychart"] + "\n```mermaid\nstateDiagram-v2\n    [*] --> Active\n```\n",
    "empty": fence('xychart\n    title "Empty"'),
    "error": fence("xychart\n    bar [1, bad]"),
}


def check_xychart_pixels(first, second):
    def masks(path):
        image = Image.open(path).convert("RGBA")
        r, g, b, a = image.split()
        # Separate dark axes/labels, colored bars/lines, and opaque white background.
        ink = ImageChops.multiply(a, ImageChops.lighter(r, ImageChops.lighter(g, b)).point(lambda v: 255 if v < 120 else 0)).point(lambda v: 255 if v > 128 else 0)
        nonwhite = ImageChops.darker(r, ImageChops.darker(g, b)).point(lambda v: 255 if v < 245 else 0)
        plot = ImageChops.subtract(nonwhite, ink.filter(ImageFilter.MaxFilter(5)))
        return image, ink, plot
    im1, ink1, plot1 = masks(first)
    im2, ink2, plot2 = masks(second)
    for idx, (a, b) in enumerate(((ink1, ink2), (plot1, plot2))):
        if not a.getbbox() and not b.getbbox():
            continue
        for src, dst in ((a, b), (b, a)):
            diff = ImageChops.subtract(src, dst.filter(ImageFilter.MaxFilter(5)))
            assert src.getbbox() and not diff.getbbox(), (first.name, idx, diff.getbbox())
    # Verify interior bar fill colors match (ignoring antialiased edges and lines crossing bars).
    edge = ImageChops.lighter(ink1, ink2).filter(ImageFilter.MaxFilter(7))
    border = ImageChops.difference(plot1, plot2).filter(ImageFilter.MaxFilter(7))
    def flat_mask(im):
        g = im.convert("L")
        return ImageChops.subtract(g.filter(ImageFilter.MaxFilter(5)), g.filter(ImageFilter.MinFilter(5))).point(lambda v: 255 if v < 4 else 0)
    interior = ImageChops.darker(ImageChops.subtract(ImageChops.darker(plot1, plot2), ImageChops.lighter(edge, border)),
                                 ImageChops.darker(flat_mask(im1), flat_mask(im2)))
    if interior.getbbox():
        rgb_diff = ImageChops.difference(im1.convert("RGB"), im2.convert("RGB")).convert("L").point(lambda v: 255 if v > 12 else 0)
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
            invalid = name in ("empty", "error")
            assert item["ok"] == (not invalid or mode != "strict"), (name, mode, body[:120])
            diagrams = []
            if invalid:
                assert any(tok in body for tok in ("No Plot", "Error", "error", "图表渲染失败", "Cannot read")), (name, mode, body[:160])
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
    for group, cases in [("xycharts", xycharts)] + [(key, {key: value}) for key, value in fallback.items()]:
        web, native = (root / group / b for b in ("web", "native"))
        reference = capture(web, cases, True)
        actual = capture(native, cases, False)
        for key, (page, sizes) in reference.items():
            assert page and actual[key] == (group in fallback, sizes), (key, sizes, actual[key])
            if group not in fallback:
                for i in range(len(sizes)):
                    filename = f"{key[0]}-{key[1]}-{i}.png"
                    if key[0] == "multi" and i == 1:
                        from mermaid_pie_export import check_pie_pixels
                        check_pie_pixels(web / filename, native / filename)
                    else:
                        check_xychart_pixels(web / filename, native / filename)
