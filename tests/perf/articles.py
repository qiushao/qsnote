"""Compare the bundled cmark parser with the article export DOM in a fresh profile."""
import argparse
import json
from pathlib import Path
import tempfile
from urllib.parse import unquote
from xml.etree import ElementTree

from run import launch

EMOJI = json.loads((Path(__file__).resolve().parents[2] / "src/resources/emoji.json").read_text())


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


SAMPLES.update({"cross": """[[toc]]

# Hello **中** `X`

[前往][tag] 和 ![图][asset] [^b] [^a] [^b] ^[行内]

## Hello 中 X

# Hello 中 X

[tag]: /doc?q=1 "标题"
[asset]: icon.png

[^a]: 第一段 **加粗**
[^b]: 第二段
""", "missing": "# A\n\n[普通][missing] 和 [^none]\n",
                 "ids": "# X\n\n## x-1\n\n# X\n\n# 中文！  A\n"})


SAMPLES.update({"task":"- [ ] 未完成\n- [x] 完成\n- [X] **完成**\n",
         "task-no":"[x] 段落\n\n- [x]紧邻\n- [y] 错误\n- `[x] literal`\n",
         "task-mix":"1. [ ] [链接](a.md)\n   - [x] 中文😀\n   - 普通\n2. [X]\t制表\n3. [x]  多空格\n"})


SAMPLES.update({"urls": "访问 https://example.org/a?q=1#x 和 http://qt.io, user@example.org ftp://example.org/a\n",
                "urls-no": "www.example.org example.org `https://qt.io` [https://qt.io](a.md) xhttps://qt.io\n",
                "urls-mix": "😀 (https://qt.io/abc). **https://example.org/** <https://qt.io> foo+bar@example.org\n"})


SAMPLES["script-title"] = "# H~2~O x^2^"

SAMPLES.update({"scripts": "H~2~O x^2^ ==重点==\n",
                "scripts-no": "x^a b^ H~a b~ == 空白 ==\n\n`x^2^ H~2~ ==mark==`\n",
                "scripts-mix": "😀 **x^2^** 和 ~~删除~~ ==a **粗** b== \\^不转义^ C~下~\n",
                "scripts-esc": "a^b\\ c^ d~e\\ f~\n"})


SAMPLES.update({"emoji": ":smile: :+1: :heart: :tada: :cn: :)\n",
                "emoji-no": ":not_an_emoji: :SMILE: `:smile:` http://qt.io/:smile:\n",
                "emoji-mix": "# A :smile: B\n\n🌱 **:wave:** x:smile:y :grinning: :-D\n"})


SAMPLES.update({"images": "![图注](icon.png =100x80)\n\n![**粗** 图](a.jpg =120x)\n\n![](b.png =x40)\n",
                "images-no": "![坏](icon.png =bad)\n\n`![图](a.png =20x20)`\n",
                "images-mix": "前 ![图](a.png =50%x) 后\n\n![图](icon.png \"标题\")\n\n![一](a.png) ![二](b.png)\n"})


SAMPLES.update({"inline-more": "引言 <!-- more --> 文字", "front-space": "---\n  title: A  \n\n---\nBody\n","front-open": "---\nno end\n","front": "---\ntitle: 示例\ntags: [a, b]\n---\n# 正文\n",
                "front-no": "段落\n\n---\ntitle: 普通文字\n---\n",
                "front-mix": "---\r\ntitle: 示例\r\n---\r\n摘要\r\n\r\n<!-- more -->\r\n\r\n后文\r\n",
                "more": "前文\n\n<!-- more -->\n\n后文\n",
                "more-no": "`<!-- more -->`\n\n<!--more-->\n\n~~~\n<!-- more -->\n~~~\n",
                "more-mix": "引言 <!-- more --> 文字\n\n<!-- more -->\n\n**正文**\n"})


SAMPLES["loose"] = "::: steps\n1. **★准备环境**\n\n   检查依赖。\n\n2. **下一步**\n\n   后文\n:::\n"

SAMPLES.update({"key": "::: steps\n1. **★重点**\n   说明\n2. **下一步**\n   更多\n:::\n", "nested": "::: alert-info\n~~~text\n:::\n~~~\n正文\n:::\n","alerts": "> [!NOTE]\n> 提示 **正文**\n\n::: alert-warning\n警告\n:::\n",
                "alerts-no": "> [!MISSING]\n> 普通引用\n\n> [!TIP] 同一行\n\n::: bad\n普通\n:::\n",
                "steps": "::: steps\n1. 甲\n2. 乙\n:::\n",
                "steps-no": "1. 独立\n2. 列表\n\n~~~\n::: steps\n1. 内容\n:::\n~~~\n",
                "containers": "::: alert-tip\n**小贴士**\n:::\n\n::: steps\n3. 一\n   - 子项\n4. 二\n:::\n\n> [!caution]\n> 注意\n"})


