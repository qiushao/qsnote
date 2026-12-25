"""F09 feasibility probe: capture KaTeX WebEngine baseline and native ArticleRenderer fallback across all required math categories."""
import argparse
import base64
from io import BytesIO
import json
from pathlib import Path
import shutil
import subprocess
from xml.etree import ElementTree

from PIL import Image

from run import launch


SAMPLES = {
    "inline-baseline": "行内公式 $x^2 + \\frac{a}{b}$ 与 $\\sum_{i=1}^{n} i$，以及 \\(e^{i\\pi}+1=0\\) 尾文。\n",
    "display-block": "$$\n\\int_0^\\infty e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}\n$$\n\n\\[\n\\lim_{x\\to 0}\\frac{\\sin x}{x} = 1\n\\]\n",
    "matrix": "$$\n\\begin{bmatrix} 1 & -2 \\\\ -3 & 4 \\end{bmatrix},\n\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix},\nf(x)=\\begin{cases} x^2 & x\\ge 0 \\\\ -x & x<0 \\end{cases}\n$$\n",
    "align": "$$\n\\begin{aligned}\na &= b + c \\\\\n  &= d + e + f\n\\end{aligned}\n$$\n",
    "mathjax-fence": "```mathjax\n$$\n\\sum_{k=1}^{n} k^2 = \\frac{n(n+1)(2n+1)}{6}\n$$\n```\n",
    "fonts-and-cjk": "$$\n\\mathbb{R},\\ \\mathcal{F},\\ \\mathfrak{g},\\ \\mathsf{T},\\ \\mathtt{0x1},\\ \\mathbf{v},\\ \\text{中文说明}\n$$\n",
    "color": "$$\n\\color{#d1242f}{a} + \\textcolor{blue}{b} + \\colorbox{#fff3cd}{$c$}\n$$\n",
    "dollar-disambig": "价格 $5 和 $10，变量 echo ${VAR} and ${HOME}，以及真正公式 $x+1$。\n",
    "err-unknown": "$$\n\\unknowncommand{x}\n$$\n",
}


def probe_candidates():
    info = {}
    for cmd in ("pkg-config", "dpkg-query"):
        info[cmd] = bool(shutil.which(cmd))
    if shutil.which("pkg-config"):
        out = subprocess.run(["pkg-config", "--list-all"], capture_output=True, text=True).stdout
        info["pkg_config_math_hits"] = [
            line.strip() for line in out.splitlines()
            if any(k in line.lower() for k in ("microtex", "clatex", "latex", "lasem", "mathml", "katex"))
        ]
    third_party = sorted(p.name for p in Path("third_party").iterdir())
    info["third_party_entries"] = third_party
    katex_dir = Path("third_party/vnote-web/katex")
    info["katex_js_bytes"] = (katex_dir / "katex.min.js").stat().st_size
    info["katex_css_bytes"] = (katex_dir / "katex.min.css").stat().st_size
    info["katex_font_files"] = len(list((katex_dir / "fonts").iterdir()))
    return info


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"

    candidates = probe_candidates()
    (root / "candidates.json").write_text(json.dumps(candidates, ensure_ascii=False, indent=2))
    print("candidates:", json.dumps(candidates, ensure_ascii=False), flush=True)

    for backend, mode in (("web", "article-filter-web"), ("native", "article-filter")):
        folder = root / backend
        folder.mkdir()
        src_dir = folder / "samples"
        src_dir.mkdir()
        for name, src in SAMPLES.items():
            (src_dir / f"{name}.md").write_text(src, encoding="utf-8")
        data = json.loads(launch(binary, src_dir, mode))
        (folder / "output.json").write_text(json.dumps(data, ensure_ascii=False, indent=2))
        for filename, sample in sorted(data.items()):
            name = filename[:-3]
            s = sample["strict"]
            l = sample["loose"]
            imgs = []
            if s["ok"]:
                el = ElementTree.fromstring(s["output"])
                for idx, img in enumerate(n for n in el.iter() if n.tag.endswith("img")):
                    lw = img.get("width")
                    lh = img.get("height")
                    cls = img.get("class")
                    png = base64.b64decode(img.get("src").split(",")[1])
                    im = Image.open(BytesIO(png))
                    imgs.append({"class": cls, "logical": [lw, lh], "pixel": list(im.size)})
                    (folder / f"{name}-{idx}.png").write_bytes(png)
            print(f"{backend}\t{name}\tstrict(ok={s['ok']},page={s['page']})\tloose(ok={l['ok']},page={l['page']})\timgs={imgs}", flush=True)
            if backend == "web":
                assert s["page"] is True and l["page"] is True, (backend, name, s["page"], l["page"])
            else:
                assert s["page"] is False and l["page"] is False, (backend, name, s["page"], l["page"])
            if name == "err-unknown":
                assert not s["ok"] and not l["ok"] and "KaTeX" in s["output"], (backend, name, s["output"], l["output"])
            else:
                assert s["ok"] and l["ok"] and imgs, (backend, name)
