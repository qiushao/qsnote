#include "core/EbookExporter.h"
#include "core/SiteNavigationIcons.h"
#include "ui/EbookReader.h"
#include "ui/MarkdownPreview.h"
#include "ui/SiteNavigationIconPicker.h"
#include "ui/SitePreviewDialog.h"
#include <QDir>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPdfWriter>
#include <QSvgRenderer>
#include <QTextDocument>
#include <QTimer>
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
