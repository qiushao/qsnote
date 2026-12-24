"""Exercise Markmap and Mermaid card caching, zoom, and per-card fallback."""
import argparse
from pathlib import Path
import subprocess

from markmap_export import compare_images
from mermaid_flow_export import check_pixels
from run import launch_environment
from wavedrom_cards import parse_sizes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--web", action="store_true", help="Expect the pre-migration binary")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--forks", action="store_true", help="Test Mermaid forks")
    group.add_argument("--mermaid", action="store_true", help="Test Mermaid flowcharts instead of Markmap")
    parser.add_argument("--compare", type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    env = launch_environment(root)
    env["QT_QPA_PLATFORM"] = args.platform
    mode = "mermaid-flow-cards" if args.mermaid else "markmap-cards"
    if args.forks:
        mode = "mermaid-fork-cards"
    with (root / "stdout.log").open("w") as out, (root / "stderr.log").open("w") as err:
        subprocess.run([binary, mode] + (["web"] if args.web else []),
                       cwd=root, env=env, check=True, timeout=90, stdout=out, stderr=err)
    output = (root / "stdout.log").read_text()
    print(output.strip())
    sizes = parse_sizes(output)
    if not (args.web or args.forks or args.mermaid):
        assert sizes.pop("mindmap") == sizes["project"]
    assert len(sizes) == (9 if args.forks else 8 if args.mermaid else 7)
    if args.mermaid:
        assert "Parse error" in (root / "stderr.log").read_text()
    if args.compare:
        compare = check_pixels if args.mermaid or args.forks else compare_images
        expected = parse_sizes((args.compare / "stdout.log").read_text())
        for name, size in expected.items():
            assert sizes[name] == size, (name, sizes[name], size)
            if name != "error":
                compare(args.compare / f"{name}.png", root / f"{name}.png")