SAMPLES.update({"ordinary":"# 中英文 Notes\n\n## Notes\n\n## Notes\n\n普通 *斜体* **粗体** ~~删除~~ `字 面`\n下一行  \n硬换行\n\n> 引用\n\n---\n\n3. 三\n4. 四\n\n- [x] done\n- [ ] open\n\n[章节](Article%201.md#head-1)\n\n![图](icon.png =20x30)\n\n| A | B |\n|:-:|---|\n| 中 | 2 |\n\n```\n  a\tb\n\n next \n```\n","loose-list":"- [x] 已完成\n\n  更多\n\n- [ ] 待办\n","empty":"", "empty-code":"```\n```\n","footer":"# 章节\n\n\tcode  \n\n<!-- more -->\n\n后文"})


SAMPLES.update({"table-style":"| A | B |\n| --- | --- |\n| **粗体** and *italic* | `xy` |\n",
"table-blank":"a | b\n--|--\n1\n2|3|4\n",
"table-end":"| A | B |\n| --- | --- |\n",
"blockquote":"- > 段落\n  > \n  > 2\n- 第二个\n",
"image-link":"[![图](icon.png)](a.md)\n",
"image-mark":"前 ![**图**](icon.png) 后\n",
"title-image":"# Title ![图](a.png)\n",
"task-list":"- [x] 未完成\n  - [ ] 完成\n  - 普通\n",
"inline":"前 **强调** [链接](#id) \n",
"code":"```text\n\n \n```\n",
"nested-lists":"1. a\n   - b\n   - c\n2. d\n",
"headings":"# Same\n\n# same\n\n# same-1\n",
"ref":"链接 [说明][a]\n\n[a]: a.md \"说明\"\n",
"literal":"&amp; &lt; &gt; &nbsp;\n",
"tight":"- 开始\n\n- 末尾\n"})


def run(binary, samples, mode="article-probe"):
    with tempfile.TemporaryDirectory(prefix="qsnote-articles-") as home:
        root = Path(home)
        for name, text in samples.items():
            (root / f"{name}.md").write_bytes(text.encode())
        return json.loads(launch(binary.resolve(), root, mode))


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


