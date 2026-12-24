"""Compare `flow` / `flowchart` static export across JS (flowchart.js + raphael) and native C++ FlowchartRenderer."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from run import launch


VALID_SAMPLES = {
    "basic-flow": """# Flowchart

```flow
st=>start: Start
write=>operation: Write
check=>condition: Ready?
finish=>end: Publish
st->write->check
check(yes)->finish
check(no)->write
```
""",
    "all-nodes": """```flowchart
st=>start: Begin
io=>inputoutput: Read Data
inp=>input: Input Step
out=>output: Output Step
op=>operation: Process
sub=>subroutine: Helper Sub
cond=>condition: Valid?
e=>end: Done

st->io->inp->out->op->sub->cond
cond(yes)->e
cond(no)->op
```
""",
    "directions-and-annotations": """```flowchart
st=>start: Start
op1=>operation: Step 1
op2=>operation: Step 2
cond=>condition: Choice?
op3=>operation: Left Branch
e=>end: End

st(right)->op1(bottom)->cond
cond(yes@Accept, bottom)->op2(right)->e
cond(no@Retry, right)->op3(top)->op1
```
""",
    "parallel-and-style": """```flowchart
st=>start: Start
par=>parallel: Fork Work
p1=>operation: Path 1
p2=>operation: Path 2
p3=>operation: Path 3
e=>end: Join

st->par
par(path1, bottom)->p1->e
par(path2, right)->p2->e
par(path3, top)->p3->e
st@>par({"stroke":"Red"})
```
""",
    "multiline-chinese": """```flow
st=>start: 开始流程
op=>operation: 第一行说明
第二行补充
cond=>condition: 检查结果?
e=>end: 完成

st->op->cond
cond(yes)->e
cond(no)->op
```
""",
    "fallback": "$x$\n\n```flow\nst=>start: Start\ne=>end: End\nst->e\n```\n",
}

ERROR_SAMPLES = {
    "err-empty": "```flowchart\n\n```\n",
    "err-no-edges": "```flow\nst=>start: Start\ne=>end: End\n```\n",
    "err-bad-type": "```flowchart\nst=>unknown: Bad\ne=>end: End\nst->e\n```\n",
    "err-bad-style-json": '```flow\nst=>start: Start\ne=>end: End\nst->e\nst@>e({bad})\n```\n',
}


def capture(root, binary, backend, check_native):
    folder = root / backend
    folder.mkdir(parents=True)
    mode = "article-filter-web" if backend == "web" else "article-filter"
    valid_dir = folder / "pure-valid"
    valid_dir.mkdir()
    for name, src in VALID_SAMPLES.items():
        if name == "fallback":
            continue
        (valid_dir / f"{name}.md").write_text(src, encoding="utf-8")
    data = json.loads(launch(binary, valid_dir, mode))
    err_dir = folder / "pure-errors"
    err_dir.mkdir()
    for name, src in ERROR_SAMPLES.items():
        (err_dir / f"{name}.md").write_text(src, encoding="utf-8")
    data.update(json.loads(launch(binary, err_dir, mode)))
    fb = folder / "fallback"
    fb.mkdir()
    (fb / "fallback.md").write_text(VALID_SAMPLES["fallback"], encoding="utf-8")
    data.update(json.loads(launch(binary, fb, mode)))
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
            if name in ERROR_SAMPLES:
                if strict == "strict":
                    assert not item["ok"], (backend, name, text)
                    msg = text.split("\n渲染日志：")[0]
                    assert "图表渲染失败：" in msg, (backend, name, msg)
                    summary[(name, strict)] = ("ERR", msg)
                    print(backend, name, "strict ERR", "page=" + str(item["page"]), msg, flush=True)
                else:
                    assert item["ok"], (backend, name, text)
                    el = ElementTree.fromstring(text)
                    err_p = [n for n in el.iter() if n.tag.endswith("p") and n.get("class") == "render-error"]
                    assert len(err_p) == 1 and "图表渲染失败：" in (err_p[0].text or ""), (backend, name, text)
                    summary[(name, strict)] = ("LOOSE-ERR", err_p[0].text)
                continue

            assert item["ok"], (backend, name, strict, text)
            el = ElementTree.fromstring(text)
            diagrams = [n for n in el.iter() if n.get("class") == "diagram"]
            assert len(diagrams) == 1, (backend, name, strict, len(diagrams))
            img, = diagrams[0]
            assert img.get("alt") == "图表 图表", (backend, name, img.attrib)
            lw, lh = int(img.get("width")), int(img.get("height"))
            assert img.get("style") == f"width: {lw}px;", (backend, name, img.attrib)
            png = base64.b64decode(img.get("src").split(",")[1])
            im = Image.open(BytesIO(png))
            assert im.size == (lw * 2, lh * 2), (backend, name, im.size, (lw, lh))
            if strict == "strict":
                (folder / f"{name}.png").write_bytes(png)
                print(backend, name, "OK", "page=" + str(item["page"]), f"logical={lw}x{lh}", f"px={im.size[0]}x{im.size[1]}", flush=True)
            summary[(name, strict)] = ("OK", (lw, lh), im.size, diagrams[0].get("id"))
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--no-native-assert", action="store_true")
    parser.add_argument("--only", choices=("web", "native"))
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    backends = [args.only] if args.only else ["web", "native"]
    results = {b: capture(root, binary, b, not args.no_native_assert) for b in backends}
    if "web" in results and "native" in results:
        for key, web_val in results["web"].items():
            nat_val = results["native"][key]
            assert web_val[0] == nat_val[0], (key, web_val, nat_val)
            if web_val[0] == "OK":
                (ww, wh), (nw, nh) = web_val[1], nat_val[1]
                assert web_val[3] == nat_val[3], (key, web_val, nat_val)
                # Font metrics across Chromium Arial vs Qt Arial/Noto can shift text boxes by a few px; verify tight parity.
                assert abs(ww - nw) <= 4 and abs(wh - nh) <= 4, (key, web_val, nat_val)
