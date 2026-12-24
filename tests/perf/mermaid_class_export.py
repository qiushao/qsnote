"""Verify supported Mermaid class diagrams and whole-article fallback."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from mermaid_baseline import samples
from mermaid_flow_export import check_pixels, fence
from run import launch


baseline = samples()
classes = {
    "docs": baseline["classDiagram"],
    "simple": fence("classDiagram\n    Animal <|-- Duck"),
    "members": fence("classDiagram\n    class Animal {\n        +int age\n        +String name\n        +isMammal()\n        +mate()\n    }\n"
                     "    class Duck {\n        +String beakColor\n        +swim()\n    }\n    Animal <|-- Duck"),
    "rels": fence("classDiagram\n    A --|> B\n    B *-- C\n    C o-- D"),
    "dashed": fence("classDiagram\n    Service ..> Repo\n    Repo ..|> Store"),
    "label": fence("classDiagram\n    User --> Order : places"),
    "lr": fence("classDiagram\n    direction LR\n    Animal <|-- Duck"),
    "single": fence("classDiagram\n    class Note {\n        +String title\n        +save()\n    }"),
    "multi": baseline["classDiagram"] + "\nText\n\n" + baseline["sequenceDiagram"],
}
fallback = {
    "annotation": fence("classDiagram\n    class Shape {\n        <<interface>>\n        +draw()\n    }"),
    "branch": fence("classDiagram\n    Animal <|-- Duck\n    Animal <|-- Fish"),
    "generic": fence("classDiagram\n    class List~T~ {\n        +add(T)\n    }"),
    "note": fence("classDiagram\n    Animal <|-- Duck\n    note for Duck \"can swim\""),
    "mixed-pie": baseline["classDiagram"] + "\n" + fence("stateDiagram-v2\n    [*] --> Active"),
    "error": fence("classDiagram\n    class Note {\n        +broken"),
}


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
                assert "Error" in body or "error" in body
                if mode == "loose":
                    article = ElementTree.fromstring(body)
                    assert "+broken" in article.findtext(".//{*}code")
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
                assert len(diagrams) == {"multi": 2, "mixed-pie": 2}.get(name, 1)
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
    for group, cases in [("classes", classes)] + [(key, {key: value}) for key, value in fallback.items()]:
        web, native = (root / group / b for b in ("web", "native"))
        reference = capture(web, cases, True)
        actual = capture(native, cases, False)
        for key, (page, sizes) in reference.items():
            assert page and actual[key] == (group in fallback, sizes), (key, sizes, actual[key])
            if group not in fallback:
                for i in range(len(sizes)):
                    filename = f"{key[0]}-{key[1]}-{i}.png"
                    check_pixels(web / filename, native / filename)
