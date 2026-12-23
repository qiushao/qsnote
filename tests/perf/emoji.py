"""Compare every isolated shortcode and shortcut with the Web export."""
import json
from pathlib import Path

from articles import EMOJI, run, dom


codes = list(EMOJI)
samples = {str(i): "emoji " + "\n\nemoji ".join(codes[i:i + 40]) for i in range(0, len(codes), 40)}
results = run(Path("build-perf/src/qsnote_perf"), samples)
print(json.dumps({"inputs": samples, "results": results}, ensure_ascii=False))
for name in samples:
    sample = results[name + ".md"]
    expected = [EMOJI[key] for key in codes[int(name):int(name) + 40]]
    assert [el.text for el in dom(sample)] == ["emoji " + glyph for glyph in expected]
    assert [n["text"] for n in sample["parsed"]["nodes"] if n.get("emoji")] == expected, name
