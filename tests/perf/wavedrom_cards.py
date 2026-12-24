"""Verify `wave` / `wavedrom` in-place cards (groups/head/foot, edges/tspan, reg bitfield, multi-card, zoom, cache, JSON error + recovery)."""
import argparse
from pathlib import Path
import subprocess

from PIL import Image

from run import launch_environment


def parse_sizes(text):
    sizes = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 4 and parts[2] == "logical" and "x" in parts[3]:
            pw, ph = map(int, parts[1].split("x"))
            lw, lh = map(int, parts[3].split("x"))
            sizes[parts[0]] = ((pw, ph), (lw, lh))
    return sizes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--web", action="store_true")
    parser.add_argument("--compare", type=Path, help="Optional Web baseline directory to compare dimensions against")
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    env = launch_environment(root)
    env["QT_QPA_PLATFORM"] = args.platform
    binary = args.build.resolve() / "src/qsnote_perf"
    cmd = [binary, "wavedrom-cards"] + (["web"] if args.web else [])
    with (root / "stdout.log").open("w") as out, (root / "stderr.log").open("w") as err:
        subprocess.run(cmd, cwd=root, env=env, stdout=out, stderr=err, timeout=90, check=True)
    stdout = (root / "stdout.log").read_text()
    stderr = (root / "stderr.log").read_text()
    print(stdout.strip(), flush=True)
    assert "unterminated object" in stderr or "Unexpected token" in stderr or "JSON" in stderr, stderr
    names = ("basic", "zoom", "recovered", "groups", "edges", "reg", "multi-0", "multi-1")
    for name in names:
        with Image.open(root / f"{name}.png") as im:
            assert im.width > 100 and im.height > 40, (name, im.size)
    if args.compare:
        web_sizes = parse_sizes((args.compare / "stdout.log").read_text())
        nat_sizes = parse_sizes(stdout)
        for name in names:
            (wpw, wph), (wlw, wlh) = web_sizes[name]
            (npw, nph), (nlw, nlh) = nat_sizes[name]
            assert abs(wlw - nlw) <= 1 and abs(wlh - nlh) <= 1, (name, (wlw, wlh), (nlw, nlh))
            assert abs(wpw - npw) <= 2 and abs(wph - nph) <= 2, (name, (wpw, wph), (npw, nph))
