"""Capture the bundled Mermaid renderer in isolation before porting each diagram type."""
import argparse
import base64
from collections import Counter
from io import BytesIO
import json
from pathlib import Path
import re
import subprocess
from xml.etree import ElementTree

from PIL import Image
from run import launch, launch_environment

HERE = Path(__file__).resolve().parent
DOCS = HERE.parents[1] / "docs/user/reference/diagrams-and-plotting.md"


def samples():
    cases = {}
    for src in re.findall(r"^```mermaid\n[\s\S]*?^```$", DOCS.read_text(), re.M):
        cases[src.splitlines()[1].split()[0]] = src + "\n"
    cases.update({
        "mindmap": "```mermaid\nmindmap\n    root((项目计划))\n        需求\n            用户调研\n            功能列表\n        开发\n            编码\n            测试\n```\n",
        "labels": (HERE / "risk/labels.md").read_text(),
        "alias": "```mermaid\ngraph LR\nA-->B\n```\n",
        "basic": "```mermaid\nflowchart LR\n A[Start] --> B[End]\n```\n",
        "error": (HERE / "fixtures/error.md").read_text(),
    })
    return cases


EXPECTED = {
    "flowchart": ({"node": 3, "flowchart-link": 3}, ["编写文档", "示例通过？", "发布", "是", "否"]),
    "alias": ({"node": 2, "flowchart-link": 1}, ["A", "B"]),
    "basic": ({"node": 2, "flowchart-link": 1}, ["Start", "End"]),
    "labels": ({"node": 2, "flowchart-link": 1, "text-outer-tspan": 6}, ["Bold", "and", "Italic", "Strong", "Em"]),
    "sequenceDiagram": ({"actor-line": 2, "messageLine0": 1, "messageLine1": 1}, ["用户", "QSNote", "修改正文", "实时更新预览"]),
    "classDiagram": ({"node": 2, "relation": 1}, ["Notebook", "Note", "+save()", "+String title", "1", "many"]),
    "gantt": ({"task": 2}, ["迭代计划", "核心功能", "文档整理"]),
    "pie": ({"slice": 3, "legend": 3}, ["60%", "30%", "10%", "研发", "文档", "发布"]),
    "mindmap": ({"mindmap-node": 7, "edge": 6}, ["项目计划", "需求", "用户调研", "功能列表", "开发", "编码", "测试"]),
    "xychart": ({"bar-plot-0": 1, "line-plot-1": 1}, ["第一周", "第二周", "第三周", "篇数"]),
}


def verify_svg(name, reading, diagram):
    classes, texts = EXPECTED[name]
    doc = ElementTree.parse(reading / f"{name}.html")
    counts = Counter(token for el in doc.iter() for token in el.get("class", "").split())
    for key, number in classes.items():
        assert counts[key] == number, (name, key, counts[key])
    labels = {entry["text"].strip(): entry for entry in diagram["labels"]}
    assert set(texts) <= labels.keys(), (name, labels.keys())
    if name == "labels":
        assert all(labels[word]["weight"] == "700" for word in ("Bold", "Strong"))
        assert all(labels[word]["style"] == "italic" for word in ("Italic", "Em"))
        assert labels["Bold"]["rect"][1] < labels["and"]["rect"][1]
        assert labels["Strong"]["rect"][1] < labels["Em"]["rect"][1]
    if name == "xychart":
        assert len(doc.find(".//*[@class='bar-plot-0']")) == 3
        assert len(doc.find(".//*[@class='line-plot-1']")) == 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    args = parser.parse_args()
    binary = args.build.resolve() / "src/qsnote_perf"
    root = args.output.resolve()
    sources = samples()
    assert sources.keys() == EXPECTED.keys() | {"error"}
    for group in ("reading", "export"):
        folder = root / group
        folder.mkdir(parents=True)
        for name, source in sources.items():
            (folder / f"{name}.md").write_text(source)
    reading = root / "reading"
    env = launch_environment(reading)
    env["QT_QPA_PLATFORM"] = args.platform
    subprocess.run([binary, "mermaid-baseline"], cwd=reading, env=env, check=True, timeout=120)
    export = root / "export"
    results = json.loads(launch(binary, export, "article-filter-web"))
    (export / "output.json").write_text(json.dumps(results, indent=2, ensure_ascii=False))
    for name in sources:
        diagram = json.loads((reading / f"{name}.json").read_text())
        if name != "error":
            verify_svg(name, reading, diagram)
        for mode in ("strict", "loose"):
            result = results[f"{name}.md"][mode]
            assert result["page"]
            text = result["output"]
            if name == "error":
                assert "A -->" in diagram["source"] and "Parse error on line 4" in diagram["error"]
                assert result["ok"] == (mode == "loose") and "Parse error on line 4" in text
                if mode == "loose":
                    article = ElementTree.fromstring(text)
                    assert article.findtext(".//{*}pre/{*}code") == diagram["source"]
                    assert article.findtext(".//{*}p[@class='render-error']") == diagram["error"]
                print(name, mode, result["ok"], diagram["error"].splitlines()[0])
                continue
            assert result["ok"] and diagram.get("labels"), (name, mode, text[:160], diagram.get("error"))
            image, = ElementTree.fromstring(text).findall(".//{*}div[@class='diagram']/{*}img")
            size = tuple(int(image.get(k)) for k in ("width", "height"))
            png = base64.b64decode(image.get("src").split(",")[1])
            (export / f"{name}-{mode}.png").write_bytes(png)
            assert Image.open(BytesIO(png)).size == tuple(v * 2 for v in size)
            print(name, mode, size, diagram["viewBox"], len(diagram["labels"]))
