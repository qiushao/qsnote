"""Record authored HTML filtering and strict/loose export results in separate cache entries."""
import json
from pathlib import Path
from xml.etree import ElementTree

from articles import run

samples = {
    "author": '前 <span id="tag" class="keep" data-extra="no" style="color:red">颜色</span> 后\n\n'
              '<custom>文字</custom>\n\n<input type="checkbox" checked name="no"/>',
    "url": '<a href="https://example.org" title="title">站点</a> <a href="custom:foo">其他</a>\n\n'
           '<img alt="pic" src="icon.png" style="width:30px" width="20">',
    "generated": "- [x] 已完成\n\n![图](icon.png =20x30)\n\n<!-- more -->",
    "mixed": "# 顶部\n\n- [x] task\n\n<b id=\"bold\">正文</b>\n\n# 结尾",
    "variable": r"echo ${VAR} and ${HOME}",
    "price": r"价格 $5 和 $10。",
    "escaped": r"价格 \$5 和 \$10，`$x$`。",
    "math": "$x^2$",
    "invalid": r"$$\unknowncommand{x}$$",
    "nested": "~~~~markdown\n```mathjax\n$$bad\n```\n~~~~",
    "diagram": "```mermaid\nnot a diagram\n```",
    "emoji-pair": ":$ :-$",
    "link": "[链接](note.md#abc)\n\n> 引用",
}
results = run(Path("build-perf/src/qsnote_perf"), samples, "article-filter")
print(json.dumps({"inputs": samples, "results": results}, ensure_ascii=False, indent=2), flush=True)


for name, sample in results.items():
    for mode in ("strict", "loose"):
        output = sample[mode]["output"]
        if name == "invalid.md" or (name == "diagram.md" and mode == "strict"):
            assert not sample[mode]["ok"]
            assert ("KaTeX" if name == "invalid.md" else "Mermaid") in output
            continue
        assert sample[mode]["ok"], output
        root = ElementTree.fromstring(output)
        for el in root.iter():
            el.tag = el.tag.split("}")[-1]
        text = "".join(root.itertext())
        if name == "author.md":
            assert root.find(".//span").attrib == {"id": "tag", "class": "keep"}
            assert "<custom>文字</custom>" in text and root.find(".//custom") is None
            assert root.find("input").attrib == {"type": "checkbox", "disabled": "", "checked": ""}
        elif name == "url.md":
            assert [a.get("href") for a in root.iter("a")] == ["https://example.org", ""]
            assert root.find("img").get("src") == "" and root.find("img").get("style") == "width: 20px;"
        elif name == "generated.md":
            assert "disabled" in root.find(".//input").attrib
            assert root.find(".//img").get("style") == "width: 20px; height: 30px;" and "<!-- more -->" in output
        elif name == "mixed.md":
            assert [n.tag for n in root] == ["h1", "ul", "p", "h1"] and root.find(".//b").text == "正文"
        elif name in ("variable.md", "price.md"):
            assert text.strip() == samples[name[:-3]]
        elif name == "escaped.md":
            assert text.strip() == "价格 $5 和 $10，$x$。"
        elif name == "math.md":
            assert root.find(".//img").get("src").startswith("data:image/png")
        elif name == "nested.md":
            assert "```mathjax\n$$bad\n```" in text and root.find(".//img") is None
        elif name == "diagram.md":
            assert root.find("p").get("class") == "render-error" and "not a diagram" in text
        elif name == "emoji-pair.md":
            assert text.strip() == "😒 😒"
for name, sample in results.items():
    assert sample["eligible"] == (name in ("generated.md", "link.md")), name
