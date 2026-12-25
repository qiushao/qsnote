"""Verify the production --render-docs entry point in an isolated notebook."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from run import launch_environment


with tempfile.TemporaryDirectory(prefix="qsnote-docs-") as home:
    root = Path(home)
    items = []
    for name, text in {
        "plain": "# Heading\n\n[link](#heading)\n\n![icon](icon.png)\n\n- [x] task\n",
        "graph": "```dot\ndigraph { a -> b }\n```\n",
        "fallback": "```mermaid\nnot a diagram\n```\n",
        "invalid": r"$$\unknowncommand{x}$$",
    }.items():
        source = root / f"{name}.md"
        source.write_text(text)
        items.append(dict(id=name, input=str(source), output=str(root / f"{name}.html")))

    manifest = root / "manifest.json"
    css = root / "article.css"
    for expected in (0, 1):
        manifest.write_text(json.dumps(dict(notebookRoot=home, stylesheetOut=str(css),
                                            items=items if expected else items[:-1])))
        result = subprocess.run([sys.argv[1], "--render-docs", manifest], cwd=root, env=launch_environment(root),
                                stderr=subprocess.PIPE, text=True, timeout=120)
        print(result.returncode, result.stderr, flush=True)
        assert result.returncode == expected
    plain = (root / "plain.html").read_text()
    assert all(s in plain for s in ('id="heading"', 'href="#heading"', 'src="icon.png"', 'disabled', 'checked'))
    assert ".qsnote-article" in css.read_text() and '@import url("highlight.css")' not in css.read_text()
    assert "data:image/png;base64," in (root / "graph.html").read_text()
    fallback = (root / "fallback.html").read_text()
    assert 'class="render-error"' in fallback and "not a diagram" in fallback
    assert "Failed to render" in result.stderr and "invalid.md" in result.stderr and "KaTeX" in result.stderr
    assert not (root / "invalid.html").exists()
    log, = root.rglob("docs-*.log")
    text = log.read_text()
    print(text)
    assert text.count("Rendering native article") == 4
    assert "Loading renderer resources" not in text
    assert all(f"Cache hit: {name}\n" in text for name in ("plain", "graph", "fallback"))