def check_shared(result, source):
    root = dom(result)
    parsed = result["parsed"]
    nodes = parsed["nodes"]
    raw = source.encode("utf-16-le")
    for node in nodes:
        start, end = node["range"]
        if start < 0:
            continue
        assert 0 <= start <= end <= len(raw) // 2
        text = raw[start * 2:end * 2].decode("utf-16-le")
        assert not text.endswith("\r")
        if node.get("emoji"):
            assert EMOJI[text] == node["text"]
        elif node.get("text") in ("中", "😀", "列一", "列二", "链接"):
            assert text == node["text"], node
    headings = [nodes[i] for i in parsed["headings"]]
    assert [(n["level"], n["id"]) for n in headings] == [
        (int(e.tag[1]), e.get("id")) for e in root if e.tag in ("h1", "h2")]
    if root.find("nav") is not None:
        assert len(parsed["contents"]) == 1
        assert [(n["text"], "#" + n["id"]) for n in headings] == [
            (a.text, unquote(a.get("href"))) for a in root.findall("nav//a")]
    refs = [(n["id"], n["url"]) for n in nodes if "id" in n and "url" in n]
    assert refs == [(a.get("id"), a.get("href")) for a in root.findall(".//sup/a")]
    if refs:
        bodies = [nodes[nodes[i]["children"][0]] for i in parsed["footnotes"]]
        texts = [(body["text"] if "text" in body else nodes[body["children"][0]]["text"]).rstrip() for body in bodies]
        assert texts == [p.text.rstrip() for p in root.findall("section/ol/li/p")] == ["第二段", "第一段", "行内"]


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
    for name, source in SAMPLES.items():
        check_shared(results[name + ".md"], source)
    article = results["cross.md"]["parsed"]
    link, image = [article["nodes"][i] for i in article["resources"]]
    root = dom(results["cross.md"])
    assert link["url"] == root.find("p/a").get("href") and link["title"] == root.find("p/a").get("title")
    assert image["url"] == root.find("p/img").get("src")
    assert not results["missing.md"]["parsed"]["resources"]
    parsed = continuation["parsed"]
    start, end = parsed["nodes"][parsed["resources"][0]]["range"]
    assert SAMPLES["continuation"][start:end] == "[链接](a.md)"
    for name, states in [("task", [False, True, True]), ("task-no", []), ("task-mix", [False, True, True])]:
        sample = results[name + ".md"]
        tasks = [n for n in sample["parsed"]["nodes"] if "checked" in n]
        boxes = list(dom(sample).iter("input"))
        assert [n["checked"] for n in tasks] == ["checked" in b.attrib for b in boxes] == states
        assert all("disabled" in b.attrib for b in boxes)
        for task, box in zip(tasks, boxes):
            paragraph = sample["parsed"]["nodes"][task["children"][0]]
            text = sample["parsed"]["nodes"][paragraph["children"][0]]
            assert text["text"] == box.tail
    for name in ("automatic", "urls", "urls-no", "urls-mix"):
        sample = results[name + ".md"]
        article = sample["parsed"]
        links = [article["nodes"][i] for i in article["resources"]]
        assert [n["url"] for n in links] == [a.get("href") for a in dom(sample).iter("a")], name
        source = SAMPLES[name].encode("utf-16-le")
        for n in links:
            start, end = n["range"]
            label = article["nodes"][n["children"][0]]["text"]
            assert label in source[start * 2:end * 2].decode("utf-16-le")
    for name in ("scripts", "scripts-no", "scripts-mix", "scripts-esc"):
        sample = results[name + ".md"]
        nodes = sample["parsed"]["nodes"]
        root = dom(sample)
        assert [(n["script"], n["text"]) for n in nodes if "script" in n] == [
            (el.tag, el.text) for el in root.iter() if el.tag in ("sub", "sup")], name
        assert [n["marked"] for n in nodes if n.get("marked")] == [True for el in root.iter("mark")]
        assert "".join(n.get("text", "") for n in nodes) == "".join("".join(p.itertext()) for p in root.iter("p"))
    for name in ("emoji", "emoji-no", "emoji-mix"):
        sample = results[name + ".md"]
        nodes = sample["parsed"]["nodes"]
        native = "".join(n.get("text", "") for n in nodes if "level" not in n)
        assert native == "".join("".join(el.itertext()) for el in dom(sample)), name
    for name in ("images", "images-no", "images-mix", "lf", "cross"):
        sample = results[name + ".md"]
        images = [n for n in sample["parsed"]["nodes"] if "image" in n]
        root = dom(sample)
        assert len(images) == len(list(root.iter("img"))), name
        for n, img in zip(images, root.iter("img")):
            figure = next((f for f in root.iter("figure") if img in f), None)
            caption = figure.findtext("figcaption", "") if figure is not None else img.get("alt")
            assert n["url"] == img.get("src") and n.get("title") == img.get("title")
            assert n["image"] == {"figure": figure is not None, "label": caption,
                                  "width": img.get("width", ""), "height": img.get("height", "")}
    for name in ("front", "front-no", "front-mix", "front-open", "front-space", "more", "more-no", "more-mix", "inline-more"):
        sample = results[name + ".md"]
        article = sample["parsed"]
        assert article["metadata"] == dom(sample).findtext("details/pre", "")
        assert len(article["markers"]) == sample["web"].count("<!-- more -->")
        raw = SAMPLES[name].encode("utf-16-le")
        for i in article["markers"]:
            start, end = article["nodes"][i]["range"]
            assert raw[start * 2:end * 2].decode("utf-16-le") == "<!-- more -->"
        assert article["excerpt"] == (name in ("front-mix", "more", "more-mix"))
    for name in ("alerts", "alerts-no", "steps", "steps-no", "containers", "key", "loose"):
        sample = results[name + ".md"]
        root = dom(sample)
        parsed = sample["parsed"]
        containers = parsed["containers"]
        expected = [el for el in root if el.tag == "aside" or el.get("class") == "steps"]
        assert [c["kind"] for c in containers] == [el.get("class") for el in expected]
        for c, el in zip(containers, expected):
            assert c["title"] == el.findtext("p[@class='alert-title']", "")
            assert c["blocks"] and c["end"] > c["start"]
            if c["kind"] == "steps":
                ordered = parsed["nodes"][c["blocks"][0]]
                assert ordered["start"] == int(el.find("ol").get("start", "1"))
                assert [i in parsed["keySteps"] for i in ordered["children"]] == [
                    li.get("class") == "k" for li in el.findall("ol/li")]
                for i, li in zip(ordered["children"], el.findall("ol/li")):
                    item = parsed["nodes"][i]
                    first = parsed["nodes"][item["children"][0]]
                    title = parsed["nodes"][first["children"][0]]
                    if "text" not in title:
                        title = parsed["nodes"][title["children"][0]]
                    assert title["text"].removeprefix("★") == "".join(li.find("p").itertext())
    assert set(results) == {name + ".md" for name in SAMPLES}
    for name, sample in results.items():
        if name[:-3] in ("ordinary", "loose-list", "empty", "empty-code", "footer", "lf", "crlf", "task", "task-mix"):
            assert not sample["page"], name
        if name[:-3] in ("containers", "cross", "front", "nested", "image-link", "title-image", "table-blank"):
            assert sample["page"], name
        assert ElementTree.canonicalize(sample["web"], with_comments=True) == ElementTree.canonicalize(
            sample["actual"], with_comments=True), name
