"""Compare `plot` static export across JS (simple-plot.js + plot.js) and native C++ PlotRenderer."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from run import launch


VALID_SAMPLES = {
    "basic": """# Plot

```plot
// Comments are ignored
title: 三角与多项式函数
xlabel: 弧度 x
ylabel: 振幅 y
x: -2*pi..2*pi
y: -2.5..2.5
height: 320
2sin(x) # 2 sin(x)
cos(x)² - 0.5 # cos²(x) - 0.5
0.1x³ − 0.5x # 三次项
```
""",
    "asymptotes": """```plot
title: 渐近线与定义域
x: -4..4
y: -6..6
1/x # 反比例
tan(x) # 正切
sqrt(x) # 平方根
ln(x + 2) # 对数
```
""",
    "auto-y": """```plot
// Positive near-zero snaps low to 0; tests implicit mul & functions
x: -3..3
y: auto
0.2(x+1)(x-1) + 0.5 # 抛物线
min(2, max(0.2, abs(x))) # 限幅
```
""",
    "constant-and-funcs": """```plot
x: -5, 5
height: 180
3 # 常数线
sec(x/4) # 正割
mod(x, 2) # 取模
atan2(x, 2) # atan2
pow(abs(x), 0.5) # pow
phi / tau * e # 常数组合
```
""",
    "eight-curves": """```plot
title: 八条曲线与图例换行
x: -6..6
sin(x) # curve-1-long-label-alpha-beta
cos(x) # curve-2-long-label-gamma-delta
sin(2x)/2 # curve-3-long-label-epsilon-zeta
cos(2x)/2 # curve-4-long-label-eta-theta
sin(x/2) # curve-5-long-label-iota-kappa
cos(x/2) # curve-6-long-label-lambda-mu
0.2x # curve-7-long-label-nu-xi
-0.2x # curve-8-long-label-omicron-pi
```
""",
    "fallback": "$x$\n\n```plot\nsin(x)\n```\n",
}

ERROR_SAMPLES = {
    "err-empty": ("plot: expected at least one function", "```plot\n// only comment\n\n```\n"),
    "err-9curves": ("plot: line 9: At most 8 curves are supported", "```plot\n" + "\n".join(f"sin({i}*x)" for i in range(1, 10)) + "\n```\n"),
    "err-500chars": ("plot: line 1: Expression exceeds 500 characters", "```plot\n" + "x+" * 251 + "1\n```\n"),
    "err-400tokens": ("plot: line 1: Expression is too complex", "```plot\n" + "1+" * 201 + "1\n```\n"),
    "err-unknown": ("plot: line 2: Unknown symbol: foo", "```plot\nx: -2..2\nfoo(x)\n```\n"),
    "err-argc-sin": ("plot: line 1: Invalid argument count: sin", "```plot\nsin(x, 1)\n```\n"),
    "err-argc-min": ("plot: line 1: Invalid argument count: min", "```plot\nmin(x)\n```\n"),
    "err-range-fmt": ("plot: line 1: Expected range: a..b", "```plot\nx: 123\nsin(x)\n```\n"),
    "err-range-x": ("plot: line 1: Range endpoints must be constants", "```plot\nx: 0..x\nsin(x)\n```\n"),
    "err-range-order": ("plot: line 1: Expected finite, increasing range endpoints", "```plot\nx: 5..2\nsin(x)\n```\n"),
    "err-height": ("plot: line 1: Invalid height", "```plot\nheight: -10\nsin(x)\n```\n"),
    "err-char": ("plot: line 1: Unexpected character at 3", "```plot\nx ! 1\n```\n"),
    "err-incomplete": ("plot: line 1: Incomplete expression", "```plot\n1 +\n```\n"),
    "err-trailing": ("plot: line 1: Unexpected token: )", "```plot\nsin(x))\n```\n"),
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
    for name, (_, src) in ERROR_SAMPLES.items():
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
                expected_msg, _ = ERROR_SAMPLES[name]
                if strict == "strict":
                    assert not item["ok"], (backend, name, text)
                    msg = text.split("\n渲染日志：")[0]
                    assert expected_msg in msg, (backend, name, msg, expected_msg)
                    summary[(name, strict)] = ("ERR", msg)
                    print(backend, name, "strict ERR", "page=" + str(item["page"]), msg, flush=True)
                else:
                    assert item["ok"], (backend, name, text)
                    el = ElementTree.fromstring(text)
                    err_p = [n for n in el.iter() if n.tag.endswith("p") and n.get("class") == "render-error"]
                    assert len(err_p) == 1 and expected_msg in (err_p[0].text or ""), (backend, name, text)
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
            if web_val[0] in ("ERR", "LOOSE-ERR"):
                assert web_val[1] == nat_val[1], (key, web_val[1], nat_val[1])
            else:
                (ww, wh), (nw, nh) = web_val[1], nat_val[1]
                assert web_val[3] == nat_val[3], (key, web_val, nat_val)
                assert ww == nw and wh == nh, (key, web_val, nat_val)
