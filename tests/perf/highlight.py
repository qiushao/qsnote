"""Compare editor formatting and long fence input with Prism and KSyntax."""
import argparse
import json
from pathlib import Path
import shutil
from statistics import median
import tempfile

from PIL import Image, ImageChops
from run import launch


def compare(output, theme):
    print(theme, flush=True)
    output.mkdir(parents=True)
    python = 'def f(x):\n    """first\n    last"""\n    return x + 1'
    sources = {
        "cpp": "int value = 42; /* first\n  last */ return value;",
        "python": python,
        "py": python,
        "pyplot": python,
        "bash": '#!/bin/bash\nname="hello"\necho "$name"',
        "js": "const n = 42;\nconsole.log(`value: ${n}`);",
        "unknown": "int value = 42;",
        "indent": "  int x = 1;\n  \treturn x;",
        "unmarked": "int value = 42;",
        **{name: "int value = 42; // 文字 <&>" for name in ("plain", "plaintext", "text", "txt")},
    }
    results = {}
    for mode in (("prism", "native") if theme == "light" else ("native", "prism")):
        target = output / mode
        target.mkdir()
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            root = Path(home)
            for name, code in sources.items():
                lang = {"unmarked": "", "unknown": "no-such-language", "indent": "cpp"}.get(name, name)
                fence = ("  " if name == "indent" else "") + "```"
                (root / f"{name}.md").write_text(f"{fence}{lang}\n{code}\n{fence}\n", encoding="utf-8")
            raw = launch(Path("build-perf/src/qsnote_perf").resolve(), root, "highlight", mode, theme)
            (target / "data.json").write_text(raw, encoding="utf-8")
            for path in root.glob("*.md*"):
                shutil.copyfile(path, target / path.name)
        result = results[mode] = json.loads(raw)
        print(result["backend"], "pages", result["pages"])
        for metric, series in zip(("paint", "paint+highlight"), zip(*result["timings"])):
            print(metric, len(series), "median/P95/max ms", median(series), sorted(series)[28], max(series))
    for name in sources:
        path = name + ".md"
        a, b = (result["formats"][path] for result in results.values())
        assert len(a) == len(b) == len(sources[name].splitlines()) + 3
        changed = [i for i, (x, y) in enumerate(zip(a, b)) if x != y]
        with Image.open(output / "prism" / (path + ".png")) as left, Image.open(output / "native" / (path + ".png")) as right:
            assert left.size == right.size
            box = ImageChops.difference(left.convert("RGB"), right.convert("RGB")).getbbox()
        print(name, "changed lines (zero-based)", changed, "pixel bounds", box)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    destination = parser.parse_args().output
    for backend in ("prism", "native"):
        with tempfile.TemporaryDirectory(prefix="qsnote-perf-") as home:
            print(launch(Path("build-perf/src/qsnote_perf").resolve(), Path(home), "highlight-transition", backend), end="")
    for theme in ("light", "dark"):
        compare(destination / theme, theme)
