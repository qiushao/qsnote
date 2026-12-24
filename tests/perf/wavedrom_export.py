"""Compare `wave` / `wavedrom` static export across JS (wavedrom.min.js + theme-default.js) and native C++ WaveDromRenderer."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image

from run import launch


VALID_SAMPLES = {
    "basic-wave": """# WaveDrom

```wave
{
  "signal": [
    { "name": "clk", "wave": "p......." },
    { "name": "valid", "wave": "0.1..0.." },
    { "name": "data", "wave": "x.==.x..", "data": ["A", "B"] }
  ]
}
```
""",
    "all-symbols": """```wavedrom
{
  "signal": [
    { "name": "pclk", "wave": "P..n..N." },
    { "name": "hl", "wave": "hHlL0101" },
    { "name": "states", "wave": "01xduz01" },
    { "name": "colors", "wave": "=2345|x.", "data": ["d0", "d1", "d2", "d3", "d4"] },
    { "name": "phase", "wave": "p...", "period": 2, "phase": 0.5 }
  ]
}
```
""",
    "groups-head-foot": """```wavedrom
{
  "signal": [
    { "name": "clk", "wave": "p....." },
    ["Bus",
      ["Ctrl",
        { "name": "req", "wave": "01..0." },
        { "name": "ack", "wave": "0.1..0" }
      ],
      {},
      { "name": "addr", "wave": "x.3.4x", "data": "0x10 0x20" }
    ]
  ],
  "head": { "text": "Timing Overview", "tick": 0 },
  "foot": { "text": "Cycle Index", "tock": 1 },
  "config": { "hscale": 2 }
}
```
""",
    "edges-and-tspan": """```wave
{
  "signal": [
    { "name": "<b>CLK</b>", "wave": "p......", "node": ".a...b." },
    { "name": "<o>RST</o>", "wave": "10.....", "node": ".c....." },
    { "name": "D<sub>0</sub>", "wave": "x.3..4x", "data": ["<i>in</i>", "out"], "node": "..d..e." }
  ],
  "edge": [
    "a->d t_su",
    "c~>d reset",
    "d-|->e hold",
    "a<->b T"
  ]
}
```
""",
    "multi-diagram": """# Multi WaveDrom

```wave
{
  "signal": [
    { "name": "clk1", "wave": "P...." },
    { "name": "d1", "wave": "x=3.x", "data": ["X", "Y"] }
  ]
}
```

Between diagrams.

```wavedrom
{
  "signal": [
    { "name": "clk2", "wave": "n.|.." },
    { "name": "bus2", "wave": "4.5..", "data": ["P", "Q"] }
  ],
  "head": { "tick": 10 }
}
```

```wave
{
  "signal": [
    { "name": "a", "wave": "0101", "node": ".u.v" },
    { "name": "b", "wave": "1010", "node": "..w." }
  ],
  "edge": ["u~>w delay"]
}
```
""",
    "reg-bitfield": """```wavedrom
{
  "reg": [
    { "bits": 8, "name": "opcode", "type": 4 },
    { "bits": 8, "name": "addr", "type": 2 },
    { "bits": 16, "name": "imm", "type": 5 }
  ]
}
```
""",
    "fallback": "$x$\n\n```wave\n{\"signal\": [{\"name\": \"clk\", \"wave\": \"p...\"}]}\n```\n",
}

ERROR_SAMPLES = {
    "err-bad-json": "```wavedrom\n{ signal: [ }\n```\n",
    "err-empty": "```wave\n\n```\n",
    "err-trailing-comma": "```wavedrom\n{\"signal\": [{\"name\": \"a\", \"wave\": \"01\"},]}\n```\n",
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
            expect_count = 3 if name == "multi-diagram" else 1
            assert len(diagrams) == expect_count, (backend, name, strict, len(diagrams))
            sizes = []
            ids = []
            for idx, diag in enumerate(diagrams):
                img, = diag
                assert img.get("alt") == "图表 图表", (backend, name, img.attrib)
                lw, lh = int(img.get("width")), int(img.get("height"))
                assert img.get("style") == f"width: {lw}px;", (backend, name, img.attrib)
                png = base64.b64decode(img.get("src").split(",")[1])
                im = Image.open(BytesIO(png))
                assert im.size == (lw * 2, lh * 2), (backend, name, im.size, (lw, lh))
                sizes.append((lw, lh))
                ids.append(diag.get("id"))
                if strict == "strict":
                    suffix = f"-{idx}" if expect_count > 1 else ""
                    (folder / f"{name}{suffix}.png").write_bytes(png)
            if strict == "strict":
                print(backend, name, "OK", "page=" + str(item["page"]), "sizes=" + str(sizes), flush=True)
            summary[(name, strict)] = ("OK", sizes, ids)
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
                assert web_val[2] == nat_val[2], (key, web_val, nat_val)
                assert web_val[1] == nat_val[1], (key, web_val, nat_val)
