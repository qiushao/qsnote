"""Compare the bundled Markmap snapshot with native article export."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image, ImageChops, ImageFilter

from mermaid_baseline import samples
from run import launch


def fence(source):
    return f"```markmap\n{source}\n```\n"


PROJECT = """# 项目计划

## 需求
- 用户调研
  - 访谈
  - 问卷

## 开发
- 编码
- 测试"""
BASIC = "# Root\n- Branch"
TOOLBAR = samples()["mindmap"]
TUTORIAL = "```mermaid\nmindmap\n    root((使用教程))\n        入门\n            第一篇笔记\n        进阶\n            图表\n            导出\n```\n"
SAMPLES = {
    "toolbar": TOOLBAR,
    "same": fence("# 项目计划\n- 需求\n  - 用户调研\n  - 功能列表\n- 开发\n  - 编码\n  - 测试"),
    "tutorial": TUTORIAL,
    "shapes": "```mermaid\nmindmap\n  root((使用教程))\n    a[入门]\n      b(第一篇笔记)\n    c{{进阶}}\n      d)图表(\n      e))导出((\n```\n",
    "help": fence("# 使用教程\n- 入门\n  - 第一篇笔记\n- 进阶\n  - 图表\n  - 导出"),
    "explicit-classic": fence("---\nmarkmap:\n  theme: classic\n---\n" + PROJECT),
    "options": fence("---\nmarkmap:\n  theme: cards\n---\n" + PROJECT),
    "cards-single": fence("---\nmarkmap:\n  theme: cards\n---\n# Root"),
    "cards-chain": fence("---\nmarkmap:\n  theme: cards\n---\n" + BASIC),
    "cards-list": fence("---\nmarkmap:\n  theme: cards\n---\n- 苹果\n- 香蕉\n  - 黄"),
    "cards-mixed": fence("---\nmarkmap:\n  theme: cards\n---\n# Root\n- A\n- B") + "\n" + fence(BASIC),
    "rich": fence(BASIC) + "\n" + fence("# **Root**\n- [link](https://example.org)"),
    "cards-rich": fence("---\nmarkmap:\n  theme: cards\n---\n# **Root**\n- [link](https://example.org)"),
    "bold": fence("# **Root**\n- **Branch**\n- *Italic*"),
    "rich-project": fence(PROJECT.replace("需求", "**需求**").replace("访谈", "*访谈*").replace("测试", "**测试**")),
    "rich-duplicate": fence("# Root\n- Same\n- *Same*\n- **Same**"),
    "basic": fence(BASIC),
    "project": fence(PROJECT),
    "single": fence("# 计划"),
    "siblings": fence("# Root\n- A\n  - One\n  - Two\n- B\n- C\n  - One\n  - Two"),
    "uneven": fence("# Work plan\n## Design\n- UI\n  - Home\n  - Tools\n- Docs\n## Release notes\n- Linux\n- Windows\n- macOS"),
    "duplicate": fence("# A\n- B\n- B\n- B"),
    "list": fence("- 苹果\n- 香蕉\n  - 黄"),
    "multi": fence(PROJECT) + "\nText\n\n" + fence(BASIC) + "\n" + fence(PROJECT),
}
FALLBACK = {
    "decorated": "```mermaid\nmindmap\n    root((C++))\n        ::icon(fa fa-book)\n        api[API 2.0]\n        :::important\n        step[\"**Next**\"]\n```\n",
    "styled": fence("# C++\n- API 2.0\n- **Next**"),
    "mixed-map": "$x$\n\n" + TOOLBAR,
    "math": "$x$\n\n" + fence(BASIC),
    "inline": fence("# Root\n- Text **with** formatting"),
    "relative": fence("# Root\n- [link](../chapter.md)"),
    "extra-options": fence("---\nmarkmap:\n  theme: cards\n  color: [red]\n---\n" + PROJECT),
    "empty": fence(""),
}


def capture(binary, folder, web):
    folder.mkdir(parents=True)
    data = {}
    for group, cases in [("plain", SAMPLES)] + [(k, {k: v}) for k, v in FALLBACK.items()]:
        root = folder / group
        root.mkdir()
        for name, source in cases.items():
            (root / f"{name}.md").write_text(source)
        results = json.loads(launch(binary, root, "article-filter-web" if web else "article-filter"))
        assert len(results) == len(cases)
        data.update(results)
    (folder / "output.json").write_text(json.dumps(data, ensure_ascii=False, indent=2))
    records = {}
    for filename, modes in sorted(data.items()):
        name = filename[:-3]
        for mode in ("strict", "loose"):
            item = modes[mode]
            assert item["ok"], (name, mode, item["output"][:200])
            diagrams = ElementTree.fromstring(item["output"]).findall(".//{*}div[@class='diagram']")
            assert len(diagrams) == (3 if name == "multi" else 2 if name in ("rich", "cards-mixed") else 1), name
            sizes = []
            for index, diagram in enumerate(diagrams):
                img, = diagram
                width, height = int(img.get("width")), int(img.get("height"))
                assert img.get("style") == f"width: {width}px;" and img.get("alt") == "图表 图表"
                png = base64.b64decode(img.get("src").split(",")[1])
                assert Image.open(BytesIO(png)).size == (width * 2, height * 2)
                sizes.append((diagram.get("id"), width, height))
                (folder / f"{name}-{mode}-{index}.png").write_bytes(png)
            print(folder.name, name, mode, "page", item["page"], sizes, flush=True)
            records[name, mode] = (item["page"], sizes)
    return records


def masks(path):
    r, g, b = Image.open(path).convert("RGB").split()
    light = ImageChops.lighter(ImageChops.lighter(r, g), b)
    dark = ImageChops.darker(ImageChops.darker(r, g), b)
    chroma = ImageChops.subtract(light, dark)
    text = ImageChops.multiply(light.point(lambda c: 255 if c < 180 else 0),
                               chroma.point(lambda c: 255 if c == 0 else 0))
    return text, chroma.point(lambda c: 255 if c > 40 else 0)


def compare_images(web, native):
    assert Image.open(web).convert("RGB").getpixel((0, 0)) == Image.open(native).convert("RGB").getpixel((0, 0))
    # Allow one logical pixel of glyph hinting / antialiasing at 2x.
    for kind, a, b in zip(("labels", "branches"), masks(web), masks(native)):
        for src, dst in ((a, b), (b, a)):
            missing = ImageChops.subtract(src, dst.filter(ImageFilter.MaxFilter(5)))
            assert src.getbbox() and not missing.getbbox(), (web.name, kind, missing.getbbox())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    binary = args.build.resolve() / "src/qsnote_perf"
    root = args.output.resolve()
    web = capture(binary, root / "web", True)
    native = capture(binary, root / "native", False)
    for backend in ("web", "native"):
        for name, equivalent in (("explicit-classic", "project"), ("toolbar", "same"), ("tutorial", "help"), ("shapes", "help"), ("mixed-map", "same"), ("decorated", "styled")):
            for mode in ("strict", "loose"):
                folder = root / backend
                expected = root / ("web" if name == "mixed-map" else backend)
                a = Image.open(folder / f"{name}-{mode}-0.png").convert("RGBA")
                b = Image.open(expected / f"{equivalent}-{mode}-0.png").convert("RGBA")
                assert a.size == b.size and a.tobytes() == b.tobytes(), (backend, name, mode)
    for key, (page, sizes) in web.items():
        assert page and native[key] == (key[0] in FALLBACK, sizes), (key, sizes, native[key])
        if key[0] in SAMPLES:
            for i in range(len(sizes)):
                png = f"{key[0]}-{key[1]}-{i}.png"
                compare_images(root / "web" / png, root / "native" / png)
                if key[0] in ("rich", "cards-rich") and i == len(sizes) - 1:
                    for backend in ("web", "native"):
                        assert (0, 151, 230) in Image.open(root / backend / png).convert("RGB").getdata(), png
