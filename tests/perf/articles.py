"""Compare the bundled cmark parser with the article export DOM in a fresh profile."""
import argparse
import json
from pathlib import Path
import tempfile
from xml.etree import ElementTree

from run import launch


COMMON = """# 标题😀

中文😀\t[链接](note.md#abc) 和 **强调** 及 `a b`。

> 引用

1. 一
2. 二

- item

![图](icon.png)

~~~text
  code\t😀
~~~

\tindented

| 列一 | 列二 |
| :--- | ---: |
| 中 | 😀 |
"""

SAMPLES = {"lf": COMMON, "crlf": COMMON.replace("\n", "\r\n"),
           "continuation": "- 文字\n\t[链接](a.md)\n", "automatic": "https://example.org www.example.org\n"}


def run(binary, samples):
    with tempfile.TemporaryDirectory(prefix="qsnote-articles-") as home:
        root = Path(home)
        for name, text in samples.items():
            (root / f"{name}.md").write_bytes(text.encode())
        return json.loads(launch(binary.resolve(), root, "article-probe"))


def dom(result):
    root = ElementTree.fromstring(result["web"])
    for elem in root.iter():
        elem.tag = elem.tag.split("}")[-1]
    return root


def check_common(result, source):
    root = dom(result)
    nodes = result["cmark"]

    def select(kind):
        return [node for node in nodes if node["type"] == kind]

    for kind, text in [("heading", "# 标题😀"), ("block_quote", "> 引用"), ("strong", "**强调**"),
                       ("link", "[链接](note.md#abc)"), ("code", "`a b`"), ("image", "![图](icon.png)"),
                       ("table", source[source.index("| 列一"):].rstrip())]:
        node, = select(kind)
        start = len(source[:source.index(text)].encode("utf-16-le")) // 2
        assert node["range"] == [start, start + len(text.encode("utf-16-le")) // 2] and node["slice"] == text
    assert select("paragraph")[0]["slice"] == source.splitlines()[2]
    assert root.findtext("h1") == select("text")[0]["literal"] == "标题😀"
    assert root.findtext("p/strong") == "强调" and root.findtext("p/code") == "a b"
    assert root.findtext("blockquote/p") == "引用"
    assert len(select("list")) == 2 and len(select("item")) == 3
    assert [el.text for el in root.findall("ol/li")] == ["一", "二"] and root.findtext("ul/li") == "item"
    for kind, tag, attr in [("link", "p/a", "href"), ("image", "figure/img", "src")]:
        node, = select(kind)
        assert root.find(tag).get(attr) == node["url"] == node["destination"]
    assert root.findtext("figure/figcaption") == "图"
    assert [e.text for e in root.findall(".//pre/code")] == [n["literal"] for n in select("code_block")] == [
        "  code\t😀\n", "indented\n"]
    assert len(select("table_row")) == 3
    cells = [n["slice"].strip() for n in select("table_cell")]
    assert cells == ["列一", "列二", ":---", "---:", "中", "😀"]
    assert [e.text for e in root.findall(".//th") + root.findall(".//td")] == cells[:2] + cells[4:]
    assert [e.get("style") for e in root.findall(".//td")] == ["text-align:left", "text-align:right"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    results = run(parser.parse_args().build / "src/qsnote_perf", SAMPLES)
    print(json.dumps({"inputs": SAMPLES, "results": results}, ensure_ascii=False, indent=2), flush=True)
    for name in ("lf", "crlf"):
        check_common(results[name + ".md"], SAMPLES[name])
    continuation = results["continuation.md"]
    link, = [n for n in continuation["cmark"] if n["type"] == "link"]
    assert link["url"] == dom(continuation).find("ul/li/a").get("href") == "a.md"
    automatic = results["automatic.md"]
    assert [a.get("href") for a in dom(automatic).iter("a")] == ["https://example.org"]
