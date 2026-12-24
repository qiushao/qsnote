"""Verify supported Mermaid sequence diagrams and whole-article fallback."""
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
sequences = {
    "docs": baseline["sequenceDiagram"],
    "ascii2": fence("sequenceDiagram\n    Alice->>Bob: Hello Bob\n    Bob-->>Alice: Hi Alice"),
    "ascii3": fence("sequenceDiagram\n    participant A as Client\n    participant B as Server\n    participant C as DB\n"
                    "    A->>B: Request\n    B->>C: Query\n    C-->>B: Rows\n    B-->>A: Response"),
    "plain-arrows": fence("sequenceDiagram\n    A->B: Solid line\n    B-->A: Dashed line"),
    "non-adjacent": fence("sequenceDiagram\n    participant A\n    participant B\n    participant C\n"
                          "    A->>C: Direct\n    C-->>A: Back"),
    "multi": baseline["sequenceDiagram"] + "\nText\n\n" + baseline["basic"],
}
fallback = {
    "long-msg": fence("sequenceDiagram\n    A->>B: This is a relatively long message between A and B"),
    "long-actor": fence("sequenceDiagram\n    participant A as Authentication Service\n    participant B as Gateway\n    A->>B: Token"),
    "self-msg": fence("sequenceDiagram\n    A->>A: Self check"),
    "actor-kw": fence("sequenceDiagram\n    actor U as User\n    participant S as System\n    U->>S: Login"),
    "note": fence("sequenceDiagram\n    A->>B: Hi\n    Note right of B: Reply"),
    "loop": fence("sequenceDiagram\n    loop Every minute\n        A->>B: Ping\n    end"),
    "activate": fence("sequenceDiagram\n    A->>+B: Call\n    B-->>-A: Done"),
    "mixed-pie": baseline["sequenceDiagram"] + "\n" + fence("stateDiagram-v2\n    [*] --> Active"),
    "error": fence("sequenceDiagram\n    A->>B: OK\n    bad syntax here"),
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
                assert "Parse error" in body
                if mode == "loose":
                    article = ElementTree.fromstring(body)
                    assert "bad syntax here" in article.findtext(".//{*}code")
                    assert "Parse error" in article.findtext(".//{*}p[@class='render-error']")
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
    for group, cases in [("sequences", sequences)] + [(key, {key: value}) for key, value in fallback.items()]:
        web, native = (root / group / b for b in ("web", "native"))
        reference = capture(web, cases, True)
        actual = capture(native, cases, False)
        for key, (page, sizes) in reference.items():
            assert page and actual[key] == (group in fallback, sizes), (key, sizes, actual[key])
            if group not in fallback:
                for i in range(len(sizes)):
                    filename = f"{key[0]}-{key[1]}-{i}.png"
                    check_pixels(web / filename, native / filename)
