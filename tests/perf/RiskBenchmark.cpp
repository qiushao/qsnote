#include "core/BookArchive.h"
#include "core/EbookExporter.h"
#include "core/SiteNavigationIcons.h"
#include "core/StaticSite.h"
#include "ui/EbookReader.h"
#include "ui/LiteHtmlWidget.h"
#include "ui/MarkdownPreview.h"
#include "ui/SiteNavigationIconPicker.h"
#include "ui/SitePreviewDialog.h"
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QPdfBookmarkModel>
#include <QPdfDocument>
#include <QPdfSearchModel>
#include <QPdfWriter>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSettings>
#include <QSvgRenderer>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextTable>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWebEngineScript>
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
    qApp->setProperty("nativeReading", false);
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
    if (!dialog.start(&error, false)) qFatal("Cannot start site: %s", qPrintable(error));
    dialog.show();
    if (dialog.findChild<QWebEngineView *>()) qFatal("SitePreviewDialog unexpectedly created WebEngineView");
    printf("site preview url %s\n", qPrintable(dialog.url().toString()));
    candidate("site", dialog.size(), readFixture("public/index.html"), false);
    return 0;
}

int probeMermaid() {
    qApp->setProperty("nativeReading", false);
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

static QVariant evaluateWorld(QWebEnginePage &page, const QString &code) {
    QEventLoop loop;
    QVariant result;
    page.runJavaScript(code, QWebEngineScript::ApplicationWorld, [&](const QVariant &value) {
        result = value;
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    return result;
}

int probeSitePreview() {
    struct Theme {
        QString id, title, toggle, input, result;
    };
    const QList<Theme> themes{
        {"pure", "Pure", ".search-form-input", ".ins-search-input", ".ins-search-item"},
        {"next", "NexT", ".popup-trigger", ".search-input", ".search-result-list a.search-result-title"},
        {"3-jekyll", "3-Jekyll", "#menu", "#search-input", "#toc a:not([hidden])"},
        {"shiro", "Shiro", "#searchToggle", "#searchInput", "#searchResults a"},
        {"plume", "Plume", "#search-toggle", "#search-input", "#search-results a"},
        {"custom", "自定义", "", "#filter", ".card:not([hidden]) h2 a"}
    };
    QWidget host;
    host.resize(1100, 760);
    host.show();
    for (const auto &theme : themes) {
        NotebookStore store;
        auto &book = store.notebooks.emplaceBack();
        book.id = theme.id;
        book.type = "site";
        book.name = "示例站点";
        book.path = QDir::current().absoluteFilePath(theme.id);
        book.config = {{"theme", theme.id}, {"domain", "https://example.invalid/notes/"}, {"themeDirectory", "../theme"}};
        for (const QString &title : {"测试文章", "另一篇"}) {
            Note note{title, {}, title, "# " + title + "\n\n站点正文 " + title};
            note.metadata = {{"slug", title}, {"date", "2026-01-01"}, {"category", "Notes"}};
            book.notes.append(note);
        }
        QString error;
        if (!store.save(&error) || !StaticSite::generate(book, &error)) qFatal("%s", qPrintable(error));
        int port = 0;
        {
            SitePreviewDialog dialog(book, &host);
            if (!dialog.start(&error, false)) qFatal("%s", qPrintable(error));
            dialog.show();
            if (dialog.findChild<QWebEngineView *>()) qFatal("SitePreviewDialog unexpectedly created QWebEngineView");
            const auto root = dialog.url();
            port = root.port();
            if (root.host() != "127.0.0.1" || root.path() != "/notes/" || port <= 0) qFatal("Wrong preview root");
            QStringList labels;
            for (auto *label : dialog.findChildren<QLabel *>()) labels.append(label->text());
            qInfo() << theme.id << labels << root;
            if (!dialog.grab().save(theme.id + "-dialog.png") || !labels.contains(theme.title)) qFatal("Wrong theme label");
            auto *urlEdit = dialog.findChild<QLineEdit *>("sitePreviewUrl");
            if (!urlEdit || urlEdit->text() != root.toString()) qFatal("Wrong URL field");
            dialog.findChild<QPushButton *>("copySitePreviewUrl")->click();
            if (QApplication::clipboard()->text() != root.toString()) qFatal("Copy URL failed");

            auto fetch = [&](const QString &path) {
                QTcpSocket socket;
                QByteArray response;
                QEventLoop loop;
                QObject::connect(&socket, &QTcpSocket::connected, &loop, [&] {
                    const QByteArray request = "GET " + QUrl(path).toEncoded() + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
                    socket.write(request);
                });
                QObject::connect(&socket, &QTcpSocket::readyRead, &loop, [&] { response += socket.readAll(); });
                QObject::connect(&socket, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
                QObject::connect(&socket, &QTcpSocket::errorOccurred, &loop, &QEventLoop::quit);
                QTimer::singleShot(3000, &loop, &QEventLoop::quit);
                socket.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(port));
                loop.exec();
                const int split = response.indexOf("\r\n\r\n");
                if (split < 0 || !response.startsWith("HTTP/1.1 200")) qFatal("Bad HTTP response for %s: %s", qPrintable(path), response.left(80).constData());
                return response.mid(split + 4);
            };

            const auto homeHtml = fetch("/notes/");
            if (!homeHtml.contains("测试文章") || !homeHtml.contains("另一篇")) qFatal("Missing posts on home page");
            if (theme.id == "custom" && !homeHtml.contains("statusLabel.textContent = 'Ready'"))
                qFatal("Missing author script in served custom theme HTML");
            // Verify Chinese post URL served over HTTP.
            const QRegularExpression postLink(R"RX(href="([^"]*(?:%E6%B5%8B%E8%AF%95%E6%96%87%E7%AB%A0|测试文章)[^"]*)")RX");
            const auto match = postLink.match(QString::fromUtf8(homeHtml));
            if (!match.hasMatch()) qFatal("Missing Chinese post link in %s", qPrintable(theme.id));
            const auto postPath = match.captured(1);
            const auto postHtml = fetch(postPath.startsWith('/') ? postPath : "/notes/" + postPath);
            if (!postHtml.contains("站点正文 测试文章")) qFatal("Wrong served post content for %s", qPrintable(theme.id));
            qInfo() << theme.id << "served home and post OK" << postPath;
            dialog.findChild<QPushButton *>("closeSitePreview")->click();
            if (dialog.isVisible()) qFatal("Cannot close preview");
        }
        waitForEvents(20);
        QTcpServer probe;
        if (!probe.listen(QHostAddress::LocalHost, port)) qFatal("Preview port not released");
        qInfo() << theme.id << "released port" << port;
    }
    return 0;
}

int probeBookArchive() {
    for (const QString &format : {"epub", "chm"}) {
        const auto path = QDir::current().absoluteFilePath("test." + format);
        BookArchive book;
        if (!book.open(path).isEmpty() || book.chapters.size() != 2 || book.contents.size() != 2
            || book.contents.at(1).depth != 1 || book.home != QUrl("qsbook://archive/text/start.html"))
            qFatal("Bad archive index");
        const auto home = book.resource(book.home);
        const auto end = book.resource(book.home.resolved(QUrl("../end.html#part")));
        const auto image = book.resource(book.home.resolved(QUrl("../icon.png?v=1")));
        if (home.mime != "text/html" || !home.bytes.contains("中文首页") || !end.bytes.contains("第二章")
            || image.mime != "image/png" || !image.bytes.startsWith("\x89PNG"))
            qFatal("Bad archive resource");
        for (const auto *url : {"file:///icon.png", "https://archive/icon.png", "qsbook://other/icon.png",
                                "qsbook://user@archive/icon.png", "qsbook://archive:80/icon.png",
                                "qsbook://archive/missing.png", "qsbook://archive/%23SYSTEM",
                                "qsbook://archive/icon.png%00x", "qsbook://archive/%2e%2e/icon.png"}) {
            if (!book.resource(QUrl(url)).bytes.isEmpty()) qFatal("Unexpected access to %s", url);
        }
        qInfo() << format << "archive" << home.mime << end.mime << image.mime << image.bytes.size();
        EbookReader reader(path, nullptr);
        reader.resize(900, 640);
        reader.show();
        waitForEvents(50);
        if (reader.findChild<QWebEngineView *>()) qFatal("EbookReader unexpectedly created QWebEngineView");
        auto *view = reader.findChild<LiteHtmlWidget *>();
        if (!view) qFatal("Missing LiteHtmlWidget");
        if (!view->grab().save(format + ".png")) qFatal("Cannot save %s screenshot", qPrintable(format));
        QTreeWidget tree;
        reader.populateOutline(&tree);
        auto *first = tree.topLevelItem(0);
        auto *second = first ? first->child(0) : nullptr;
        if (tree.topLevelItemCount() != 1 || !second || first->text(0) != "首页" || second->text(0) != "子章"
            || view->url() != QUrl("qsbook://archive/text/start.html")
            || second->data(0, Qt::UserRole + 2).toUrl() != QUrl("qsbook://archive/end.html#part"))
            qFatal("Bad %s outline or home", qPrintable(format));
        const auto links = view->linkUrls();
        const auto imgs = view->imageNaturalSizes();
        QVariantList state{view->firstElementText("h1"), view->pageTitle() == "ran",
                           links.isEmpty() ? QString() : links.first().toString()};
        for (const auto &sz : imgs) state.append(sz.width() > 0);
        qInfo() << format << first->text(0) << second->text(0) << state;
        if (state != QVariantList{"中文首页", false, "qsbook://archive/end.html#part", true, false, false, false})
            qFatal("Bad %s encoding, link, script or image access", qPrintable(format));

        // Verify G06 full-book search (pure C++ Gumbo + highlight jump)
        reader.showFind();
        auto *query = reader.findChild<QLineEdit *>();
        auto *results = reader.findChild<QListWidget *>();
        if (!query || !results) qFatal("Missing search widgets");
        query->setText("第二章");
        QMetaObject::invokeMethod(query, "returnPressed");
        for (int i = 0; i < 100 && (results->count() == 0 || results->item(0)->text().contains("正在搜索")); ++i) waitForEvents(10);
        if (results->count() != 1 || !results->item(0)->text().contains("第二章"))
            qFatal("Bad %s full-book search results: %d", qPrintable(format), results->count());
        QMetaObject::invokeMethod(results, "itemClicked", Q_ARG(QListWidgetItem *, results->item(0)));
        waitForEvents(50);
        if (view->url() != QUrl("qsbook://archive/end.html")) qFatal("Search hit did not navigate to chapter");
    }
    return 0;
}

class ArchiveBrowser : public QTextBrowser {
public:
    BookArchive book;

    QVariant loadResource(int type, const QUrl &url) override {
        const auto resource = book.resource(url);
        if (type == QTextDocument::ImageResource) return QImage::fromData(resource.bytes);
        return resource.bytes;
    }
};

static void compareArchiveDisplay(const QString &format, const QString &path) {
    ArchiveBrowser browser;
    if (!browser.book.open(path).isEmpty()) qFatal("Cannot open candidate book");
    browser.resize(900, 640);
    browser.setSource(browser.book.home);
    browser.show();
    waitForEvents(150);
    const auto a = browser.document()->find("第一栏");
    const auto b = browser.document()->find("第二栏");
    const auto link = browser.document()->find("下章");
    const auto table = link.currentTable();
    const auto target = browser.book.home.resolved(QUrl(link.charFormat().anchorHref()));
    const auto image = browser.document()->resource(QTextDocument::ImageResource, QUrl("qsbook://archive/icon.png")).value<QImage>();
    if (a.isNull() || b.isNull() || !table || table->rows() != 2 || table->columns() != 2
        || image.width() != 128 || target != QUrl("qsbook://archive/end.html#part")) qFatal("Bad Qt archive resources");
    const auto first = browser.cursorRect(a);
    const auto second = browser.cursorRect(b);
    qInfo() << format << "QTextBrowser" << first << second << "sideBySide" << (first.y() == second.y())
            << "table" << table->rows() << table->columns() << "image" << image.size() << target;
    if (!browser.grab().save(format + "-qt.png")) qFatal("Cannot save Qt archive screenshot");
    browser.setSource(target);
    if (browser.document()->find("第二章").isNull()) qFatal("Cannot navigate to next chapter");
}

int probeBookDisplay() {
    for (const QString &format : {"epub", "chm"}) {
        const auto path = QDir::current().absoluteFilePath("test." + format);
        compareArchiveDisplay(format, path);
        double offset = 0;
        double zoom = 0;
        for (bool restore : {false, true}) {
            EbookReader reader(path, nullptr);
            reader.resize(900, 640);
            reader.show();
            waitForEvents(50);
            if (reader.findChild<QWebEngineView *>()) qFatal("EbookReader unexpectedly created QWebEngineView");
            auto *view = reader.findChild<LiteHtmlWidget *>();
            if (!view) qFatal("Missing LiteHtmlWidget");
            if (!view->grab().save(format + (restore ? "-restored.png" : "-home.png"))) qFatal("Cannot save screenshot");
            if (restore) {
                const auto actual = view->scrollY();
                qInfo() << format << "litehtml restored" << view->url() << zoom << reader.zoomFactor() << offset << actual;
                if (reader.outlinePosition() != 1 || view->url().fragment() != "part"
                    || qAbs(zoom - reader.zoomFactor()) > 0.02 || qAbs(actual - offset) > 3)
                    qFatal("Chapter, zoom or offset lost");
                continue;
            }
            const auto bg = view->elementBackground("p");
            const auto pRects = view->elementRects("p");
            const auto tableShape = view->firstTableShape();
            const auto imgSizes = view->imageNaturalSizes();
            const auto imgRects = view->imageDisplayRects();
            if (pRects.size() < 2 || imgSizes.isEmpty() || imgRects.isEmpty()) qFatal("Missing book elements");
            const auto &a = pRects.at(0);
            const auto &b = pRects.at(1);
            qInfo() << format << "litehtml CSS, y, gap, table, image"
                    << bg.name() << a.y() << b.y() << (b.left() - a.right())
                    << tableShape.first << tableShape.second << imgSizes.first().width() << imgRects.first().width();
            if (bg != QColor(34, 82, 133) || qAbs(a.y() - b.y()) > 1.0
                || qAbs((b.left() - a.right()) - 24.0) > 1.0 || tableShape.first != 2 || tableShape.second != 2
                || imgSizes.first().width() <= 0 || qAbs(imgRects.first().width() - 48.0) > 1.0)
                qFatal("Bad book layout");
            if (!view->activateLink(0)) qFatal("Cannot click first link");
            waitForEvents(50);
            if (!view->grab().save(format + "-link.png")) qFatal("Cannot save link screenshot");
            if (reader.outlinePosition() != 1 || view->url() != QUrl("qsbook://archive/end.html#part")
                || view->firstElementText("h1") != "第二章")
                qFatal("Broken chapter link");
            reader.changeZoom(true);
            zoom = reader.zoomFactor();
            view->setScrollY(400);
            waitForEvents(50);
            offset = view->scrollY();
            qInfo() << "DPR" << view->devicePixelRatioF() << "scrollY" << offset << "zoom" << zoom;
            if (offset < 300 || qAbs(zoom - 1.2) > 0.02) qFatal("Failed to zoom and scroll");
        }
    }
    return 0;
}

int probeIconPreview(const QString &mode) {
    const auto casesDoc = QJsonDocument::fromJson(readFixture("cases.json").toUtf8());
    if (!casesDoc.isObject()) qFatal("Missing cases.json");
    const auto cases = casesDoc.object();
    QJsonObject report;
    const auto keys = cases.keys();
    for (const auto &name : keys) {
        const auto spec = cases.value(name).toObject();
        const auto iconId = spec.value("icon").toString("test:" + name);
        const auto svg = spec.value("svg").toString();
        const bool dark = spec.value("dark").toBool(false);
        const auto times = spec.value("times").toArray();

        QWidget host;
        host.setFixedWidth(360);
        if (dark) {
            QPalette pal = host.palette();
            pal.setColor(QPalette::Window, QColor("#1e1e22"));
            pal.setColor(QPalette::Text, QColor("#e6e6eb"));
            host.setPalette(pal);
            host.setAutoFillBackground(true);
        }
        auto *box = new QVBoxLayout(&host);
        box->setContentsMargins(0, 0, 0, 0);
        auto *picker = new SiteNavigationIconPicker(QJsonObject{{"icon", iconId}, {"iconSvg", svg}}, &host);
        if (dark) picker->setPalette(host.palette());
        box->addWidget(picker);
        host.show();
        waitForEvents(50);

        QJsonObject entry;
        entry["valid"] = picker->isValid();
        QJsonObject applied;
        picker->apply(applied);
        entry["appliedHasSvg"] = !applied.value("iconSvg").toString().isEmpty();
        auto *preview = picker->findChild<QWidget *>("navigationIconPreview");
        auto *web = qobject_cast<QWebEngineView *>(preview);
        entry["hasPreview"] = preview != nullptr && preview->isVisible();
        entry["isWeb"] = web != nullptr;
        if (preview) {
            entry["width"] = preview->width();
            entry["height"] = preview->height();
        }

        if (web && preview->isVisible()) {
            QEventLoop loop;
            bool loaded = false;
            QObject::connect(web, &QWebEngineView::loadFinished, &loop, [&](bool ok) {
                loaded = ok;
                loop.quit();
            });
            // In case loadFinished already fired before connect, check readyState too.
            QTimer::singleShot(100, &loop, [&] {
                if (evaluateWorld(*web->page(), "document.readyState").toString() == "complete") {
                    loaded = true;
                    loop.quit();
                }
            });
            QTimer::singleShot(10000, &loop, &QEventLoop::quit);
            loop.exec();
            if (!loaded) qFatal("Icon web preview did not load for %s", qPrintable(name));
            waitForEvents(150);
            if (times.isEmpty()) {
                if (!preview->grab().save(name + "-picker.png")) qFatal("Cannot save picker screenshot");
            } else {
                for (int i = 0; i < times.size(); ++i) {
                    const double t = times.at(i).toDouble();
                    evaluateWorld(*web->page(), QStringLiteral("(() => { const s = document.querySelector('svg'); if (s && s.pauseAnimations) { s.pauseAnimations(); s.setCurrentTime(%1); } return true; })()").arg(t, 0, 'f', 3));
                    waitForEvents(150);
                    if (!preview->grab().save(QStringLiteral("%1-picker-t%2.png").arg(name).arg(i)))
                        qFatal("Cannot save timed picker screenshot");
                }
            }
        } else if (preview && preview->isVisible()) {
            waitForEvents(80);
            if (times.isEmpty()) {
                if (!preview->grab().save(name + "-picker.png")) qFatal("Cannot save native picker screenshot");
            } else {
                for (int i = 0; i < times.size(); ++i) {
                    const double t = times.at(i).toDouble();
                    preview->setProperty("animationTime", t);
                    preview->repaint();
                    waitForEvents(30);
                    if (!preview->grab().save(QStringLiteral("%1-picker-t%2.png").arg(name).arg(i)))
                        qFatal("Cannot save timed native picker screenshot");
                }
            }
        }

        if (mode == "compare-qsvg" && picker->isValid() && preview) {
            const auto colors = picker->palette();
            const auto markup = SiteNavigationIcons::markup(QJsonObject{{"icon", iconId}, {"iconSvg", svg}}, "preview-")
                .replace("currentColor", colors.color(QPalette::Text).name());
            QSvgRenderer renderer(markup.toUtf8());
            entry["qsvgValid"] = renderer.isValid();
            entry["qsvgAnimated"] = renderer.animated();
            entry["qsvgDuration"] = renderer.animationDuration();
            entry["qsvgFps"] = renderer.framesPerSecond();
            const QSize sz = preview->size();
            auto renderFrame = [&](const QString &fileName) {
                QImage image(sz, QImage::Format_ARGB32_Premultiplied);
                image.fill(colors.color(QPalette::Window));
                if (renderer.isValid()) {
                    QPainter painter(&image);
                    painter.setRenderHint(QPainter::Antialiasing);
                    const QRectF vb = renderer.viewBoxF();
                    QSizeF target(48.0, 48.0);
                    if (vb.width() > 0 && vb.height() > 0) {
                        const qreal scale = qMin(48.0 / vb.width(), 48.0 / vb.height());
                        target = QSizeF(vb.width() * scale, vb.height() * scale);
                    }
                    const QRectF dst((sz.width() - target.width()) / 2.0, (sz.height() - target.height()) / 2.0, target.width(), target.height());
                    renderer.render(&painter, dst);
                }
                if (!image.save(fileName)) qFatal("Cannot save qsvg frame");
            };
            if (times.isEmpty()) {
                renderFrame(name + "-qsvg.png");
            } else {
                for (int i = 0; i < times.size(); ++i) {
                    const double t = times.at(i).toDouble();
                    if (renderer.animated() && renderer.framesPerSecond() > 0) {
                        renderer.setCurrentFrame(qRound(t * renderer.framesPerSecond()));
                    }
                    renderFrame(QStringLiteral("%1-qsvg-t%2.png").arg(name).arg(i));
                }
            }
        }

        report[name] = entry;
    }
    saveFixture("report.json", QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Indented)));
    printf("%s\n", QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
    return 0;
}

static QJsonArray readBookmarks(const QPdfBookmarkModel &model, const QModelIndex &parent = {}) {
    QJsonArray list;
    const int rows = model.rowCount(parent);
    for (int i = 0; i < rows; ++i) {
        const auto idx = model.index(i, 0, parent);
        QJsonObject item;
        item["title"] = idx.data(int(QPdfBookmarkModel::Role::Title)).toString();
        item["level"] = idx.data(int(QPdfBookmarkModel::Role::Level)).toInt();
        item["page"] = idx.data(int(QPdfBookmarkModel::Role::Page)).toInt();
        const auto loc = idx.data(int(QPdfBookmarkModel::Role::Location)).toPointF();
        item["x"] = loc.x();
        item["y"] = loc.y();
        const auto kids = readBookmarks(model, idx);
        if (!kids.isEmpty()) item["children"] = kids;
        list.append(item);
    }
    return list;
}

static QJsonObject inspectPdfFile(const QString &path, const QStringList &searchTerms) {
    QJsonObject info;
    QPdfDocument doc;
    const auto status = doc.load(path);
    info["loaded"] = status == QPdfDocument::Error::None;
    info["pageCount"] = doc.pageCount();
    QJsonArray pages;
    for (int p = 0; p < doc.pageCount(); ++p) {
        const auto sz = doc.pagePointSize(p);
        QJsonObject pageInfo;
        pageInfo["widthPt"] = sz.width();
        pageInfo["heightPt"] = sz.height();
        pageInfo["textLen"] = doc.getAllText(p).text().size();
        pages.append(pageInfo);
    }
    info["pages"] = pages;

    QPdfBookmarkModel bookmarks;
    bookmarks.setDocument(&doc);
    info["bookmarks"] = readBookmarks(bookmarks);

    QJsonObject searchHits;
    for (const auto &term : searchTerms) {
        QPdfSearchModel search;
        search.setDocument(&doc);
        search.setSearchString(term);
        QJsonArray hitPages;
        for (int p = 0; p < doc.pageCount(); ++p) {
            const auto results = search.resultsOnPage(p);
            if (!results.isEmpty()) hitPages.append(p);
        }
        searchHits[term] = hitPages;
    }
    info["search"] = searchHits;
    return info;
}

int probePdfLayout() {
    const QString work = QDir::currentPath();
    // Create a local PNG image to verify embedded image handling.
    QImage sampleImg(120, 60, QImage::Format_ARGB32);
    sampleImg.fill(QColor("#2b6cb0"));
    {
        QPainter p(&sampleImg);
        p.fillRect(10, 10, 100, 40, QColor("#fbd38d"));
    }
    sampleImg.save(QDir(work).filePath("sample.png"));

    QString ch1 =
        "## 简介与排版\n\n"
        "这是**中英文混排**段落，包含*斜体*、`inline_code()` 与外部链接 [QSNote官网](https://example.com/qsnote)，"
        "以及跨章链接 [查看表格](ch2.md#table-sec)。\n\n"
        "> 这是一段引用文字，用于检查缩进与颜色对比度。\n\n"
        "> [!NOTE]\n"
        "> 提示框正文：检查浅色与深色模式下的可读性。\n\n"
        "### 代码与图表\n\n"
        "```cpp\n"
        "int computeSum(int n) {\n"
        "    // 求和示例\n"
        "    return n * (n + 1) / 2;\n"
        "}\n"
        "```\n\n"
        "```mermaid\n"
        "flowchart LR\n"
        "    A[开始] --> B[处理] --> C[完成]\n"
        "```\n\n"
        "![示例图片](sample.png)\n";

    QString rows;
    for (int i = 1; i <= 80; ++i) {
        rows += QStringLiteral("| Row%1 | 项目%1 | 中英文表格测试内容与自动换行校验 |\n").arg(i, 3, 10, QChar('0'));
    }
    QString ch2 =
        "## table-sec\n\n"
        "跳回本章顶部：[返回表头](#table-sec)。\n\n"
        "| 编号 | 名称 | 说明 |\n"
        "| --- | --- | --- |\n" + rows + "\n"
        "### 宽图表缩放校验\n\n"
        "```mermaid\n"
        "xychart\n"
        "    title \"季度趋势\"\n"
        "    x-axis [第一周, 第二周, 第三周]\n"
        "    y-axis \"篇数\" 0 --> 10\n"
        "    bar [2, 5, 8]\n"
        "    line [3, 6, 9]\n"
        "```\n";

    QString mathMd =
        "## 公式排版\n\n"
        "行内公式 $a^2 + b^2 = c^2$ 与矩阵：\n\n"
        "$$\n"
        "\\begin{bmatrix} 1 & -2 \\\\ 3 & 4 \\end{bmatrix}\n"
        "$$\n";

    auto makeBook = [&](const QString &name, bool includeMath) {
        Notebook book;
        book.id = name;
        book.name = name;
        book.type = "ebook";
        book.path = work;
        if (includeMath) {
            book.notes.append(Note{"m1", {}, "公式章节", mathMd, false, {}, "math.md"});
        } else {
            book.notes.append(Note{"ch1", {}, "第一章 概览", ch1, false, {}, "ch1.md"});
            book.notes.append(Note{"part1", {}, "第二部分 数据", {}, true, {}, {}});
            book.notes.append(Note{"ch2", "part1", "长表与宽图", ch2, false, {}, "ch2.md"});
            book.notes.append(Note{"sub1", "part1", "第三级子节目录", {}, true, {}, {}});
            book.notes.append(Note{"ch3", "sub1", "附节 细节校验", "## 附节正文\n\n三级书签落点验证。\n", false, {}, "ch3.md"});
        }
        return book;
    };

    struct CaseSpec {
        QString name;
        bool dark;
        bool singleDoc;
        bool math;
        QStringList searchTerms;
    };
    const QList<CaseSpec> specs = {
        {"book-light", false, false, false, {"第一章", "Row001", "Row080", "computeSum", "中英文混排"}},
        {"single-outline", false, true, false, {"简介与排版", "代码与图表", "computeSum"}},
        {"book-dark", true, false, false, {"第一章", "Row001", "Row080", "computeSum"}},
        {"math", false, false, true, {"公式排版", "行内公式"}},
    };

    QJsonObject report;
    for (const auto &spec : specs) {
        QSettings().setValue("Appearance/mode", spec.dark ? "dark" : "light");
        const auto book = makeBook(spec.name, spec.math);
        const QString noteId = spec.singleDoc ? "ch1" : QString();
        const QString caseDir = QDir(work).filePath(spec.name);
        QDir().mkpath(caseDir + "/qt");
        QString errQt;
        const auto qtPath = EbookExporter::exportBook(book, noteId, EbookExporter::Format::Pdf, caseDir + "/qt", &errQt);
        if (qtPath.isEmpty()) qFatal("Qt PDF failed for %s: %s", qPrintable(spec.name), qPrintable(errQt));

        QFile::remove(caseDir + "/qt.pdf");
        QFile::copy(qtPath, caseDir + "/qt.pdf");

        QJsonObject entry;
        entry["qt"] = inspectPdfFile(caseDir + "/qt.pdf", spec.searchTerms);

        // Reopen the generated PDF from disk inside EbookReader, verify multi-level outline,
        // jump to the deepest bookmark, close, and reopen to confirm position persistence.
        {
            QJsonObject reopen;
            int navigatedPage = -1;
            int topItems = 0;
            int totalItems = 0;
            {
                EbookReader reader(caseDir + "/qt.pdf", nullptr);
                auto *quick = reader.findChild<QQuickWidget *>();
                if (!quick || !quick->rootObject()) qFatal("Cannot open EbookReader for %s", qPrintable(spec.name));
                reader.resize(800, 600);
                reader.show();
                QElapsedTimer waitClock;
                waitClock.start();
                while (!quick->rootObject()->property("restored").toBool() && waitClock.elapsed() < 10000) waitForEvents(10);
                reopen["opened"] = quick->rootObject()->property("restored").toBool();
                QTreeWidget tree;
                reader.populateOutline(&tree);
                topItems = tree.topLevelItemCount();
                QTreeWidgetItem *deepest = nullptr;
                QList<QTreeWidgetItem *> stack;
                for (int i = 0; i < topItems; ++i) stack.append(tree.topLevelItem(i));
                for (qsizetype i = 0; i < stack.size(); ++i) {
                    auto *it = stack.at(i);
                    ++totalItems;
                    deepest = it;
                    for (int c = 0; c < it->childCount(); ++c) stack.append(it->child(c));
                }
                if (deepest) {
                    const auto target = deepest->data(0, Qt::UserRole + 2);
                    reader.openOutlineTarget(target);
                    waitForEvents(250);
                    navigatedPage = reader.outlinePosition();
                }
                reader.hide();
            }
            {
                EbookReader reopened(caseDir + "/qt.pdf", nullptr);
                auto *quick = reopened.findChild<QQuickWidget *>();
                reopened.resize(800, 600);
                reopened.show();
                QElapsedTimer waitClock;
                waitClock.start();
                while (quick && quick->rootObject() && !quick->rootObject()->property("restored").toBool()
                       && waitClock.elapsed() < 10000) waitForEvents(10);
                waitForEvents(100);
                reopen["reopened"] = quick && quick->rootObject() && quick->rootObject()->property("restored").toBool();
                reopen["restoredPage"] = reopened.outlinePosition();
                reopened.hide();
            }
            reopen["outlineTopItems"] = topItems;
            reopen["outlineTotalItems"] = totalItems;
            reopen["navigatedPage"] = navigatedPage;
            entry["qtReopen"] = reopen;
        }
        report[spec.name] = entry;
    }
    QSettings().setValue("Appearance/mode", "light");
    saveFixture("pdf-report.json", QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Indented)));
    printf("%s\n", QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
    return 0;
}
