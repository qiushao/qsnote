"""Compare `function-plot` static export across JS (function-plot.js + json5 + plot.js) and native C++ FunctionPlotRenderer."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from run import launch


VALID_SAMPLES = {
    "basic": """# Function Plot

```function-plot
{
  // JSON5 comments, unquoted keys, single quotes, trailing commas
  /* block comment */
  grid: true,
  xAxis: { label: 'x', domain: [-6, 6], },
  yAxis: { label: 'y', domain: [-2, 2], },
  data: [
    { fn: 'sin(x)' },
    { fn: 'cos(x)' },
  ],
},
```
""",
    "controlled": """```function-plot
{
  target: '#should-be-stripped',
  id: 'custom-id',
  plugins: [],
  xDomain: [0, 1],
  yDomain: [0, 1],
  disableZoom: false,
  grid: true,
  xAxis: { domain: [-5, 5] },
  yAxis: { domain: [-3, 3] },
  data: [
    { fn: 'x^2 / 4 - 1' },
  ],
}
```
""",
    "title-annotations": """```function-plot
{
  title: 'Quadratic & Annotations',
  width: 600,
  height: 360,
  grid: true,
  xAxis: { label: 'x - axis', domain: [-4, 4] },
  yAxis: { label: 'y - axis', domain: [-2, 6] },
  annotations: [
    { x: 1, text: 'x = 1' },
    { y: 2, text: 'y = 2' },
  ],
  data: [
    { fn: 'x^2', closed: true, range: [-2, 2], color: '#2563eb' },
    { fn: '0.5 * x + 1', color: 'crimson' },
  ],
}
```
""",
    "asymptotes-interval": """```function-plot
{
  width: 640,
  height: 360,
  grid: true,
  xAxis: { domain: [-5, 5] },
  yAxis: { domain: [-5, 5] },
  data: [
    { fn: '1 / x' },
    { fn: 'tan(x)' },
    { fn: 'sqrt(x)' },
    { fn: 'log(x + 2)' },
  ],
}
```
""",
    "derivative-secant": """```function-plot
{
  width: 600,
  height: 360,
  grid: true,
  xAxis: { domain: [-2, 5] },
  yAxis: { domain: [-2, 10] },
  data: [
    {
      fn: 'x^2',
      derivative: { fn: '2 * x', x0: 1 },
      secants: [{ x0: 1, x1: 3 }],
    },
  ],
}
```
""",
    "parametric-polar": """```function-plot
{
  width: 560,
  height: 360,
  grid: true,
  xAxis: { domain: [-3, 3] },
  yAxis: { domain: [-2, 2] },
  data: [
    {
      x: 'cos(t)',
      y: 'sin(t)',
      fnType: 'parametric',
      graphType: 'polyline',
    },
    {
      r: '1.5 * cos(3 * theta)',
      fnType: 'polar',
      graphType: 'polyline',
    },
  ],
}
```
""",
    "implicit": """```function-plot
{
  width: 480,
  height: 360,
  grid: true,
  xAxis: { domain: [-3, 3] },
  yAxis: { domain: [-2.5, 2.5] },
  data: [
    { fn: 'x^2 + y^2 - 4', fnType: 'implicit' },
  ],
}
```
""",
    "points-vector-text": """```function-plot
{
  width: 560,
  height: 340,
  grid: true,
  xAxis: { domain: [-4, 4] },
  yAxis: { domain: [-3, 3] },
  data: [
    {
      points: [[-3, -1], [-1, 2], [1, -1], [3, 2]],
      fnType: 'points',
      graphType: 'polyline',
    },
    {
      points: [[-2, 1], [0, 0], [2, 1]],
      fnType: 'points',
      graphType: 'scatter',
    },
    {
      vector: [2, 1],
      offset: [-1, -1],
      fnType: 'vector',
      graphType: 'polyline',
    },
    {
      graphType: 'text',
      location: [0.5, 2.2],
      text: 'Peak',
    },
  ],
}
```
""",
    "log-invert-attr": """```function-plot
{
  width: 560,
  height: 340,
  grid: true,
  xAxis: { type: 'log', domain: [1, 100] },
  yAxis: { invert: true, domain: [-2, 2] },
  data: [
    { fn: 'sin(x)', graphType: 'polyline', attr: { 'stroke-dasharray': '5,5', 'stroke-width': 2 } },
  ],
}
```
""",
    "fallback": "$x$\n\n```function-plot\n{ data: [{ fn: 'sin(x)' }] }\n```\n",
}

# Tuple: (exact_expected_substring_or_None_for_any_error, markdown_source)
ERROR_SAMPLES = {
    "err-empty-data": ("function-plot: expected an object with a non-empty data array", "```function-plot\n{ data: [] }\n```\n"),
    "err-no-data": ("function-plot: expected an object with a non-empty data array", "```function-plot\n{ grid: true }\n```\n"),
    "err-not-object": ("function-plot: expected an object with a non-empty data array", "```function-plot\n[1, 2, 3]\n```\n"),
    "err-bad-width": ("function-plot: invalid width", "```function-plot\n{ width: -10, data: [{ fn: 'x' }] }\n```\n"),
    "err-bad-height": ("function-plot: invalid height", "```function-plot\n{ height: 0, data: [{ fn: 'x' }] }\n```\n"),
    "err-nan-width": ("function-plot: invalid width", "```function-plot\n{ width: NaN, data: [{ fn: 'x' }] }\n```\n"),
    "err-js-arrow": (None, "```function-plot\n{ data: [{ fn: (s) => s.x }] }\n```\n"),
    "err-js-func": (None, "```function-plot\n{ data: [{ fn: function(s) { return s.x; } }] }\n```\n"),
    "err-json5-syntax": (None, "```function-plot\n{ data: [{ fn: 'sin(x)'\n```\n"),
    "err-bad-expr": (None, "```function-plot\n{ data: [{ fn: 'sin(' }] }\n```\n"),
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
                    assert "function-plot 图表渲染失败：" in msg, (backend, name, msg)
                    if expected_msg is not None:
                        assert expected_msg in msg, (backend, name, msg, expected_msg)
                    summary[(name, strict)] = ("ERR", msg, expected_msg is not None)
                    print(backend, name, "strict ERR", "page=" + str(item["page"]), msg, flush=True)
                else:
                    assert item["ok"], (backend, name, text)
                    el = ElementTree.fromstring(text)
                    err_p = [n for n in el.iter() if n.tag.endswith("p") and n.get("class") == "render-error"]
                    assert len(err_p) == 1 and "图表渲染失败：" in (err_p[0].text or ""), (backend, name, text)
                    if expected_msg is not None:
                        assert expected_msg in (err_p[0].text or ""), (backend, name, err_p[0].text, expected_msg)
                    summary[(name, strict)] = ("LOOSE-ERR", err_p[0].text, expected_msg is not None)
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
                if web_val[2]:
                    assert web_val[1] == nat_val[1], (key, web_val[1], nat_val[1])
            else:
                (ww, wh), (nw, nh) = web_val[1], nat_val[1]
                assert web_val[3] == nat_val[3], (key, web_val, nat_val)
                assert ww == nw and wh == nh, (key, web_val, nat_val)
