"""Compare Graphviz interactive reading across WebEngine (Viz.js), native ReadingView (dot + QSvgRenderer), and no-dot fallback."""
import argparse
from pathlib import Path
import shutil
import subprocess

from PIL import Image

from run import launch_environment


def run_backend(root, binary, backend, platform, dot_path):
    folder = root / backend
    folder.mkdir(parents=True)
    env = launch_environment(folder)
    env["QT_QPA_PLATFORM"] = platform
    if backend == "native":
        wrap = folder / "wrap/dot"
        wrap.parent.mkdir()
        wrap.write_text(f"#!/bin/sh\necho call >> {folder / 'dot.log'}\nexec {dot_path} \"$@\"\n")
        wrap.chmod(0o755)
        slow = folder / "slow/dot"
        slow.parent.mkdir()
        slow.write_text(f"#!/bin/sh\necho $$ > {folder / 'process.pid'}\nexec sleep 60\n")
        slow.chmod(0o755)
        env["PATH"] = f"{wrap.parent}:{env.get('PATH', '')}"
    elif backend == "nodot":
        env["PATH"] = ""

    with (folder / "stdout.txt").open("w") as out, (folder / "stderr.log").open("w") as err:
        subprocess.run([binary, "reading-graphviz", backend], cwd=folder, env=env, stdout=out, stderr=err, timeout=120, check=True)

    stderr = (folder / "stderr.log").read_text()
    assert "QProcess: Destroyed while process" not in stderr, (backend, stderr)

    # Verify saved 2x PNG dimensions and opaque vs transparent corners.
    with Image.open(folder / "saved-opaque.png") as opaque, Image.open(folder / "copied.png") as copied:
        assert opaque.size == (124, 232) and copied.size == (124, 232), (backend, opaque.size, copied.size)
        assert opaque.convert("RGBA").getpixel((4, 4))[3] == 255
    with Image.open(folder / "saved-transparent.png") as trans:
        assert trans.size == (124, 232), (backend, trans.size)
        assert trans.convert("RGBA").getpixel((4, 4))[3] == 0
    return (folder / "stdout.txt").read_text()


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
    parser.add_argument("--only", choices=("web", "native", "nodot"))
    args = parser.parse_args()
    dot_path = shutil.which("dot")
    assert dot_path, "dot not found in PATH"
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    backends = [args.only] if args.only else ["web", "native", "nodot"]
    outputs = {}
    for backend in backends:
        outputs[backend] = run_backend(root, binary, backend, args.platform, dot_path)
        print(f"=== {backend} ===", flush=True)
        print(outputs[backend], end="", flush=True)

    if "web" in outputs and "native" in outputs:
        for prefix in ("base",):
            wmap, nmap = parse_map(outputs["web"], prefix), parse_map(outputs["native"], prefix)
            assert wmap.keys() == nmap.keys() and wmap, (prefix, wmap, nmap)
            for k in wmap:
                for a, b in zip(wmap[k], nmap[k]):
                    assert abs(a - b) <= 1.0, (prefix, k, wmap[k], nmap[k])
        # Exact geometric engines must stay within 1 px; text-metric engines within tight tolerance.
        weng, neng = parse_map(outputs["web"], "engine"), parse_map(outputs["native"], "engine")
        for k in ("neato", "twopi", "circo", "fdp", "osage", "patchwork"):
            for a, b in zip(weng[k], neng[k]):
                assert abs(a - b) <= 1.0, ("engine", k, weng[k], neng[k])
        for k in ("dot", "chinese", "html", "record"):
            ww, wh = weng[k][2], weng[k][3]
            nw, nh = neng[k][2], neng[k][3]
            assert abs(ww - nw) <= max(24, ww * 0.25) and abs(wh - nh) <= max(24, wh * 0.25), ("engine", k, weng[k], neng[k])
        assert "sfdp" in neng, neng
        wnar, nnar = parse_map(outputs["web"], "narrow")["narrow"], parse_map(outputs["native"], "narrow")["narrow"]
        assert abs(wnar[0] - nnar[0]) <= 1.0 and abs(wnar[2] - nnar[2]) <= 1.0, ("narrow", wnar, nnar)
        # Error <pre> box and <p> top position (note: error text length differs slightly between Viz.js and dot, so compare PRE box & P top/x).
        for prefix in ("err-dark", "err-light"):
            werr, nerr = parse_map(outputs["web"], prefix), parse_map(outputs["native"], prefix)
            assert "PRE" in werr and "PRE" in nerr and "P" in werr and "P" in nerr, (prefix, werr, nerr)
            for a, b in zip(werr["PRE"], nerr["PRE"]):
                assert abs(a - b) <= 1.0, (prefix, "PRE", werr["PRE"], nerr["PRE"])
            assert abs(werr["P"][0] - nerr["P"][0]) <= 1.0 and abs(werr["P"][1] - nerr["P"][1]) <= 1.0, (prefix, "P", werr["P"], nerr["P"])
        assert "calls dup 1 mixed 0" in outputs["native"], outputs["native"]

    if "web" in outputs and "nodot" in outputs:
        wbase, ndbase = parse_map(outputs["web"], "base"), parse_map(outputs["nodot"], "base")
        assert wbase == ndbase, (wbase, ndbase)
