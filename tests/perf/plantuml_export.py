"""Compare PlantUML export DOM, PNG bytes, strict errors and external dependencies."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from run import launch


def capture(backend):
    root = args.output.resolve() / backend
    root.mkdir(parents=True)
    alias = "```puml\nAlice -> Bob: Hi\n```\n"
    samples = {
        "alias": "# 标题\n\n```text\nx\n```\n\n" + alias + "\n" + alias.replace("puml", "plantuml"),
        "explicit": "```plantuml\n@startuml\nAlice -> Bob: Hi\n@enduml\n```\n",
        "bad": "```puml\n@startuml\ninvalid ???\n@enduml\n```\n",
        "external": "```puml\n!include body.inc\n```\n",
        "fallback": "$x$\n\n" + alias,
    }
    (root / "sources.json").write_text(json.dumps(samples, ensure_ascii=False, indent=2))
    binary = args.build.resolve() / "src/qsnote_perf"
    mode = "article-filter-web" if backend == "web" else "article-filter"
    data = {}
    for name, source in samples.items():
        folder = root / name
        folder.mkdir()
        (folder / f"{name}.md").write_text(source)
        if name == "external":
            (folder / "body.inc").write_text("Alice -> Bob: Before\n")
        data.update(json.loads(launch(binary, folder, mode)))
        if name == "external":
            (folder / "body.inc").write_text("Alice -> Bob: After\n")
            data["refresh.md"] = json.loads(launch(binary, folder, mode))["external.md"]
    (root / "output.json").write_text(json.dumps(data, ensure_ascii=False, indent=2))
    logs = "".join(log.read_text() for log in root.rglob("probe-*.log"))
    (root / "render.log").write_text(logs)
    assert logs.count("PlantUML begin:") == 12
    assert "Cache hit:" not in logs
    output = {}
    for name, sample in data.items():
        for strict in ("strict", "loose"):
            item = sample[strict]
            assert item["page"] == (backend == "web" or name == "fallback.md"), (backend, name, strict)
            xml = item["output"]
            key = name, strict
            if name == "bad.md" and strict == "strict":
                assert not item["ok"] and xml.startswith("PlantUML：") and "Syntax Error" in xml
                output[key] = xml.split("\n渲染日志：")[0]
                continue
            assert item["ok"], xml
            node = ElementTree.fromstring(xml)
            diagrams = [n for n in node.iter() if n.get("class") == "diagram"]
            assert len(diagrams) == (2 if name == "alias.md" else 0 if name == "bad.md" else 1)
            if name == "bad.md":
                assert "invalid ???" in xml and 'class="render-error"' in xml
            for index, diagram in enumerate(diagrams):
                image, = diagram
                assert image.get("alt") == "PlantUML 图表"
                png = base64.b64decode(image.get("src").split(",")[1])
                size = Image.open(BytesIO(png)).size
                path = root / f"{name}-{strict}-{index}.png"
                path.write_bytes(png)
                print(backend, name, strict, diagram.get("id"), size, len(png), flush=True)
            output[key] = ElementTree.canonicalize(xml)
    assert (root / "external.md-strict-0.png").read_bytes() != (root / "refresh.md-strict-0.png").read_bytes()
    for name in ("alias.md-strict-1.png", "explicit.md-strict-0.png", "fallback.md-strict-0.png"):
        assert (root / "alias.md-strict-0.png").read_bytes() == (root / name).read_bytes()
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    web = capture("web")
    native = capture("native")
    for key in web:
        assert web[key] == native[key], key
