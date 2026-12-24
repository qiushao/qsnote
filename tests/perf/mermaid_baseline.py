"""Capture the bundled Mermaid renderer in isolation before porting each diagram type."""
import argparse
import base64
from collections import Counter
from io import BytesIO
import json
import math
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
    "mindmap": ({"markmap": 1}, ["项目计划", "需求", "用户调研", "功能列表", "开发", "编码", "测试"]),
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
    if name == "mindmap":
        assert [entry["text"] for entry in diagram["labels"]] == texts
        assert sum("C" in path.get("d", "") for path in doc.iter("path")) == 6
        # Fractional device scaling affects the DOM rect even for height: 320px.
        reference = json.loads((reading / "markmap.json").read_text())
        assert diagram["rect"] == reference["rect"]
        assert "height: 320px" in doc.find(".//svg").get("style")
    if name == "xychart":
        assert len(doc.find(".//*[@class='bar-plot-0']")) == 3
        assert len(doc.find(".//*[@class='line-plot-1']")) == 1


FLOW_CASES = {
    "fork-td": "flowchart TD\nA[Start] --> B[Build]\nA --> C[Test]",
    "fork-lr": "graph LR\nA-->B\nA-->C",
    "fork-rl": "flowchart RL\nA-->B\nA-->C",
    "fork-bt": "flowchart BT\nA-->B\nA-->C",
    "fork-three": "flowchart TD\nA-->B\nA-->C\nA-->D",
    "join": "flowchart TD\nA-->B\nA-->C\nB-->D\nC-->D",
    "decision": "flowchart TD\nA{Ready} -->|yes| B[Go]\nA -->|no| C[Stop]",
    "cycle": "graph LR\nA-->B-->A",
    "wrapped": "flowchart LR\nA[Long sample label for node] --> B[End]",
}


def flow_samples():
    cases = samples()
    return {"flowchart": cases["flowchart"], "labels": cases["labels"],
            **{name: f"```mermaid\n{body}\n```\n" for name, body in FLOW_CASES.items()}}


def verify_flow(name, reading, diagram):
    if name in EXPECTED:
        verify_svg(name, reading, diagram)
    doc = ElementTree.parse(reading / f"{name}.html")
    nodes = {}
    for node in doc.findall(".//*[@class='node default']"):
        key = node.get("id").split("-")[-2]
        center = tuple(map(float, node.get("transform")[10:-1].split(",")))
        rows = ["".join(t.itertext()) for t in node.findall(".//*[@class='text-outer-tspan row']")]
        nodes[key] = (center, node[0].tag.split("}")[-1], rows)
    paths = {}
    for path in doc.findall(".//*[@data-edge='true']"):
        key = path.get("data-id")
        points = [(p["x"], p["y"]) for p in json.loads(base64.b64decode(path.get("data-points")))]
        assert "pointEnd" in path.get("marker-end") and not path.get("marker-start")
        assert all(a == c or b == d for (a, b), (c, d) in zip(points, points[1:])), (name, points)
        assert path.get("d").count("Q") == (2 if len(points) > 2 else 0), (name, path.get("d"))
        _, src, dst, _ = key.split("_")
        assert math.dist(nodes[src][0], points[0]) < math.dist(nodes[dst][0], points[0])
        assert math.dist(nodes[dst][0], points[-1]) < math.dist(nodes[src][0], points[-1])
        paths[src + dst] = points
    labels = {el[0].get("data-id"): "".join(el.itertext()).strip() for el in doc.findall(".//*[@class='edgeLabel']")}
    expected = {"join": "AB AC BD CD", "fork-three": "AB AC AD", "flowchart": "AB BC BA",
                "cycle": "AB BA", "labels": "AB", "wrapped": "AB"}.get(name, "AB AC")
    assert list(paths) == expected.split() and set(nodes) == set("".join(paths)), (name, paths, nodes)
    assert labels == {"flowchart": {"L_B_C_0": "是", "L_B_A_0": "否"},
                      "decision": {"L_A_B_0": "yes", "L_A_C_0": "no"}}.get(name, {}), (name, labels)
    assert [k for k, v in nodes.items() if v[1] == "polygon"] == {"flowchart": ["B"], "decision": ["A"]}.get(name, [])
    if name == "wrapped":
        assert nodes["A"][2] == ["Long sample", "label for node"]
    if name == "labels":
        assert nodes["A"][2] == ["Bold", "and Italic", ""] and nodes["B"][2] == ["Strong", "", "Em"]
    if name.startswith("fork-"):
        axis = 0 if name in ("fork-lr", "fork-rl") else 1
        sign = -1 if name in ("fork-bt", "fork-rl") else 1
        for points in paths.values():
            assert abs(sign * (points[-1][axis] - points[0][axis]) - 40) < .01
        assert nodes["B"][0][1 - axis] < nodes["C"][0][1 - axis]
    print(name, nodes, paths, labels)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--flow", action="store_true", help="Check branch, cycle and label geometry")
    args = parser.parse_args()
    binary = args.build.resolve() / "src/qsnote_perf"
    root = args.output.resolve()
    sources = flow_samples() if args.flow else samples()
    if not args.flow:
        assert sources.keys() == EXPECTED.keys() | {"error"}
    for group in ("reading", "export"):
        folder = root / group
        folder.mkdir(parents=True)
        for name, source in sources.items():
            (folder / f"{name}.md").write_text(source)
    reading = root / "reading"
    if not args.flow:
        (reading / "markmap.md").write_text("```markmap\n# 项目计划\n- 需求\n  - 用户调研\n  - 功能列表\n- 开发\n  - 编码\n  - 测试\n```\n")
    env = launch_environment(reading)
    env["QT_QPA_PLATFORM"] = args.platform
    subprocess.run([binary, "mermaid-baseline"], cwd=reading, env=env, check=True, timeout=120)
    export = root / "export"
    results = json.loads(launch(binary, export, "article-filter-web"))
    (export / "output.json").write_text(json.dumps(results, indent=2, ensure_ascii=False))
    for name in sources:
        diagram = json.loads((reading / f"{name}.json").read_text())
        if args.flow:
            verify_flow(name, reading, diagram)
        elif name != "error":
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
