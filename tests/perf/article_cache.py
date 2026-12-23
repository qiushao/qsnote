"""Exercise one cache file across changes in the renderer, strict mode and style."""
import json
from pathlib import Path
import tempfile

from run import launch


with tempfile.TemporaryDirectory(prefix="qsnote-cache-") as home:
    root = Path(home)
    legacy = Path(__file__).parent / "results/D05-c757deb-linux/legacy.bin"
    (root / "legacy.bin").write_bytes(legacy.read_bytes())
    results = json.loads(launch(Path("build-perf/src/qsnote_perf").resolve(), root, "article-cache"))
    log, = root.rglob("cache-test-*.log")
    lines = log.read_text().splitlines()
    print(json.dumps({"runs": results, "log": lines}, ensure_ascii=False, indent=2), flush=True)
    assert [sample["ok"] for sample in results[:4]] == [True, False, True, False]
    assert len(results) == 24 and all(r["ok"] for r in results[4:])
    assert all("native-marker" not in r["output"] for r in results)
    decisions = ["hit" if "Cache hit:" in line else "miss" for line in lines if "Cache hit:" in line or "Cache miss;" in line]
    assert [i for i, decision in enumerate(decisions) if decision == "hit"] == [2, 5, 7, 11, 23], decisions
    assert len(decisions) == len(results)
