"""Exercise EPUB and CHM through the actual reader with an isolated profile."""
import argparse
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

from run import launch_environment


def books(root, display):
    icon = Path("src/resources/icons/qsnote.png").resolve()
    shutil.copy(icon, root / "local.png")
    first = (f'<html><body><h1>中文首页</h1><script>document.title="ran"</script>'
             '<a href="../end.html#part">下章</a><img src="../icon.png?v=1">'
             '<img src="../missing.png"><img src="qsbook://other/icon.png">'
             f'<img src="{(root / "local.png").as_uri()}"></body></html>')
    last = '<html><body><h1 id="part">第二章</h1></body></html>'
    if display:
        first = ('<html><head><link rel="stylesheet" type="text/css" href="../book.css"></head><body>'
                 '<div class="columns"><p>第一栏</p><p>第二栏</p></div>'
                 '<table border="1"><tr><th>章节</th><th>配图</th></tr>'
                 '<tr><td><a href="../end.html#part">下章</a></td>'
                 '<td><img width="48" height="48" src="../icon.png"/></td></tr></table></body></html>')
        last = '<html><body><h1 id="part">第二章</h1>' + '<p>阅读位置</p>' * 100 + '</body></html>'
        (root / "book.css").write_text(".columns{display:flex;gap:24px} p{color:white;background:#225285;padding:12px}")
    with zipfile.ZipFile(root / "test.epub", "w") as epub:
        epub.writestr("mimetype", "application/epub+zip")
        epub.writestr("META-INF/container.xml", '<container><rootfiles><rootfile full-path="book.opf"/></rootfiles></container>')
        epub.writestr("book.opf", '<package><manifest><item id="nav" href="nav.xhtml" properties="nav"/>'
                      '<item id="a" href="text/start.html"/><item id="b" href="end.html"/></manifest>'
                      '<spine><itemref idref="a"/><itemref idref="b"/></spine></package>')
        epub.writestr("nav.xhtml", '<html xmlns:epub="http://www.idpf.org/2007/ops"><nav epub:type="toc">'
                      '<ol><li><a href="text/start.html">首页</a><ol><li><a href="end.html#part">子章</a>'
                      '</li></ol></li></ol></nav></html>')
        epub.writestr("text/start.html", first)
        epub.writestr("end.html", last)
        epub.write(icon, "icon.png")
        if display:
            epub.write(root / "book.css", "book.css")
    (root / "text").mkdir()
    (root / "text/start.html").write_bytes(first.encode("gb18030"))
    (root / "end.html").write_text(last)
    shutil.copy(icon, root / "icon.png")
    (root / "contents.hhc").write_text(
        '<html><body><ul><li><object type="text/sitemap"><param name="Name" value="首页">'
        '<param name="Local" value="text/start.html"></object><ul><li><object type="text/sitemap">'
        '<param name="Name" value="子章"><param name="Local" value="end.html#part"></object></ul></ul></body></html>')
    (root / "book.hhp").write_text("[OPTIONS]\nCompiled file=test.chm\nContents file=contents.hhc\n"
                                   "Default topic=text/start.html\nTitle=Test\n[FILES]\ntext/start.html\nend.html\nicon.png\n"
                                   + ("book.css\n" if display else ""))
    subprocess.run(["chmcmd", "book.hhp"], cwd=root, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--display", action="store_true")
    parser.add_argument("--build", type=Path, default=Path("build-perf"))
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    books(root, args.display)
    with tempfile.TemporaryDirectory() as profile:
        env = launch_environment(Path(profile))
        env["QT_QPA_PLATFORM"] = args.platform
        subprocess.run([args.build.resolve() / "src/qsnote_perf", "book-display" if args.display else "book-archive"], cwd=root,
                       timeout=45, env=env, check=True)
