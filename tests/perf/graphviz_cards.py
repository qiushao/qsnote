"""Verify Graphviz in-place cards (all 9 engines, transparent bg, zoom, cache, error, cancel, 30 s timeout, and no-dot Viz.js fallback)."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess

from PIL import Image

from run import launch_environment


def parse_lines(text):
    sizes = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 4 and parts[2] == "logical" and "x" in parts[3]:
            w, h = map(int, parts[3].split("x"))
            sizes[parts[0]] = (w, h)
    return sizes


def run_mode(root, binary, platform, mode, dot_path):
    sub = root / mode
    sub.mkdir(parents=True)
    env = launch_environment(sub)
    env["QT_QPA_PLATFORM"] = platform
    if mode == "native":
        wrap = sub / "wrap/dot"
        wrap.parent.mkdir()
        wrap.write_text(f"#!/bin/sh\necho call >> {sub / 'dot.log'}\nexec {dot_path} \"$@\"\n")
        wrap.chmod(0o755)
        slow = sub / "slow/dot"
        slow.parent.mkdir()
        slow.write_text(f"#!/bin/sh\necho $$ > {sub / 'process.pid'}\nexec sleep 60\n")
        slow.chmod(0o755)
        env["PATH"] = f"{wrap.parent}:{env.get('PATH', '')}"
    else:
        env["PATH"] = ""

    with (sub / "stdout.log").open("w") as out, (sub / "stderr.log").open("w") as err:
        subprocess.run([binary, "graphviz-cards", mode], cwd=sub, env=env, stdout=out, stderr=err, timeout=120, check=True)

    stdout = (sub / "stdout.log").read_text()
    stderr = (sub / "stderr.log").read_text()
    print(f"=== {mode} ===", flush=True)
    print(stdout.strip(), flush=True)
    assert "QProcess: Destroyed while process" not in stderr, (mode, stderr)
    if mode == "native":
        assert "Graphviz 渲染失败" in stderr and "syntax error in line 2" in stderr, stderr
        assert "Graphviz 渲染超时" in stderr, stderr
    else:
        assert "未找到 Graphviz" in stderr, stderr

    # Check transparent background vs opaque cards.
    for name in ("dot", "graphviz", "neato", "twopi", "circo", "fdp", "osage", "patchwork", "transparent", "chinese", "html", "record"):
        with Image.open(sub / f"{name}.png") as im:
            alpha = im.convert("RGBA").getpixel((4, 4))[3]
            if name == "transparent":
                assert alpha == 0, (mode, name, alpha)
            else:
                assert alpha == 255, (mode, name, alpha)
    if mode == "native":
        with Image.open(sub / "sfdp.png") as im:
            assert im.convert("RGBA").getpixel((4, 4))[3] == 255
    return parse_lines(stdout)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--only", choices=("native", "nodot"))
    args = parser.parse_args()
    dot_path = shutil.which("dot")
    assert dot_path, "dot not found in PATH"
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    modes = [args.only] if args.only else ["native", "nodot"]
    results = {m: run_mode(root, binary, args.platform, m, dot_path) for m in modes}
    if "native" in results and "nodot" in results:
        for name in ("dot", "graphviz", "neato", "twopi", "circo", "fdp", "osage", "patchwork", "transparent", "chinese", "html", "record"):
            (nw, nh), (ww, wh) = results["native"][name], results["nodot"][name]
            assert abs(ww - nw) <= max(16, int(ww * 0.25)) and abs(wh - nh) <= max(16, int(wh * 0.25)), (name, (nw, nh), (ww, wh))
