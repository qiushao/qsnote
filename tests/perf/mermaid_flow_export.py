"""Verify supported Mermaid flowcharts and whole-article fallback."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image, ImageChops, ImageFilter

from mermaid_baseline import flow_samples, samples
from run import launch


def fence(body):
    return f"```mermaid\n{body}\n```\n"


baseline = samples()
chains = {
    "cycle": fence("graph LR\nA-->B-->A"),
    "cycle-td": fence("flowchart TD\nA[开始]-->B[结束]\nB-->A"),
    "cycle-rl": fence("flowchart RL\nA[Start]-->B[End]-->A"),
    "cycle-bt": fence("graph BT\nX-->Y\nY-->X"),
    "alias": baseline["alias"],
    "basic": baseline["basic"],
    "single": fence("flowchart TD\nA[Start]"),
    "down": fence("flowchart TD\n A[开始] --> B[编写文档] --> C[发布]"),
    "up": fence("graph BT\nA[Alpha] --> B[Beta]"),
    "left": fence("flowchart RL\n A[First] --> B[Last]"),
    "split": fence("flowchart LR\nA[One] --> B[Two]\nB --> C[Three]"),
    "multi": baseline["basic"] + "\nText\n\n" + baseline["alias"] + "\n" + baseline["basic"],
}
flows = flow_samples()
forks = {name: body for name, body in flows.items() if name.startswith("fork-")}
forks.update({
    "join": flows["join"],
    "join-lr": fence("graph LR\nA[Start]-->B[One]\nA-->C[Two]\nB-->D[End]\nC-->D"),
    "join-rl": fence("flowchart RL\nA-->B\nA-->C\nB-->D\nC-->D"),
    "join-bt": fence("flowchart BT\nX[开始]-->Y[选项一]\nX-->Z[选项二]\nY-->W[完成]\nZ-->W"),
    "three-lr": fence("flowchart LR\nX[Start]-->Y[One]\nX-->Z[Two]\nX-->W[Three]"),
    "three-bt": fence("graph BT\nA[选项]-->B[甲]\nA-->C[乙]\nA-->D[丙]"),
    "fork-multi": flows["fork-td"] + "\n" + baseline["basic"] + "\n" + flows["fork-lr"],
})
decisions = {
    "branch": baseline["flowchart"],
    "retry-up": fence("graph BT\nX[Write]-->Y{OK?}\nY-->|yes|Z[Post]\nY-->|no|X"),
    "retry-plain": fence("graph TB\nA-->B{OK}\nB-->C\nB-->A"),
    "retry-rect": fence("graph TD\nA-->B-->C\nB-->A"),
    "retry-labels": fence("graph TD\nA-->B\nB-->|yes|C\nB-->|no|A"),
    "decision": flows["decision"],
    "decision-up": fence("graph BT\nX{Ready}-->|yes|Y[Go]\nX-->|no|Z[Stop]"),
    "decision-cn": fence("flowchart TD\nA{继续？} -->|是| B[发布]\nA -->|否| C[修改]"),
    "decision-plain": fence("graph TB\nA{OK} --> B\nA --> C"),
    "rect-labels": fence("graph TD\nA[OK] -->|yes| B\nA -->|no| C"),
}
wrapped = {
    "wrapped": flows["wrapped"],
    "wrapped-td": fence("flowchart TD\nA[Long sample label for node] --> B[End]"),
    "wrapped-bt": fence("flowchart BT\nA[Long sample label for node] --> B[End]"),
    "wrapped-rl": fence("flowchart RL\nA[Long sample label for node] --> B[End]"),
    "wrapped-cn": fence("flowchart LR\nA[这是一个用于测试自动换行的中文长节点标签] --> B[结束]"),
    "wrapped-4lines": fence("flowchart LR\nA[Long sample label for a very long rectangular node text] --> B[End]"),
    "wrapped-fork-td": fence("flowchart TD\nA[Long sample label for node] --> B[One]\nA --> C[Two]"),
    "wrapped-fork-lr": fence("flowchart LR\nA[Start] --> B[Long sample label for node]\nA --> C[Two]"),
    "wrapped-join": fence("flowchart TD\nA[Start] --> B[Long sample label for node]\nA --> C[Two]\nB --> D[End]\nC --> D"),
    "wrapped-cycle": fence("flowchart LR\nA[Long sample label for node] --> B[End] --> A"),
    "wrapped-retry": fence("flowchart TD\nA[Long sample label for node] --> B{OK?}\nB -->|yes| C[Post]\nB -->|no| A"),
}
rich = {
    "rich": baseline["labels"],
    "rich-tight": fence('flowchart LR\nA["<b>Bold</b>"] --> B["<i>Italic</i>"]'),
    "rich-unquoted": fence("flowchart LR\nA[<b>Bold</b>] --> B[<i>Italic</i>]"),
    "rich-both": fence('flowchart LR\nA["<b>Bold</b> and <i>Italic</i>"] --> B["<b><i>Both</i></b>"]'),
    "rich-cn": fence('flowchart TD\nA["<b>加粗</b>"] --> B["<i>斜体</i>"]'),
    "rich-strong-em": fence('flowchart TD\nA["<strong>重点</strong> <em>提示</em>"] --> B[结束]'),
    "rich-upper": fence('flowchart LR\nA["<B>Bold</B>"] --> B["<I>Italic</I>"]'),
}
fallback = {
    "retry-partial": fence("graph TD\nA-->B{OK}\nB-->|yes|C\nB-->A"),
    "retry-misplaced": fence("graph TD\nA-->|go|B\nB-->C\nB-->|no|A"),
    "retry-lr": baseline["flowchart"].replace(" TD", " LR"),
    "decision-partial": fence("graph TD\nA{OK} -->|yes| B\nA --> C"),
    "decision-lr": flows["decision"].replace(" TD", " LR"),
    "decision-extra": fence("graph TD\nA{OK} --> B\nA --> C\nB --> D"),
    "different-ends": fence("graph TD\nA-->B\nA-->C\nB-->D\nC-->E"),
    "nested": fence("graph TD\nA-->B\nA-->C\nC-->D"),
    "chain-branch": fence("graph TD\nA-->B-->C\nA-->D"),
    "rich-unclosed": fence('flowchart LR\nA["<b>Bold"] --> B[End]'),
    "rich-other-tag": fence('flowchart LR\nA["<u>Under</u>"] --> B[End]'),
    "error": baseline["error"],
    "mixed": baseline["basic"] + "\n" + fence("stateDiagram-v2\n    [*] --> Active"),
    "long-cycle": fence("graph LR\nA-->B-->C-->A"),
    "self-cycle": fence("graph LR\nA-->A"),
    "fork-self": fence("flowchart TD\nA-->B\nA-->A"),
    "wrapped-word": fence("flowchart LR\nA[Supercalifragilisticexpialidocious] --> B[End]"),
    "wrapped-diamond": fence("flowchart TD\nA{Long sample decision label?} -->|yes| B[Go]\nA -->|no| C[Stop]"),
    "roots": fence("mindmap\n    A\n    B"),
    "math": "$x$\n\n" + baseline["basic"],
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
            invalid = name in ("error", "roots")
            assert item["ok"] == (not invalid or mode != "strict"), (name, mode, body[:120])
            diagrams = []
            if invalid:
                message = "Parse error on line 4" if name == "error" else "There can be only one root"
                assert message in body
                if mode == "loose":
                    article = ElementTree.fromstring(body)
                    assert ("A -->" if name == "error" else "mindmap\n    A\n    B") in article.findtext(".//{*}code")
                    assert message in article.findtext(".//{*}p[@class='render-error']")
            else:
                for index, div in enumerate(ElementTree.fromstring(body).findall(".//{*}div[@class='diagram']")):
                    image, = div
                    w, h = (int(image.get(k)) for k in ("width", "height"))
                    assert image.get("alt") == "Mermaid 图表" and image.get("style") == f"width: {w}px;"
                    png = base64.b64decode(image.get("src").split(",")[1])
                    assert Image.open(BytesIO(png)).size == (2 * w, 2 * h)
                    diagrams.append((div.get("id"), w, h))
                    (folder / f"{name}-{mode}-{index}.png").write_bytes(png)
                assert len(diagrams) == {"multi": 3, "fork-multi": 3, "mixed": 2}.get(name, 1)
            print(folder.name, name, mode, item["page"], diagrams, flush=True)
            records[name, mode] = (item["page"], diagrams)
    return records


def check_pixels(first, second):
    def masks(path):
        image = Image.open(path).convert("RGBA")
        # Separate opaque purple borders from dark labels, shafts and arrowheads.
        r, g, b, a = image.split()
        border = ImageChops.subtract(b, g).point(lambda v: 255 if v > 75 else 0)
        ink = ImageChops.multiply(a, b.point(lambda v: 255 if v < 155 else 0)).point(lambda v: 255 if v > 128 else 0)
        return border, ink
    for a, b in zip(masks(first), masks(second)):
        for src, dst in ((a, b), (b, a)):
            diff = ImageChops.subtract(src, dst.filter(ImageFilter.MaxFilter(5)))
            assert src.getbbox() and not diff.getbbox(), (first.name, diff.getbbox())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    binary = args.build.resolve() / "src/qsnote_perf"
    root = args.output.resolve()
    # The probe keeps its page once created, so each fallback needs a fresh process.
    for group, cases in [("rich", rich), ("wrapped", wrapped), ("decisions", decisions), ("forks", forks), ("chains", chains)] + [(key, {key: value}) for key, value in fallback.items()]:
        web, native = (root / group / b for b in ("web", "native"))
        reference = capture(web, cases, True)
        actual = capture(native, cases, False)
        for key, (page, sizes) in reference.items():
            assert page and actual[key] == (group in fallback, sizes), (key, sizes, actual[key])
            if group not in fallback:
                for i in range(len(sizes)):
                    filename = f"{key[0]}-{key[1]}-{i}.png"
                    check_pixels(web / filename, native / filename)
