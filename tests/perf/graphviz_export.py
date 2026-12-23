"""Compare Graphviz static export across Viz.js (Web) and local dot + QSvgRenderer (native), plus no-dot offline fallback."""
import argparse
import base64
from io import BytesIO
import json
import os
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from run import launch


SAMPLES = {
    "dot": "# Dot\n\n```dot\ndigraph { a -> b [label=\"edge\"]; }\n```\n",
    "graphviz": "```graphviz\ndigraph { a -> b; }\n```\n",
    "neato": "```neato\ndigraph { a -> b; }\n```\n",
    "twopi": "```twopi\ndigraph { a -> b; }\n```\n",
    "circo": "```circo\ndigraph { a -> b; }\n```\n",
    "fdp": "```fdp\ndigraph { a -> b; }\n```\n",
    "sfdp": "```sfdp\ndigraph { a -> b; }\n```\n",
    "osage": "```osage\ndigraph { a -> b; }\n```\n",
    "patchwork": "```patchwork\ngraph { a [area=2]; b [area=1]; }\n```\n",
    "chinese": "```dot\ndigraph { node [shape=box]; \"开始\" -> \"结束\" [label=\"流向\"]; }\n```\n",
    "transparent": "```dot\ndigraph { graph [bgcolor=transparent]; a [shape=diamond, style=filled, fillcolor=\"#eef4ff\"]; a -> b [arrowhead=vee]; }\n```\n",
    "html": "```dot\ndigraph { a [shape=none, label=<<table border=\"1\" cellborder=\"1\" cellspacing=\"0\"><tr><td><b>Bold</b></td><td><i>Italic</i></td></tr></table>>]; a -> b; }\n```\n",
    "record": "```dot\ndigraph { a [shape=record, label=\"left|{mid1|mid2}|right\"]; a -> b [dir=both]; }\n```\n",
    "bad": "```dot\ndigraph {\n```\n",
    "fallback": "$x$\n\n```dot\ndigraph { a -> b }\n```\n",
}


def run_case(folder, binary, mode, env_path=None):
    old_path = os.environ["PATH"]
    if env_path is not None:
        os.environ["PATH"] = env_path
    try:
        return json.loads(launch(binary, folder, mode))
    finally:
        os.environ["PATH"] = old_path


def capture(root, binary, backend, check_native):
    folder = root / backend
    folder.mkdir(parents=True)
    mode = "article-filter-web" if backend == "web" else "article-filter"
    env_path = "" if backend == "nodot" else None
    data = {}
    for name, source in SAMPLES.items():
        if backend == "nodot" and name not in ("dot", "transparent", "bad"):
            continue
        sub = folder / name
        sub.mkdir()
        (sub / f"{name}.md").write_text(source, encoding="utf-8")
        data.update(run_case(sub, binary, mode, env_path))
    (folder / "output.json").write_text(json.dumps(data, ensure_ascii=False, indent=2))

    summary = {}
    for filename, sample in sorted(data.items()):
        name = filename[:-3]
        for strict in ("strict", "loose"):
            item = sample[strict]
            expect_page = backend != "native" or name == "fallback"
            if check_native or backend != "native":
                assert item["page"] == expect_page, (backend, name, strict, item["page"])
            text = item["output"]
            if name == "bad" and strict == "strict":
                assert not item["ok"] and "dot " in text and "图表渲染失败" in text, (backend, name, text)
                summary[(name, strict)] = ("ERR", text.split("\n渲染日志：")[0])
                print(backend, name, strict, "ERR", "page=" + str(item["page"]), summary[(name, strict)][1], flush=True)
                continue
            if name == "sfdp" and backend == "web":
                # Viz.js WASM lacks GTS triangulation for sfdp; local dot renders sfdp natively.
                summary[(name, strict)] = ("WEB-UNSUPPORTED", item["ok"])
                print(backend, name, strict, "WEB-UNSUPPORTED", "ok=" + str(item["ok"]), flush=True)
                continue
            assert item["ok"], (backend, name, strict, text)
            el = ElementTree.fromstring(text)
            diagrams = [n for n in el.iter() if n.get("class") == "diagram"]
            if name == "bad":
                assert len(diagrams) == 0 and 'class="render-error"' in text and "digraph {" in text, (backend, text)
                summary[(name, strict)] = ("LOOSE-ERR", True)
                print(backend, name, strict, "LOOSE-ERR", "page=" + str(item["page"]), flush=True)
                continue
            assert len(diagrams) == 1, (backend, name, strict, len(diagrams))
            img, = diagrams[0]
            assert img.get("alt") == "图表 图表", (backend, name, img.attrib)
            lw, lh = int(img.get("width")), int(img.get("height"))
            assert img.get("style") == f"width: {lw}px;", (backend, name, img.attrib)
            png = base64.b64decode(img.get("src").split(",")[1])
            im = Image.open(BytesIO(png))
            assert im.size == (lw * 2, lh * 2), (backend, name, im.size, (lw, lh))
            (folder / f"{name}-{strict}.png").write_bytes(png)
            corner = im.convert("RGBA").getpixel((4, 4))
            if name == "transparent":
                assert corner[3] == 0, (backend, name, corner)
            else:
                assert corner[3] == 255, (backend, name, corner)
            summary[(name, strict)] = ("OK", (lw, lh), im.size, corner[3], diagrams[0].get("id"))
            if strict == "strict":
                print(backend, name, "OK", "page=" + str(item["page"]), diagrams[0].get("id"), f"logical={lw}x{lh}", f"px={im.size[0]}x{im.size[1]}", f"alpha={corner[3]}", flush=True)
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--no-native-assert", action="store_true")
    parser.add_argument("--only", choices=("web", "native", "nodot"))
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    backends = [args.only] if args.only else ["web", "native", "nodot"]
    results = {b: capture(root, binary, b, not args.no_native_assert) for b in backends}
    if "web" in results and "native" in results:
        for key, web_val in results["web"].items():
            nat_val = results["native"][key]
            if key[0] == "sfdp":
                assert web_val[0] == "WEB-UNSUPPORTED" and nat_val[0] == "OK", (key, web_val, nat_val)
                continue
            assert web_val[0] == nat_val[0], (key, web_val, nat_val)
            if web_val[0] == "OK":
                (ww, wh), (nw, nh) = web_val[1], nat_val[1]
                assert web_val[3] == nat_val[3] and web_val[4] == nat_val[4], (key, web_val, nat_val)
                # Viz.js (Graphviz 2.40) and system dot (2.43) can differ slightly on text/layout metrics; verify close bounds.
                assert abs(ww - nw) <= max(16, int(ww * 0.25)) and abs(wh - nh) <= max(16, int(wh * 0.25)), (key, web_val, nat_val)
    if "web" in results and "nodot" in results:
        for key, nodot_val in results["nodot"].items():
            assert results["web"][key] == nodot_val, (key, results["web"][key], nodot_val)
