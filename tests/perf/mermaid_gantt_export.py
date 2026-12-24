"""Verify supported Mermaid gantt charts and whole-article fallback."""
import argparse
import base64
from datetime import date, timedelta
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image, ImageChops, ImageFilter

from mermaid_baseline import samples
from mermaid_flow_export import fence
from run import launch


baseline = samples()
gantts = {
    "docs": baseline["gantt"],
    "sections": fence(
        "gantt\n"
        "    title Release Roadmap\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section Plan\n"
        "    Spec :p1, 2026-12-01, 2026-12-03\n"
        "    Review :2d\n"
        "    section Build\n"
        "    Backend :b1, 2026-12-03, 4d\n"
        "    Frontend :2026-12-05, 3d\n"
        "    section Verify\n"
        "    Integration :after b1, 2d\n"
        "    section Ship\n"
        "    Deploy :after b1, 1d"
    ),
    "statuses": fence(
        "gantt\n"
        "    title Task States\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section Alpha\n"
        "    Done task :done, t1, 2026-12-01, 2d\n"
        "    Active task :active, t2, after t1, 2d\n"
        "    Crit task :crit, t3, after t2, 2d\n"
        "    Active crit :crit, active, t4, after t3, 2d\n"
        "    Done crit :crit, done, t5, 2026-12-01, 1d\n"
        "    Launch :milestone, m1, 2026-12-09, 0d"
    ),
    "outside": fence(
        "gantt\n"
        "    title Short Bars\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section Work\n"
        "    Very Long Task Name Right :a, 2026-12-01, 1d\n"
        "    Main span :b, 2026-12-01, 20d\n"
        "    Very Long Task Name Left :c, 2026-12-20, 1d"
    ),
    "axis": fence(
        "gantt\n"
        "    dateFormat YYYY-MM-DD\n"
        "    axisFormat %m/%d\n"
        "    todayMarker off\n"
        "    Alpha :a, 2026-12-01, 1w\n"
        "    Beta :b, after a, 3d"
    ),
    "today": fence(
        "gantt\n"
        "    title Current Sprint\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section Now\n"
        f"    Window :a, {(date.today() - timedelta(days=4)).isoformat()}, 10d"
    ),
    "long": fence(
        "gantt\n"
        "    title Quarter Plan\n"
        "    dateFormat YYYY-MM-DD\n"
        "    section Q1\n"
        "    Phase 1 :a, 2026-01-01, 45d\n"
        "    Phase 2 :b, after a, 45d"
    ),
    "multi": baseline["gantt"] + "\nText\n\n" + baseline["classDiagram"],
}
fallback = {
    "excludes": fence("gantt\n    dateFormat YYYY-MM-DD\n    excludes weekends\n    Task A :a, 2026-12-01, 5d"),
    "inclusive-end": fence("gantt\n    dateFormat YYYY-MM-DD\n    inclusiveEndDates\n    Task A :a, 2026-12-01, 2026-12-04"),
    "tick-interval": fence("gantt\n    dateFormat YYYY-MM-DD\n    tickInterval 1day\n    Task A :a, 2026-12-01, 3d"),
    "time-format": fence("gantt\n    dateFormat HH:mm\n    axisFormat %H:%M\n    Task A :a, 09:00, 2h"),
    "today-style": fence("gantt\n    dateFormat YYYY-MM-DD\n    todayMarker stroke-width:5px,stroke:#0f0\n    Task A :a, 2026-12-01, 3d"),
    "vert": fence("gantt\n    dateFormat YYYY-MM-DD\n    Task A :a, 2026-12-01, 3d\n    Mark :vert, v1, 2026-12-02, 0d"),
    "mixed-state": baseline["gantt"] + "\n```mermaid\nstateDiagram-v2\n    [*] --> Active\n```\n",
    "error": fence("gantt\n    dateFormat YYYY-MM-DD\n    Bad :a, not-a-date, 2d"),
}


def check_gantt_pixels(first, second):
    def masks(path):
        image = Image.open(path).convert("RGBA")
        r, g, b, a = image.split()
        purple = ImageChops.multiply(a, ImageChops.subtract(b, g).point(lambda v: 255 if v > 50 else 0)).point(lambda v: 255 if v > 128 else 0)
        red = ImageChops.multiply(a, ImageChops.subtract(r, g).point(lambda v: 255 if v > 80 else 0)).point(lambda v: 255 if v > 128 else 0)
        ink = ImageChops.multiply(a, b.point(lambda v: 255 if v < 155 else 0)).point(lambda v: 255 if v > 128 else 0)
        white = ImageChops.multiply(a, ImageChops.darker(r, ImageChops.darker(g, b)).point(lambda v: 255 if v > 195 else 0)).point(lambda v: 255 if v > 200 else 0)
        return purple, red, ink, white
    for idx, (a, b) in enumerate(zip(masks(first), masks(second))):
        if not a.getbbox() and not b.getbbox():
            continue
        for src, dst in ((a, b), (b, a)):
            diff = ImageChops.subtract(src, dst.filter(ImageFilter.MaxFilter(5)))
            assert src.getbbox() and not diff.getbbox(), (first.name, idx, diff.getbbox())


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
            invalid = name == "error"
            assert item["ok"] == (not invalid or mode != "strict"), (name, mode, body[:120])
            diagrams = []
            if invalid:
                assert "Invalid date" in body or "Error" in body or "error" in body
                if mode == "loose":
                    article = ElementTree.fromstring(body)
                    assert "not-a-date" in article.findtext(".//{*}code")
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
    for group, cases in [("gantts", gantts)] + [(key, {key: value}) for key, value in fallback.items()]:
        web, native = (root / group / b for b in ("web", "native"))
        reference = capture(web, cases, True)
        actual = capture(native, cases, False)
        for key, (page, sizes) in reference.items():
            assert page and actual[key] == (group in fallback, sizes), (key, sizes, actual[key])
            if group not in fallback:
                for i in range(len(sizes)):
                    filename = f"{key[0]}-{key[1]}-{i}.png"
                    check_gantt_pixels(web / filename, native / filename)
