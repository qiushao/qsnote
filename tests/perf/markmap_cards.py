"""Exercise Markmap and Mermaid card caching, zoom, and per-card fallback."""
import argparse
from pathlib import Path
import subprocess

from markmap_export import compare_images
from mermaid_flow_export import check_pixels
from mermaid_gantt_export import check_gantt_pixels
from mermaid_pie_export import check_pie_pixels
from mermaid_xychart_export import check_xychart_pixels
from run import launch_environment
from wavedrom_cards import parse_sizes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    parser.add_argument("--web", action="store_true", help="Expect the pre-migration binary")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--rich", action="store_true", help="Test styled Markmap nodes")
    group.add_argument("--cards-theme", action="store_true", help="Test the Markmap cards theme")
    group.add_argument("--xychart", action="store_true", help="Test Mermaid xychart diagrams")
    group.add_argument("--pie", action="store_true", help="Test Mermaid pie charts")
    group.add_argument("--gantt", action="store_true", help="Test Mermaid gantt charts")
    group.add_argument("--class-diagram", action="store_true", help="Test Mermaid class diagrams")
    group.add_argument("--sequence", action="store_true", help="Test Mermaid sequence diagrams")
    group.add_argument("--labels", action="store_true", help="Test Mermaid bold and italic labels")
    group.add_argument("--wrapped", action="store_true", help="Test Mermaid wrapped rectangular labels")
    group.add_argument("--retry", action="store_true", help="Test Mermaid retry loops")
    group.add_argument("--decisions", action="store_true", help="Test Mermaid decision nodes and edge labels")
    group.add_argument("--cycles", action="store_true", help="Test Mermaid two-node cycles")
    group.add_argument("--forks", action="store_true", help="Test Mermaid forks")
    group.add_argument("--mermaid", action="store_true", help="Test Mermaid flowcharts instead of Markmap")
    parser.add_argument("--compare", type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    binary = args.build.resolve() / "src/qsnote_perf"
    env = launch_environment(root)
    env["QT_QPA_PLATFORM"] = args.platform
    if args.rich:
        mode, records = "markmap-rich-cards", 5
    elif args.cards_theme:
        mode, records = "markmap-theme-cards", 4
    elif args.xychart:
        mode, records = "mermaid-xychart-cards", 6
    elif args.pie:
        mode, records = "mermaid-pie-cards", 6
    elif args.gantt:
        mode, records = "mermaid-gantt-cards", 6
    elif args.class_diagram:
        mode, records = "mermaid-class-cards", 6
    elif args.sequence:
        mode, records = "mermaid-sequence-cards", 6
    elif args.labels:
        mode, records = "mermaid-labels-cards", 6
    elif args.wrapped:
        mode, records = "mermaid-wrapped-cards", 6
    elif args.retry:
        mode, records = "mermaid-retry-cards", 6
    elif args.decisions:
        mode, records = "mermaid-decision-cards", 6
    elif args.cycles:
        mode, records = "mermaid-cycle-cards", 6
    elif args.forks:
        mode, records = "mermaid-fork-cards", 9
    elif args.mermaid:
        mode, records = "mermaid-flow-cards", 8
    else:
        mode, records = "markmap-cards", 8
    with (root / "stdout.log").open("w") as out, (root / "stderr.log").open("w") as err:
        subprocess.run([binary, mode] + (["web"] if args.web else []),
                       cwd=root, env=env, check=True, timeout=90, stdout=out, stderr=err)
    output = (root / "stdout.log").read_text()
    print(output.strip())
    sizes = parse_sizes(output)
    if mode == "markmap-cards" and not args.web:
        assert sizes.pop("mindmap") == sizes["project"]
    assert len(sizes) == records
    if args.mermaid and args.web:
        assert "Parse error" in (root / "stderr.log").read_text()
    if args.compare:
        compare = (compare_images if mode.startswith("markmap-")
                   else check_gantt_pixels if mode == "mermaid-gantt-cards"
                   else check_pie_pixels if mode == "mermaid-pie-cards"
                   else check_xychart_pixels if mode == "mermaid-xychart-cards"
                   else check_pixels)
        expected = parse_sizes((args.compare / "stdout.log").read_text())
        for name, size in expected.items():
            assert sizes[name] == size, (name, sizes[name], size)
            if name != "error":
                compare(args.compare / f"{name}.png", root / f"{name}.png")
