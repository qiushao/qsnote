"""Compare `function-plot` interactive reading across WebEngine (function-plot.js + json5 + plot.js) and native ReadingView (FunctionPlotRenderer)."""
import argparse
from pathlib import Path
import subprocess

from PIL import Image

from run import launch_environment


def run_backend(root, binary, backend, platform):
    folder = root / backend
    folder.mkdir(parents=True)
    env = launch_environment(folder)
    env["QT_QPA_PLATFORM"] = platform
    with (folder / "stdout.txt").open("w") as out, (folder / "stderr.log").open("w") as err:
        subprocess.run([binary, "reading-function-plot", backend], cwd=folder, env=env, stdout=out, stderr=err, timeout=90, check=True)
    return (folder / "stdout.txt").read_text(), folder


def parse_map(output, prefix):
    rows = {}
    for line in output.splitlines():
        parts = line.split()
        if parts and parts[0] == prefix:
            key = parts[1] if len(parts) == 6 else prefix
            rows[key] = [float(x) for x in parts[-4:]]
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--only", choices=("web", "native"))
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    backends = [args.only] if args.only else ["web", "native"]
    outputs = {}
    folders = {}
    for backend in backends:
        outputs[backend], folders[backend] = run_backend(root, binary, backend, args.platform)
        print(f"=== {backend} ===", flush=True)
        print(outputs[backend], end="", flush=True)

    if "web" in outputs and "native" in outputs:
        for prefix in ("basic", "interactive"):
            wrect = parse_map(outputs["web"], prefix)[prefix]
            nrect = parse_map(outputs["native"], prefix)[prefix]
            for a, b in zip(wrect, nrect):
                assert abs(a - b) <= 1.0, (prefix, wrect, nrect)
        for name in ("copied.png", "saved-basic.png", "saved-interactive.png"):
            with Image.open(folders["web"] / name) as wim, Image.open(folders["native"] / name) as nim:
                assert wim.size == nim.size, (name, wim.size, nim.size)
        for prefix in ("err-dark", "err-light"):
            werr, nerr = parse_map(outputs["web"], prefix), parse_map(outputs["native"], prefix)
            for tag in ("PRE", "P"):
                for a, b in zip(werr[tag], nerr[tag]):
                    assert abs(a - b) <= 1.0, (prefix, tag, werr[tag], nerr[tag])
        assert "static-wheel-scrolled OK" in outputs["native"], outputs["native"]
        assert "interactive-controls OK" in outputs["native"], outputs["native"]
        assert "mixed fallback OK" in outputs["native"], outputs["native"]
