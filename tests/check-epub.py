"""Generate independent reader fixtures, run QtTest, then inspect the exported EPUB."""
from base64 import b64decode
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import xml.etree.ElementTree as ET
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

PNG = b64decode("iVBORw0KGgoAAAANSUhEUgAAAAIAAAADCAIAAAA2iEnWAAAAC0lEQVR4nGNgwAIAABUAAapll8QAAAAASUVORK5CYII=")
MIME = b"application/epub+zip"


def fixture(path, version, encryption="", oversized_home=False):
    with ZipFile(path, "w", ZIP_DEFLATED) as book:
        book.writestr("mimetype", MIME, ZIP_STORED)
        book.writestr("META-INF/container.xml", """<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
            <rootfiles><rootfile full-path="内容/书.opf" media-type="application/oebps-package+xml"/></rootfiles></container>""")
        if encryption:
            book.writestr("META-INF/encryption.xml", f'<encryption><EncryptionMethod Algorithm="{encryption}"/></encryption>')
        if version == 2:
            toc = '<item id="toc" href="toc.ncx" media-type="application/x-dtbncx+xml"/>'
            book.writestr("内容/toc.ncx", """<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>
                <navPoint><navLabel><text>开始</text></navLabel><content src="首页.xhtml"/>
                <navPoint><navLabel><text>下节</text></navLabel><content src="第二章.xhtml#part"/>
                </navPoint></navPoint></navMap></ncx>""")
        else:
            toc = '<item id="toc" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>'
            book.writestr("内容/nav.xhtml", """<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
                <body><nav epub:type="toc"><ol><li><a href="首页.xhtml">开始</a>
                <ol><li><a href="第二章.xhtml#part">下节</a></li></ol></li></ol></nav></body></html>""")
        spine = 'toc="toc"' if version == 2 else ''
        book.writestr("内容/书.opf", f"""<package xmlns="http://www.idpf.org/2007/opf" version="{version}.0">
            <manifest>{toc}<item id="b" href="第二章.xhtml" media-type="application/xhtml+xml"/>
            <item id="a" href="首页.xhtml" media-type="application/xhtml+xml"/>
            <item id="img" href="图.png" media-type="image/png"/></manifest>
            <spine {spine}><itemref idref="a"/><itemref idref="b"/></spine></package>""")
        if not oversized_home:
            book.writestr("内容/首页.xhtml", '<html><body><img src="图.png"/></body></html>')
        book.writestr("内容/第二章.xhtml", '<html><body id="part">第二章</body></html>')
        book.writestr("内容/图.png", PNG, ZIP_STORED)
        with book.open("内容/首页.xhtml" if oversized_home else "超限", "w") as entry:
            block = bytes(1024 * 1024)
            for _ in range(128):
                entry.write(block)
            entry.write(b"x")


def check_export(path):
    with path.open("rb") as stream:
        header = stream.read(30)
        assert header[:4] == b"PK\x03\x04" and struct.unpack_from("<H", header, 8)[0] == ZIP_STORED
        assert struct.unpack_from("<IIHH", header, 18) == (len(MIME), len(MIME), 8, 0)
        assert stream.read(8 + len(MIME)) == b"mimetype" + MIME
    with ZipFile(path) as book:
        assert book.testzip() is None and book.read("mimetype") == MIME
        assert len(book.namelist()) == len(set(book.namelist()))
        container = ET.fromstring(book.read("META-INF/container.xml"))
        opf = ET.fromstring(book.read(container.find(".//{*}rootfile").get("full-path")))
        manifest = {item.get("id"): item for item in opf.findall(".//{*}item")}
        spine = opf.find("{*}spine")
        assert manifest[spine.find("{*}itemref").get("idref")].get("href") == "book.xhtml"
        assert manifest[spine.get("toc")].get("href") == "toc.ncx"
        assert manifest["nav"].get("properties") == "nav" and manifest["nav"].get("href") == "nav.xhtml"
        body = ET.fromstring(book.read("book.xhtml"))
        assert "正文" in "".join(body.itertext()) and "尾声" in "".join(body.itertext())
        image = body.find(".//{*}img").get("src")
        assert any(item.get("href") == image and item.get("media-type") == "image/png" for item in manifest.values())
        assert book.read(image).startswith(b"\x89PNG\r\n\x1a\n")
        targets = ["book.xhtml#chapter-1", "book.xhtml#chapter-2"]
        nav = ET.fromstring(book.read("nav.xhtml"))
        ncx = ET.fromstring(book.read("toc.ncx"))
        assert [link.get("href") for link in nav.findall(".//{*}a")] == targets
        assert [link.get("src") for link in ncx.findall(".//{*}content")] == targets
        for target in targets:
            assert body.find(f".//*[@id='{target.split('#')[1]}']") is not None


with TemporaryDirectory() as directory:
    root = Path(directory)
    (root / "中文路径").mkdir()
    (root / "图.png").write_bytes(PNG)
    fixture(root / "中文路径/二.epub", 2)
    fixture(root / "中文路径/三.epub", 3, "http://www.idpf.org/2008/embedding")
    fixture(root / "加密.epub", 3, "urn:unsupported")
    fixture(root / "超限.epub", 3, oversized_home=True)
    # Change only the central directory. The stored image has a bad CRC and
    # the actual Deflate output is larger than its declared destination.
    data = bytearray((root / "中文路径/二.epub").read_bytes())
    with ZipFile(root / "中文路径/二.epub") as book:
        for name, field in [("内容/图.png", 16), ("内容/第二章.xhtml", 24)]:
            header = data.index(name.encode(), book.start_dir) - 46
            assert data[header:header + 4] == b"PK\x01\x02"
            struct.pack_into("<I", data, header + field, 1)
    (root / "条目损坏.epub").write_bytes(data)
    (root / "损坏.epub").write_bytes(b"PK\x03\x04")
    subprocess.run([Path(sys.argv[1]).resolve()], cwd=root, check=True, env={**os.environ, "QT_QPA_PLATFORM": "offscreen"})
    check_export(root / "导出.epub")
    print("EPUB export structure OK")
