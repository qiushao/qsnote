#include "core/EbookExporter.h"
#include "ui/EbookReader.h"
#include "ui/MarkdownPreview.h"
#include "ui/SitePreviewDialog.h"
#include <QDir>
#include <QEventLoop>
#include <QPainter>
#include <QPdfWriter>
#include <QSvgRenderer>
#include <QTextDocument>
#include <QTimer>
#include <QWebEngineView>

QString readFixture(const QString &fileName);
void saveFixture(const QString &fileName, const QString &text);
QWebEngineView &webView(MarkdownPreview &preview);
QVariant evaluate(QWebEngineView &view, const QString &code);
double render(MarkdownPreview &view, const QString &text, const QString &id);
void waitForEvents(int ms);

static void candidate(const QString &name, QSize size, const QString &text, bool markdown) {
    QTextDocument doc;
    doc.setDefaultFont(QFont("Noto Sans CJK SC", 12));
    doc.setDocumentMargin(16);
    if (markdown) doc.setMarkdown(text);
    else doc.setHtml(text);
    doc.setTextWidth(size.width());
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    doc.drawContents(&painter);
    painter.end();
    if (!image.save(name + "-qt.png")) qFatal("Cannot save Qt output");
    saveFixture(name + "-qt.txt", doc.toPlainText());
}

static void captureBrowser(QWebEngineView *view, const QString &name) {
    if (!view) qFatal("No browser for %s", qPrintable(name));
    QEventLoop loop;
    bool loaded = false;
    QObject::connect(view, &QWebEngineView::loadFinished, &loop, [&](bool ok) {
        loaded = ok;
        loop.quit();
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    if (!loaded) qFatal("Cannot load %s", qPrintable(name));
    waitForEvents(250);
    if (!view->grab().save(name + "-web.png")) qFatal("Cannot save browser screenshot");
}

static void table() {
    Notebook book;
    book.id = "table";
    book.name = "table-web";
    book.type = "ebook";
    book.path = QDir::currentPath();
    book.notes.append(Note{"table", {}, "Table", readFixture("table.md"), false, {}, "table.md"});
    QString error;
    for (auto format : {EbookExporter::Format::Html, EbookExporter::Format::Pdf}) {
        const auto result = EbookExporter::exportBook(book, {}, format, book.path, &error);
        if (result.isEmpty()) qFatal("Table export failed: %s", qPrintable(error));
    }
    QPdfWriter writer("table-qt.pdf");
    writer.setResolution(96);
    writer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), QPageLayout::Portrait, QMarginsF(15, 15, 15, 15)));
    QTextDocument doc;
    doc.setHtml(readFixture("table-web.html"));
    doc.print(&writer);
}

int riskProbe() {
    MarkdownPreview view;
    view.resize(460, 260);
    view.show();
    auto &web = webView(view);
    for (const QString &name : {"mixed", "matrix", "labels"}) {
        const auto text = readFixture(name + ".md");
        render(view, text, name);
        waitForEvents(250);
        if (!view.grab().save(name + "-web.png")) qFatal("Cannot save reading screenshot");
        saveFixture(name + "-web.html", evaluate(web, "document.querySelector('#content').innerHTML").toString());
        candidate(name, view.size(), text, true);
    }
    const auto svg = evaluate(web, "document.querySelector('.diagram svg').outerHTML").toString();
    saveFixture("labels.svg", svg);
    QSvgRenderer renderer(svg.toUtf8());
    if (renderer.isValid()) {
        QImage image(view.size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        const auto rect = evaluate(web, R"JS((() => {
            const r = document.querySelector('.diagram svg').getBoundingClientRect();
            return [r.x, r.y, r.width, r.height];
        })())JS").toList();
        renderer.render(&painter, QRectF(rect.at(0).toDouble(), rect.at(1).toDouble(), rect.at(2).toDouble(), rect.at(3).toDouble()));
        painter.end();
        if (!image.save("labels-svg.png")) qFatal("Cannot save rendered SVG");
    }
    printf("QSvgRenderer valid %d\n", renderer.isValid());
    view.hide();
    table();

    EbookReader reader(QDir::current().absoluteFilePath("css.epub"), nullptr);
    reader.resize(460, 260);
    reader.show();
    captureBrowser(reader.findChild<QWebEngineView *>(), "chapter");
    candidate("chapter", reader.size(), readFixture("chapter.xhtml"), false);
    reader.hide();

    Notebook site;
    site.path = QDir::currentPath();
    site.config["theme"] = "custom";
    QWidget parent;
    parent.resize(640, 480);
    parent.show();
    SitePreviewDialog dialog(site, &parent);
    QString error;
    if (!dialog.start(&error)) qFatal("Cannot start site: %s", qPrintable(error));
    dialog.show();
    auto *browser = dialog.findChild<QWebEngineView *>();
    captureBrowser(browser, "site");
    const auto before = evaluate(*browser, "document.querySelector('#state').innerText").toString();
    const auto after = evaluate(*browser, "document.querySelector('button').click(); document.querySelector('#state').innerText").toString();
    if (before != "Ready" || after != "Clicked") qFatal("Site script did not run");
    printf("site %s -> %s\n", qPrintable(before), qPrintable(after));
    candidate("site", browser->size(), readFixture("public/index.html"), false);
    return 0;
}

int probeMermaid() {
    MarkdownPreview view;
    view.resize(900, 760);
    view.show();
    auto &web = webView(view);
    for (const auto &file : QDir().entryList({"*.md"}, QDir::Files, QDir::Name)) {
        const auto name = file.chopped(3);
        render(view, readFixture(file), name);
        waitForEvents(250);
        const auto result = evaluate(web, R"JS((() => {
            const root = document.querySelector('.qsnote-article');
            const svg = root.querySelector('.diagram svg');
            if (!svg) return JSON.stringify({error: root.querySelector('.render-error')?.textContent,
                                             source: root.querySelector('pre code')?.textContent});
            const rect = el => {
                const r = el.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            };
            const labels = [...svg.querySelectorAll('text,tspan.text-inner-tspan')].map(el => {
                const font = getComputedStyle(el);
                return {text: el.textContent, rect: rect(el), family: font.fontFamily,
                        size: font.fontSize, style: font.fontStyle, weight: font.fontWeight};
            });
            return JSON.stringify({rect: rect(svg), viewBox: svg.getAttribute('viewBox'), labels});
        })())JS").toString();
        saveFixture(name + ".json", result);
        saveFixture(name + ".html", evaluate(web, "document.querySelector('.qsnote-article').outerHTML").toString());
        if (!view.grab().save(name + ".png")) qFatal("Cannot capture Mermaid preview");
    }
    return 0;
}
