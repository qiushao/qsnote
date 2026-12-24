"""Check Mermaid chain and fork reading geometry, label search, PNG actions and fallback."""
import argparse
from pathlib import Path
import subprocess

from PIL import Image, ImageChops
from mermaid_flow_export import check_pixels
from mermaid_gantt_export import check_gantt_pixels
from mermaid_pie_export import check_pie_pixels
from mermaid_xychart_export import check_xychart_pixels
from run import launch_environment


PNG_PREFIXES = ("", "down-", "fork-", "three-", "join-", "cycle-", "decision-", "retry-", "wrapped-", "labels-", "sequence-", "classdiag-", "gantt-", "pie-", "xychart-")


def run(folder, backend):
    folder.mkdir(parents=True)
    env = launch_environment(folder)
    env["QT_QPA_PLATFORM"] = args.platform
    binary = args.build.resolve() / "src/qsnote_perf"
    with (folder / "stdout.txt").open("w") as out, (folder / "stderr.log").open("w") as err:
        subprocess.run([binary, "reading-mermaid-flow", backend], cwd=folder, env=env,
                       stdout=out, stderr=err, check=True, timeout=90)
    text = (folder / "stdout.txt").read_text()
    print(backend, text, flush=True)
    for prefix in PNG_PREFIXES:
        copied = Image.open(folder / (prefix + "copied.png")).convert("RGBA")
        saved = Image.open(folder / (prefix + "saved.png")).convert("RGBA")
        print(backend, prefix + "PNG", copied.size, flush=True)
        assert copied.size == saved.size and copied.getbbox() and copied.tobytes() == saved.tobytes()
    rows = {row.split()[0]: list(map(float, row.split()[1:])) for row in text.splitlines()}
    for before, after in (("multi", "found"), ("forks", "fork-found"), ("decision", "decision-found"), ("retry", "retry-found"), ("wrapped", "wrapped-found"), ("labels", "labels-found"), ("sequence", "sequence-found"), ("classdiag", "classdiag-found"), ("gantt", "gantt-found"), ("pie", "pie-found"), ("xychart", "xychart-found")):
        original, selected = (Image.open(folder / (name + ".png")).convert("RGB") for name in (before, after))
        match = ImageChops.difference(original, selected).getbbox()
        # Edge labels have a translucent gray backdrop under the selection.
        color = (4, 96, 209) if before in ("sequence", "pie") else (21, 113, 226) if before in ("decision", "retry") else (27, 121, 248) if before == "gantt" else (51, 143, 255) if before == "xychart" else (47, 139, 255)
        assert match and color in selected.crop(match).getdata()
        rows[after + "-highlight"] = [v * 320 / original.width for v in match]
        print(backend, after, match, flush=True)
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--only", choices=("web", "native"))
    args = parser.parse_args()
    root = args.output.resolve()
    results = {b: run(root / b, b) for b in ([args.only] if args.only else ["web", "native"])}
    if not args.only:
        for name, web in results["web"].items():
            native = results["native"][name]
            for a, b in zip(web, native):
                assert abs(a - b) <= 1, (name, web, native)
        for prefix in PNG_PREFIXES:
            name = prefix + "saved.png"
            web, native = (root / backend / name for backend in ("web", "native"))
            assert Image.open(web).size == Image.open(native).size
            (check_gantt_pixels if prefix == "gantt-" else check_pie_pixels if prefix == "pie-" else check_xychart_pixels if prefix == "xychart-" else check_pixels)(web, native)
