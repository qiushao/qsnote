"""Create illustrated local books with 1,000 navigation targets."""
from pathlib import Path
import shutil
import subprocess
import zipfile


def create_books(root):
    count = 1000
    pages = [f"p{i:04}.html" for i in range(count)]
    icon = Path(__file__).resolve().parents[2] / "src/resources/icons/qsnote.png"
    shutil.copyfile(icon, root / "icon.png")
    with zipfile.ZipFile(root / "test.epub", "w") as epub:
        epub.writestr("mimetype", "application/epub+zip")
        epub.writestr("META-INF/container.xml", '<container><rootfiles><rootfile full-path="book.opf"/></rootfiles></container>')
        manifest = '<item id="nav" href="toc.xhtml" properties="nav" media-type="application/xhtml+xml"/>'
        manifest += '<item id="icon" href="icon.png" media-type="image/png"/>'
        spine, nav, toc = [], [], []
        epub.write(icon, "icon.png")
        for i, name in enumerate(pages):
            manifest += f'<item id="p{i}" href="{name}" media-type="application/xhtml+xml"/>'
            spine.append(f'<itemref idref="p{i}"/>')
            nav.append(f'<li><a href="{name}">Section {i}</a></li>')
            toc.append(f'<li><object type="text/sitemap"><param name="Name" value="Section {i}">'
                       f'<param name="Local" value="{name}"></object></li>')
            html = (f'<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Section {i}</title></head>'
                    f'<body><h1>Section {i}</h1><img src="icon.png" alt="icon"/><p style="height:3000px">Test</p></body></html>')
            epub.writestr(name, html)
            (root / name).write_text(html)
        epub.writestr("book.opf", f'<package><manifest>{manifest}</manifest><spine>{"".join(spine)}</spine></package>')
        epub.writestr("toc.xhtml", '<html xmlns:epub="http://www.idpf.org/2007/ops"><body><nav epub:type="toc"><ol>'
                      + "".join(nav) + '</ol></nav></body></html>')
    (root / "contents.hhc").write_text('<html><body><ul>' + "".join(toc) + '</ul></body></html>')
    (root / "book.hhp").write_text("[OPTIONS]\nCompiled file=test.chm\nContents file=contents.hhc\n"
                                   "Default topic=p0000.html\nTitle=Test\n[FILES]\nicon.png\n" + "\n".join(pages) + "\n")
    subprocess.run(["chmcmd", "book.hhp"], cwd=root, check=True, stdout=subprocess.DEVNULL)
    with (root / "book.ps").open("w") as ps:
        ps.write("%!PS\n/Helvetica findfont 20 scalefont setfont\n")
        for i in range(count):
            ps.write(f"[ /Title (Section {i}) /Page {i + 1} /OUT pdfmark\n"
                     f"50 700 moveto (Section {i}) show\n"
                     "gsave 50 500 translate 100 100 scale 2 2 8 [2 0 0 -2 0 2] {<FF0080FF>} image grestore showpage\n")
    subprocess.run(["gs", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-q", "-sDEVICE=pdfwrite",
                    "-sOutputFile=test.pdf", "book.ps"], cwd=root, check=True)
