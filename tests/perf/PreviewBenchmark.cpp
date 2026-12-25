#include "ui/MainWindow.h"
#include "core/DiagramRuntime.h"
#include "core/EbookExporter.h"
#include "core/GraphvizRenderer.h"
#include "core/PyplotRenderer.h"
#include <QApplication>
#include <QClipboard>
#include <QAbstractTextDocumentLayout>
#include <QJsonArray>
#include <QSettings>
#include <QScrollBar>
#include <QTextBlock>
#include "ui/InplacePreview.h"
#include "ui/MarkdownEditor.h"
#include "ui/EditorWorkspace.h"
#include "ui/FindReplaceDialog.h"
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QShortcut>
#include <QTabBar>
#include <QTextEdit>
#include <QTreeWidget>
#include <QWebEngineView>
#include "ui/MarkdownPreview.h"
#include "ui/ReadingView.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QImage>
#include <QJsonDocument>
#include <QTimer>
#include <QSet>
#include <algorithm>
#include <chrono>

static int rssKiB(qint64 pid) {
    QFile file(QString("/proc/%1/status").arg(pid));
    if (file.open(QIODevice::ReadOnly)) {
        for (const auto &line : file.readAll().split('\n')) {
            if (line.startsWith("VmRSS:")) return line.simplified().split(' ').at(1).toInt();
        }
    }
    qFatal("Cannot get process RSS");
}

static QVariant evaluate(QWebEnginePage &page, const QString &code) {
    QEventLoop loop;
    QVariant result;
    page.runJavaScript(code, [&](const QVariant &v) {
        result = v;
        loop.quit();
    });
    loop.exec();
    if (!result.isValid()) qFatal("Preview script failed");
    return result;
}

QVariant evaluate(QWebEngineView &view, const QString &code) {
    return evaluate(*view.page(), code);
}

QWebEngineView &webView(MarkdownPreview &preview) {
    auto *web = preview.findChild<QWebEngineView *>();
    if (!web || web->isVisible() != preview.isVisible()) qFatal("Wrong WebEngine visibility");
    if (preview.isVisible() && web->geometry() != preview.rect()) qFatal("Misaligned WebEngine preview");
    return *web;
}

static void checkEmptyWebPreview(MarkdownPreview &view) {
    if (auto *reader = view.findChild<ReadingView *>()) {
        if (!reader->document()->isEmpty()) qFatal("Stale native content after closing");
        return;
    }
    if (evaluate(webView(view), "document.querySelectorAll('#content h1').length").toInt())
        qFatal("Stale WebEngine content after closing");
}

static double renderTimeout(MarkdownPreview &view, const QString &text, const QString &id, int timeoutMs) {
    QEventLoop loop;
    int completed = -1;
    QObject::connect(&view, &MarkdownPreview::rendered, &loop, [&](int revision) {
        completed = revision;
        loop.quit();
    });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    QElapsedTimer timer;
    timer.start();
    view.setMarkdown(text, id, QDir::currentPath());
    loop.exec();
    if (completed != view.revision()) qFatal("Unexpected preview revision %d", completed);
    return timer.nsecsElapsed() / 1e6;
}

double render(MarkdownPreview &view, const QString &text, const QString &id) {
    return renderTimeout(view, text, id, 30000);
}

static QList<int> scrollPairs(MarkdownPreview &view) {
    auto &web = webView(view);
    QList<int> pairs;
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 40; ++i) {
        QEventLoop loop;
        int line = -1;
        QObject::connect(&view, &MarkdownPreview::sourceLineChanged, &loop, [&](int value) {
            line = value;
            loop.quit();
        });
        view.scrollToLine(137 * i);
        // The preview suppresses its own scroll events for two animation frames.
        evaluate(web, "requestAnimationFrame(() => requestAnimationFrame(() => window.dispatchEvent(new Event('scroll')))); true");
        QTimer::singleShot(2000, &loop, &QEventLoop::quit);
        loop.exec();
        if (line < 0 || qAbs(line - 137 * i) > 2) qFatal("Reverse scroll mismatch %d at %d", line, i);
        pairs << evaluate(web, "scrollY").toInt() << line;
    }
    printf("40 scroll pairs including debounce %lld ms\n", static_cast<long long>(timer.elapsed()));
    return pairs;
}

static void checkArticle(MarkdownPreview &view, const QString &section) {
    auto text = QString("# Start\n\n[[toc]]\n\n[link][ref] and [^one]\n\n- [ ] task\n\n"
                        "## Next\n\nEdit me\n\n[ref]: #start\n\n[^one]: Note\n\n");
    auto &web = webView(view);
    render(view, text, "check");
    evaluate(web, R"JS(
        window.stable = document.querySelector('#content h1');
        getSelection().selectAllChildren(stable);
        true
    )JS");
    text.replace("Edit me", "Updated");
    render(view, text, "check");
    if (!evaluate(web, "stable.isConnected && getSelection().toString() === 'Start'").toBool())
        qFatal("Lost stable selection");
    int taskLine = -1;
    const auto connection = QObject::connect(&view, &MarkdownPreview::taskToggled, [&](int line, bool checked) {
        if (checked) taskLine = line;
    });
    evaluate(web, "document.querySelector('#content input').click(); true");
    QObject::disconnect(connection);
    if (taskLine != 6) qFatal("Task toggle at %d", taskLine);
    text.replace("[ ]", "[x]").replace("[ref]: #start", "[ref]: #next").replace("## Next", "## Next title");
    render(view, text, "check");
    if (!evaluate(web, "document.querySelector('#content input').checked && !!document.getElementById('next-title')").toBool())
        qFatal("Task or anchor mismatch");
    const auto html = evaluate(web, "document.getElementById('content').innerHTML");
    const auto headings = evaluate(web, "JSON.stringify(qsnotePreview.headings())");
    render(view, text, "full");
    if (html != evaluate(web, "document.getElementById('content').innerHTML") ||
        headings != evaluate(web, "JSON.stringify(qsnotePreview.headings())"))
        qFatal("Partial and full preview differ");
    view.setHeadingFoldingEnabled(true);
    evaluate(web, "document.querySelector('.vx-heading-fold-toggle').click(); true");
    text.replace("Updated", "Folded");
    render(view, text, "full");
    if (!evaluate(web, "document.querySelector('.vx-heading-fold-toggle').ariaExpanded === 'false'").toBool())
        qFatal("Lost folded section");
    view.scrollToAnchor("next-title");
    if (!evaluate(web, "document.querySelector('.vx-heading-fold-toggle').ariaExpanded === 'true'").toBool())
        qFatal("Anchor remained folded");
    view.setHeadingFoldingEnabled(false);
    text.remove("[[toc]]");
    text += section.repeated(1500);
    render(view, text, "scroll");
    text.insert(section.size() * 750 + 14, 'x');
    render(view, text, "scroll");
    const auto pairs = scrollPairs(view);
    render(view, text, "reference");
    if (pairs != scrollPairs(view)) qFatal("Scroll positions differ");
}

int benchmarkPreview() {
    qApp->setProperty("nativeReading", false);
    MarkdownPreview view;
    view.resize(1200, 760);
    view.show();
    printf("page startup %.2f ms\n", render(view, "", "blank"));
    auto &web = webView(view);
    QImage image(512, 512, QImage::Format_RGB32);
    image.fill(Qt::blue);
    if (!image.save("sample.png")) qFatal("Cannot create preview fixture");
    evaluate(web, R"JS((() => {
        const transport = qt.webChannelTransport;
        const receive = transport.onmessage;
        transport.onmessage = event => {
            const now = performance.now();
            if (window.stats) {
                if (!stats.received) stats.received = performance.timeOrigin + now;
                stats.bytes += new TextEncoder().encode(event.data).length;
                if (stats.imageStart) {
                    stats.imageMs = now - stats.imageStart;
                    delete stats.imageStart;
                }
            }
            receive.call(transport, event);
        };
        const send = transport.send.bind(transport);
        transport.send = data => {
            if (window.stats && data.includes('sample.png')) stats.imageStart = performance.now();
            send(data);
        };
        const {markdown, graphs} = qsnoteArticle;
        qsnoteArticle.markdown = text => {
            const start = performance.now();
            const root = markdown(text);
            stats.markdownMs = performance.now() - start;
            return root;
        };
        const content = document.getElementById('content');
        const replace = content.replaceChildren.bind(content);
        content.replaceChildren = root => {
            const start = performance.now();
            replace(root);
            stats.domMs = performance.now() - start;
        };
        const replaceNode = Element.prototype.replaceWith;
        Element.prototype.replaceWith = function (...nodes) {
            const start = performance.now();
            replaceNode.apply(this, nodes);
            stats.replaceMs = (stats.replaceMs || 0) + performance.now() - start;
        };
        qsnoteArticle.graphs = async (article, options) => {
            const start = performance.now();
            const rendered = options.diagramRendered;
            options.diagramRendered = (...args) => {
                ++stats.draws;
                rendered(...args);
            };
            await graphs(article, options);
            stats.graphsMs = performance.now() - start;
        };
        return true;
    })())JS");
    const QString section = "## Heading\n\nParagraph with bold **text** for test.\n\n";
    auto text = section.repeated(1500) + "![local](sample.png)\n\n```mermaid\ngraph LR\nA-->B\n```\n";
    for (const auto *phase : {"first", "edit"}) {
        evaluate(web, "window.stats = {bytes: 0, imageMs: 0, draws: 0}");
        const auto start = std::chrono::system_clock::now().time_since_epoch();
        const double total = render(view, text, "note");
        auto stats = evaluate(web, R"JS((() => {
            if (!document.querySelector('#content .diagram svg') ||
                !document.querySelector('#content img[src^="data:image/png"]')) return null;
            return stats;
        })())JS").toMap();
        if (!stats.contains("received") || !stats.contains("graphsMs")) qFatal("Incomplete preview metrics");
        if (stats["draws"].toInt() != (QString(phase) == "first" ? 1 : 0)) qFatal("Unexpected Mermaid render count");
        stats["deliveryMs"] = stats.take("received").toDouble() - std::chrono::duration<double, std::milli>(start).count();
        stats["totalMs"] = total;
        stats["mainKiB"] = rssKiB(QCoreApplication::applicationPid());
        stats["rendererKiB"] = rssKiB(web.page()->renderProcessPid());
        printf("%s %s\n", phase, QJsonDocument::fromVariant(stats).toJson(QJsonDocument::Compact).constData());
        text.insert(section.size() * 750 + 14, 'x');
    }
    const auto original = evaluate(web, "document.querySelector('#content img').src");
    image = image.scaled(128, 128);
    image.fill(Qt::red);
    if (!image.save("sample.png")) qFatal("Cannot replace preview fixture");
    text = text.mid(section.size() * 1499);
    render(view, text, "note");
    if (original == evaluate(web, "document.querySelector('#content img').src") || evaluate(web, "stats.draws").toInt())
        qFatal("Image or diagram cache invalidation failed");
    view.resize(900, 760);
    render(view, text + "resized", "note");
    if (evaluate(web, "stats.draws").toInt() != 1) qFatal("Stale diagram width");
    evaluate(web, R"JS(qsnotePreview.setReaderStyle({theme: 'dark', fontSize: 18, lineHeight: 1.6}); true)JS");
    render(view, text + "theme", "note");
    if (evaluate(web, "stats.draws").toInt() != 2) qFatal("Stale diagram theme");
    if (!QFile::remove("sample.png")) qFatal("Cannot remove preview fixture");
    render(view, text, "other");
    if (evaluate(web, "stats.draws").toInt() != 3 || evaluate(web, "document.querySelector('#content img').hasAttribute('src')").toBool())
        qFatal("Reused resources across documents");
    checkArticle(view, section);
    return 0;
}

static void descendants(qint64 pid, QSet<qint64> &pids);
void waitForEvents(int ms);

int benchmarkNativePreview() {
    qApp->setProperty("nativeReading", QVariant());
    QSettings().setValue("Appearance/mode", "light");
    MarkdownPreview view;
    view.resize(1200, 760);
    view.show();
    printf("native startup %.2f ms\n", render(view, "", "blank"));
    auto *reader = view.findChild<ReadingView *>();
    if (!reader || view.findChild<QWebEngineView *>()) qFatal("Expected native ReadingView by default");

    QImage image(512, 512, QImage::Format_RGB32);
    image.fill(Qt::blue);
    if (!image.save("sample.png")) qFatal("Cannot create native preview fixture");
    const QString section = "## Heading\n\nParagraph with bold **text** for test.\n\n";
    auto text = section.repeated(1500) + "![local](sample.png)\n\n```mermaid\ngraph LR\nA-->B\n```\n";

    const int beforeFirst = reader->diagramDrawCount();
    const double firstMs = render(view, text, "note");
    const int firstDraws = reader->diagramDrawCount() - beforeFirst;
    if (firstDraws != 1 || reader->headings().size() != 1500 || view.findChild<QWebEngineView *>())
        qFatal("Unexpected native first render: draws=%d headings=%d", firstDraws, int(reader->headings().size()));

    QList<double> editSamples;
    const int beforeEdits = reader->diagramDrawCount();
    for (int i = 0; i < 30; ++i) {
        if (i % 2 == 0) text.insert(section.size() * 750 + 14, 'x');
        else text.remove(section.size() * 750 + 14, 1);
        editSamples.append(render(view, text, "note"));
    }
    const int editDraws = reader->diagramDrawCount() - beforeEdits;
    if (editDraws != 0) qFatal("Unchanged Mermaid redrawn %d times during edits", editDraws);
    std::sort(editSamples.begin(), editSamples.end());
    const double medianEdit = editSamples.at(editSamples.size() / 2);
    const double p95Edit = editSamples.at(qMin(int(editSamples.size()) - 1, int(std::ceil(0.95 * editSamples.size())) - 1));
    QSet<qint64> children;
    descendants(QCoreApplication::applicationPid(), children);
    int webProcs = 0;
    for (auto pid : children) {
        if (QFileInfo(QString("/proc/%1/exe").arg(pid)).symLinkTarget().endsWith("/QtWebEngineProcess")) ++webProcs;
    }
    if (webProcs != 0) qFatal("Native preview spawned %d WebEngine processes", webProcs);
    printf("native-first %.2f ms draws %d\n", firstMs, firstDraws);
    printf("native-edit n %d median %.2f ms p95 %.2f ms max %.2f ms draws %d webProcs %d mainKiB %d\n",
           int(editSamples.size()), medianEdit, p95Edit, editSamples.constLast(), editDraws, webProcs,
           rssKiB(QCoreApplication::applicationPid()));

    // Verify local image change invalidates image without redrawing Mermaid.
    auto findFirstFigureImage = [&] {
        for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
            const auto style = block.blockFormat();
            if (style.hasProperty(FigureImage) && !style.hasProperty(DiagramId))
                return style.property(FigureImage).value<QImage>();
        }
        return QImage{};
    };
    const auto blueImg = findFirstFigureImage();
    if (blueImg.size() != QSize(512, 512)) qFatal("Missing initial local figure");
    waitForEvents(20);
    image = image.scaled(128, 128);
    image.fill(Qt::red);
    if (!image.save("sample.png")) qFatal("Cannot replace preview fixture");
    const int drawsBeforeImg = reader->diagramDrawCount();
    const auto tail = text.mid(section.size() * 1499);
    render(view, tail, "note");
    const auto redImg = findFirstFigureImage();
    if (redImg.size() != QSize(128, 128) || reader->diagramDrawCount() != drawsBeforeImg)
        qFatal("Native image or diagram cache invalidation failed");

    // Verify resize and theme invalidation redraw Mermaid.
    const int drawsBeforeResize = reader->diagramDrawCount();
    view.resize(900, 760);
    render(view, tail + "\nresized\n", "note");
    if (reader->diagramDrawCount() - drawsBeforeResize != 1) qFatal("Stale native diagram after resize");
    QSettings().setValue("Appearance/mode", "dark");
    const int drawsBeforeTheme = reader->diagramDrawCount();
    view.applyReaderSettings();
    if (reader->diagramDrawCount() - drawsBeforeTheme != 1) qFatal("Stale native diagram after theme switch");
    QSettings().setValue("Appearance/mode", "light");
    view.applyReaderSettings();

    // Verify non-math multi-diagram & extended Markdown native reading (E04e chart split).
    const QString richDoc =
        "# Title 1\n\n## Title 2\n\n### Title 3\n\n#### Title 4\n\n##### Title 5\n\n###### Title 6\n\n"
        "*italic* ~~strike~~ ==mark== H~2~O x^2^ `code`\n\n---\n\n<!-- more -->\n\n"
        "```mermaid\nflowchart LR\n A[StartNode] --> B[EndNode]\n```\n\n"
        "```markmap\n# MindRoot\n- BranchOne\n```\n\n"
        "```flow\nst=>start: FlowStart\ne=>end: FlowEnd\nst->e\n```\n\n"
        "```wavedrom\n{signal: [{name: 'clk', wave: 'p..'}]}\n```\n\n"
        "```plot\ny = x^2\n```\n\n"
        "```layer-arch\nlayer App\n  box UI\n```\n\n"
        "```cpp\nint answer = 42;\n```\n\n"
        "```python\ndef greet(name):\n    return 'hi ' + name\n```\n";
    render(view, richDoc, "rich");
    reader = view.findChild<ReadingView *>();
    if (!reader || view.findChild<QWebEngineView *>()) qFatal("Rich non-math doc fell back to WebEngine");
    if (reader->headings().size() != 6) qFatal("Expected 6 heading levels, got %d", int(reader->headings().size()));
    bool foundColoredCode = false;
    for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
        if (!block.blockFormat().boolProperty(CodeLine)) continue;
        int coloredRuns = 0;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            if (it.fragment().charFormat().foreground().color() != QColor("#383a42")) ++coloredRuns;
        }
        if (coloredRuns >= 2) foundColoredCode = true;
    }
    if (!foundColoredCode) qFatal("Missing native syntax highlighting in ReadingView code block");
    const auto findSnap = reader->findText();
    const auto findStr = findSnap.value("text").toString();
    if (!findStr.contains("StartNode") || !findStr.contains("MindRoot") || !findStr.contains("italic"))
        qFatal("Missing native diagram or formatted text in findText");
    const auto png = reader->diagramPng("diagram-1");
    const QImage diagImg = QImage::fromData(png, "PNG");
    if (diagImg.isNull() || diagImg.width() < 100) qFatal("Invalid native Mermaid PNG export");
    printf("e04e-native headings %d mermaidPng %dx%d webViews 0\n",
           int(reader->headings().size()), diagImg.width(), diagImg.height());

    // Verify native math rendering in ReadingView (F09) and dynamic switching for fallback-only blocks.
    const QString longPlain = section.repeated(40);
    render(view, longPlain, "switch");
    reader = view.findChild<ReadingView *>();
    if (!reader || view.findChild<QWebEngineView *>()) qFatal("Expected native before adding math");
    view.scrollToLine(80);
    waitForEvents(50);
    const QString withMath = longPlain + "\nInline $a^2 + b^2 = c^2$ and:\n\n$$\n\\int_0^\\infty e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}\n$$\n";
    render(view, withMath, "switch");
    reader = view.findChild<ReadingView *>();
    if (!reader || view.findChild<QWebEngineView *>())
        qFatal("Math unexpectedly fell back to WebEngine");
    const auto mathFound = reader->findText().value("text").toString();
    if (!mathFound.contains("a^2 + b^2 = c^2") || !mathFound.contains("\\sqrt{\\pi}"))
        qFatal("Missing native math text in findText");
    const QString withFallback = longPlain + "\n::: alert-note\nFallback container\n:::\n";
    render(view, withFallback, "switch");
    if (view.findChild<ReadingView *>() || !view.findChild<QWebEngineView *>())
        qFatal("Did not dynamically switch to WebEngine on fallback container");
    waitForEvents(100);
    render(view, longPlain, "switch");
    reader = view.findChild<ReadingView *>();
    if (!reader || view.findChild<QWebEngineView *>())
        qFatal("Did not dynamically switch back to native after removing fallback container");
    if (reader->syncLine(false) < 20) qFatal("Lost scroll position across dynamic backend switch: %d", reader->syncLine(false));
    printf("dynamic-switch Native(Math)->Web->Native OK line %d\n", reader->syncLine(false));
    return 0;
}

static void descendants(qint64 pid, QSet<qint64> &pids) {
    const QDir threads(QString("/proc/%1/task").arg(pid));
    for (const auto &tid : threads.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile file(threads.filePath(tid + "/children"));
        if (!file.open(QIODevice::ReadOnly)) continue;
        for (const auto &child : file.readAll().simplified().split(' ')) {
            const auto id = child.toLongLong();
            if (!id || pids.contains(id)) continue;
            pids.insert(id);
            descendants(id, pids);
        }
    }
}

static qint64 pssKiB(qint64 pid) {
    QFile file(QString("/proc/%1/smaps_rollup").arg(pid));
    if (file.open(QIODevice::ReadOnly)) {
        for (const auto &line : file.readAll().split('\n')) {
            if (line.startsWith("Pss:")) return line.simplified().split(' ').at(1).toLongLong();
        }
    }
    // A renderer may exit between enumerating the process tree and reading its memory.
    QFile status(QString("/proc/%1/status").arg(pid));
    if (!status.exists() || (status.open(QIODevice::ReadOnly) && status.readAll().contains("\nState:\tZ"))) {
        qInfo("PID %lld exited during PSS sampling", pid);
        return -1;
    }
    qFatal("Cannot read PSS for PID %lld", pid);
}

static int pendingTasks(EditorWorkspace *workspace) {
    const auto processes = workspace->findChildren<QProcess *>();
    const auto timers = workspace->findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
    const auto previews = workspace->findChildren<InplacePreview *>();
    return std::count_if(processes.begin(), processes.end(), [](QProcess *p) { return p->state() != QProcess::NotRunning; })
        + std::count_if(timers.begin(), timers.end(), [](QTimer *t) { return t->isActive() && t->isSingleShot(); })
        + std::count_if(previews.begin(), previews.end(), [](InplacePreview *p) { return p->isBusy(); });
}

class PageCounts : public QObject {
public:
    int reading = 0;
    int readingDestroyed = 0;
    int inplace = 0;
    int inplaceDestroyed = 0;
    QSet<QWebEnginePage *> live;

    bool eventFilter(QObject *object, QEvent *event) override {
        // Both pages attach a WebChannel as a child after construction.
        if (event->type() != QEvent::ChildAdded) return false;
        auto *page = qobject_cast<QWebEnginePage *>(object);
        if (!page || live.contains(page)) return false;
        const bool hidden = qobject_cast<InplacePreview *>(page->parent());
        if (!hidden && !qobject_cast<MarkdownPreview *>(page->parent())) return false;
        live.insert(page);
        if (hidden) ++inplace;
        else ++reading;
        connect(page, &QObject::destroyed, this, [this, page, hidden] {
            live.remove(page);
            if (hidden) ++inplaceDestroyed;
            else ++readingDestroyed;
        });
        return false;
    }
};

void waitForEvents(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

int benchmarkInplace() {
    MarkdownEditor editor;
    editor.resize(840, 660);
    editor.setRenderingActive(true);
    editor.show();
    auto *inplace = editor.findChild<InplacePreview *>();
    int cssBytes = 0;
    int requests = 0;
    QObject::connect(inplace, &InplacePreview::stylesheetReady, [&](const QString &css) { cssBytes += css.toUtf8().size(); });
    QObject::connect(inplace, &InplacePreview::renderRequested, [&] { ++requests; });
    QElapsedTimer clock;
    clock.start();
    editor.setText("```cpp\nint value = 42;\n```\n");
    const auto code = editor.document()->findBlockByNumber(1);
    while (code.layout()->formats().size() < 3 && clock.elapsed() < 5000) waitForEvents(5);
    if (inplace->findChild<QWebEnginePage *>() || code.layout()->formats().size() < 3)
        qFatal("Expected native KSyntax highlight with 0 WebEngine pages");
    const auto lightColor = code.layout()->formats().first().format.foreground().color();
    const auto elapsed = clock.elapsed();
    // Verify language aliases (python, pyplot, js, bash, sh) highlight natively with 0 WebEngine pages.
    for (const auto &[lang, snippet] : QList<QPair<QString, QString>>{
             {"python", "def foo(x):\n    return x + 1"},
             {"pyplot", "import matplotlib.pyplot as plt\nplt.plot([1, 2])"},
             {"js", "const total = 42;"},
             {"bash", "if [ -f a ]; then echo hi; fi"},
             {"sh", "for i in 1 2; do echo $i; done"}}) {
        editor.setText("```" + lang + "\n" + snippet + "\n```\n");
        const auto lineBlock = editor.document()->findBlockByNumber(1);
        QElapsedTimer langClock;
        langClock.start();
        while (lineBlock.layout()->formats().size() < 2 && langClock.elapsed() < 3000) waitForEvents(5);
        if (lineBlock.layout()->formats().size() < 2 || inplace->findChild<QWebEnginePage *>())
            qFatal("Missing native highlight for language %s", qPrintable(lang));
    }
    // Verify dark theme switch updates KSyntaxCodeBlockHighlighter colors.
    QSettings().setValue("Appearance/mode", "dark");
    editor.setText("```cpp\nint value = 42;\n```\n");
    editor.reloadSettings();
    const auto darkCode = editor.document()->findBlockByNumber(1);
    QElapsedTimer darkClock;
    darkClock.start();
    while ((darkCode.layout()->formats().size() < 3
            || darkCode.layout()->formats().first().format.foreground().color() == lightColor)
           && darkClock.elapsed() < 3000) {
        waitForEvents(5);
    }
    if (darkCode.layout()->formats().size() < 3
        || darkCode.layout()->formats().first().format.foreground().color() == lightColor)
        qFatal("Dark mode did not update KSyntax code block colors");
    QSettings().setValue("Appearance/mode", "light");
    editor.reloadSettings();
    // Verify native syntax-highlighted code card in live preview uses 0 WebEngine requests.
    editor.setLivePreviewMode(true);
    editor.setText("```cpp\nint value = 42;\n```\n\nparagraph\n");
    editor.findChild<QTextEdit *>("editor")->moveCursor(QTextCursor::End);
    waitForEvents(300);
    while (inplace->isBusy()) waitForEvents(10);
    if (requests != 0 || inplace->findChild<QWebEnginePage *>())
        qFatal("Syntax-highlighted code card unexpectedly triggered WebEngine");
    editor.setLivePreviewMode(false);
    printf("highlightMs %lld nativeWebPages 0 cssBytes %d requests %d\n", elapsed, cssBytes, requests);
    fflush(stdout);
    auto card = [&](const QString &lang, const QString &body, bool valid = true) {
        const int previous = requests;
        const bool local = lang == "math" || lang == "layer-arch" || lang == "plot" || lang == "function-plot"
            || lang == "flow" || lang == "flowchart"
            || lang == "wave" || lang == "wavedrom" || lang == "markmap"
            || (lang == "mermaid" && body == "flowchart LR\nA --> B")
            || (GraphvizRenderer::isGraphvizLanguage(lang) && !DiagramRuntime::graphviz().isEmpty());
        const int expectedRequests = local ? 0 : 1;
        clock.restart();
        editor.setText(lang == "math" ? "$$\n" + body + "\n$$\n" : "```" + lang + "\n" + body + "\n```\n");
        if (local) {
            waitForEvents(400);
            while (inplace->isBusy() && clock.elapsed() < 10000) waitForEvents(10);
        } else {
            while ((requests == previous || inplace->isBusy()) && clock.elapsed() < 10000) waitForEvents(10);
        }
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto previews = vte::BlockPreviewData::get(block);
            if (!previews) continue;
            for (const auto *item : previews->getPreviewData()) {
                if (const auto *image = item->getImageData()) size = image->m_imageSize;
            }
        }
        printf("%s %lld ms %dx%d requests %d cssBytes %d\n", qPrintable(lang), clock.elapsed(), size.width(),
               size.height(), requests - previous, cssBytes);
        fflush(stdout);
        if (requests != previous + expectedRequests || inplace->isBusy() || valid == size.isEmpty()) qFatal("Bad %s card", qPrintable(lang));
    };
    card("math", "x^2");
    if (inplace->findChild<QWebEnginePage *>() || cssBytes != 0)
        qFatal("Native math card unexpectedly created WebEngine page");
    card("math", "x^3");
    if (inplace->findChild<QWebEnginePage *>() || cssBytes != 0)
        qFatal("Second native math card unexpectedly created WebEngine page");
    card("mermaid", "flowchart LR\nA -->", false);
    card("mermaid", "flowchart LR\nA --> B");
    card("dot", "digraph {", false);
    card("dot", "digraph {a -> b}");
    card("flowchart", "st=>start: Start\ne=>end: End\nst->e");
    card("wave", R"({"signal":[{"name":"clk","wave":"p..."}]})");
    card("markmap", "# Root\n- Branch");
    card("layer-arch", "# Application\n- Desktop");
    card("plot", "sin(x)");
    card("function-plot", "{data:[{fn:'cos(x)'}]}");
    return 0;
}

static void checkPreviewMenu(MarkdownPreview &view) {
    view.setFocus();
    auto *surface = QApplication::focusWidget();
    if (!surface || !view.isAncestorOf(surface)) qFatal("Preview did not receive focus");
    QTimer timer;
    bool checked = false;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) return;
        QStringList actions;
        for (const auto *action : menu->actions()) {
            if (action->isEnabled()) actions << action->text();
        }
        menu->close();
        if (!actions.contains("查找阅读内容…") || !actions.contains("跳转到标题…")
            || !actions.contains("阅读设置…") || !actions.contains("标题折叠")) qFatal("Missing preview menu actions");
        checked = true;
    });
    timer.start(20);
    const QPoint pos(30, 30);
    if (auto *reader = view.findChild<ReadingView *>()) {
        QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
        QApplication::sendEvent(reader->viewport(), &event);
    } else {
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                              type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(surface, &click);
        }
    }
    for (int i = 0; !checked && i < 100; ++i) waitForEvents(20);
    if (!checked) qFatal("Missing preview menu");
    printf("Preview focus and context menu passed\n");
}

static void checkPreviewFind(MarkdownPreview &view) {
    view.setHeadingFoldingEnabled(true);
    auto *reader = view.findChild<ReadingView *>();
    auto *web = reader ? nullptr : &webView(view);
    if (reader) reader->expandAll(false);
    else evaluate(*web, "qsnotePreview.expandAll(false); true");
    for (auto *shortcut : view.window()->findChildren<QShortcut *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (shortcut->key() == QKeySequence::Replace) shortcut->activated();
    }
    if (web) evaluate(*web, "true");
    auto *dialog = view.findChild<FindReplaceDialog *>();
    if (!dialog || !dialog->isVisible() || !view.isVisible()) qFatal("Missing preview search");
    auto *tabs = dialog->findChild<QTabBar *>();
    if (tabs->count() != 2 || tabs->currentIndex() != 0 || tabs->isTabEnabled(1)) qFatal("Preview allows replacement");
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto action = [dialog](int index) { dialog->findChild<QPushButton *>(QString("findAction%1").arg(index))->click(); };
    dialog->findChild<QComboBox *>("searchMode")->setCurrentIndex(2);
    query->setEditText("Te.t word");
    action(1);
    const auto selected = reader ? reader->textCursor().selectedText() : evaluate(*web, "getSelection().toString()").toString();
    if (selected != "Test word" || (reader && !reader->textCursor().block().isVisible())) qFatal("Failed to select formatted preview text");
    dialog->close();
    view.showFind();
    if (web) evaluate(*web, "true");
    if (query->currentText() != "Test word") qFatal("Missing preview selection");
    auto *selection = dialog->findChild<QCheckBox *>("inSelection");
    selection->setChecked(true);
    action(2);
    if (!dialog->findChild<QLabel *>("findResult")->text().startsWith("1 ")) qFatal("Invalid preview selection count");
    selection->setChecked(false);
    action(3);
    auto *results = view.window()->findChild<QTreeWidget *>("findResults");
    if (!results || results->topLevelItem(0)->childCount() != 100) qFatal("Invalid preview results");
    results->itemActivated(results->topLevelItem(0)->child(99), 0);
    if (reader ? reader->textCursor().selectionStart() != reader->toPlainText().lastIndexOf("Test word")
               : !evaluate(*web, "getSelection().anchorNode.parentElement === document.querySelectorAll('#content p')[99]").toBool())
        qFatal("Preview result navigation failed");
    view.setHeadingFoldingEnabled(false);
}

static void waitForPreview(MarkdownPreview &view, const int &last, int step) {
    for (int i = 0; last != view.revision() && i < 250; ++i) waitForEvents(20);
    if (last != view.revision()) qFatal("Pending preview at step %d", step);
}

QString readFixture(const QString &fileName) {
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read %s", qPrintable(fileName));
    return QString::fromUtf8(file.readAll());
}

void saveFixture(const QString &fileName, const QString &text) {
    QFile file(fileName);
    const auto bytes = text.toUtf8();
    if (!file.open(QIODevice::NewOnly | QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
        qFatal("Cannot save %s", qPrintable(fileName));
}

static void captureWeb(QWebEngineView &view, const QString &mode) {
    evaluate(view, R"JS(
        document.getAnimations().forEach(a => { a.pause(); a.currentTime = 0; });
        window.captureReady = false;
        document.fonts.ready.then(() => requestAnimationFrame(() =>
            requestAnimationFrame(() => window.captureReady = true)));
        true
    )JS");
    const QString ready = "window.captureReady && [...document.images].every(img => img.complete && img.naturalWidth > 0)";
    for (int i = 0; i < 250 && !evaluate(view, ready).toBool(); ++i) waitForEvents(20);
    if (!evaluate(view, ready).toBool()) qFatal("Unfinished %s assets", qPrintable(mode));
    waitForEvents(150);
    if (!view.grab().save(mode + ".png")) qFatal("Cannot save web screenshot");
    const auto metrics = evaluate(view, R"JS((() => {
        const root = document.getElementById('content') || document.body;
        const blocks = [...root.querySelectorAll('h1,h2,h3,p,li,pre,table,tr,figure,img,.diagram,eqn,blockquote,aside,details')];
        const selection = getSelection();
        selection.selectAllChildren(root.querySelector('article h1'));
        const selected = selection.toString();
        selection.removeAllRanges();
        return JSON.stringify({
            text: root.innerText,
            selected,
            font: getComputedStyle(root.querySelector('article')).fontFamily,
            blocks: blocks.map(node => {
                const r = node.getBoundingClientRect();
                return [node.tagName, node.id, node.dataset.sourceLine, r.x, r.y, r.width, r.height];
            }),
            images: [...root.querySelectorAll('img')].map(img => [img.alt, img.naturalWidth, img.naturalHeight])
        });
    })())JS").toString();
    saveFixture(mode + ".json", metrics);
}

static void captureEditor(QTextEdit *editor, const QString &mode) {
    saveFixture(mode + ".txt", editor->toPlainText());
    if (!editor->grab().save(mode + ".png")) qFatal("Cannot save editor screenshot");
    QJsonArray blocks;
    auto *document = editor->document();
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        const auto rect = document->documentLayout()->blockBoundingRect(block);
        blocks.append(QJsonArray{block.blockNumber(), block.position(), block.length(), rect.x(), rect.y(), rect.width(), rect.height()});
    }
    QTextCursor cursor(document);
    cursor.select(QTextCursor::BlockUnderCursor);
    const QJsonObject metrics{{"blocks", blocks}, {"selected", cursor.selectedText()},
                              {"selection", QJsonArray{cursor.selectionStart(), cursor.selectionEnd()}},
                              {"font", editor->font().toString()}, {"dpi", editor->logicalDpiY()}};
    saveFixture(mode + ".json", QString::fromUtf8(QJsonDocument(metrics).toJson(QJsonDocument::Compact)));
}

int probeReadingTasks(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    const QString source = "# 任务 🌱\n\n说明\n\n- [ ] 编写**正文**\n  - [x] 准备示例\n  - 普通条目\n";
    saveFixture("tasks.md", source);
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    auto *workspace = window.findChild<EditorWorkspace *>();
    workspace->openExternalFile(QDir::current().absoluteFilePath("tasks.md"));
    auto *preview = workspace->findChild<MarkdownPreview *>();
    auto *editor = workspace->findChild<QTextEdit *>("editor");
    auto *reader = preview->findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview->findChild<QWebEngineView *>()) == native) qFatal("Wrong backend");
    int last = -1;
    QObject::connect(preview, &MarkdownPreview::rendered, &window, [&](int revision) { last = revision; });
    waitForPreview(*preview, last, 0);
    int count = 0;
    QObject::connect(preview, &MarkdownPreview::taskToggled, &window, [&](int line, bool checked) {
        if (line != 4 + count || checked != (count == 0)) qFatal("Unexpected toggle %d %d", line, checked);
        ++count;
    });
    auto check = [&](const QString &text, const QString &phase) {
        for (int i = 0; i < 150 && !preview->matchesDocument(text, workspace->currentNoteId()); ++i) waitForEvents(10);
        waitForPreview(*preview, last, count);
        if (editor->toPlainText() != text || !preview->matchesDocument(text, workspace->currentNoteId()))
            qFatal("%s source mismatch: %s", qPrintable(phase), qPrintable(editor->toPlainText()));
        waitForEvents(100);
        if (!preview->grab().save(phase + ".png")) qFatal("Cannot capture task");
        printf("%s %d %d\n", qPrintable(phase), last, count);
        fflush(stdout);
    };
    check(source, "initial");
    auto changed = source;
    for (int i = 0; i < 2; ++i) {
        if (reader) {
            const auto cursor = reader->document()->find(i ? "准备示例" : "编写");
            const auto point = reader->cursorRect(cursor).center();
            const QPoint pos(i ? 110 : 70, point.y());
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, reader->viewport()->mapToGlobal(pos), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(reader->viewport(), &click);
            }
        } else {
            evaluate(webView(*preview), QString("document.querySelectorAll('#content input')[%1].click(); true").arg(i));
        }
        changed[changed.indexOf(i ? "[x] 准备" : "[ ] 编写") + 1] = i ? ' ' : 'x';
        check(changed, i ? "child" : "parent");
    }
    editor->undo();
    check(QString(source).replace("[ ] 编写", "[x] 编写"), "undo-child");
    editor->undo();
    check(source, "restored");
    if (count != 2 || readFixture("tasks.md") != source) qFatal("Wrong task count or source on disk");
    return 0;
}

int probeReadingActions(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    MarkdownPreview preview;
    preview.resize(700, 500);
    preview.show();
    preview.setFocus();
    QImage image(600, 180, QImage::Format_RGB32);
    image.fill(QColor("#268754"));
    if (!image.save("sample.png")) qFatal("Cannot create image");
    const QString code = "  a < b\n\n中文 & C\n";
    const QString source = "[本地](next%20note.md#part) [跳转](#target)\n\n![图](sample.png =180x)\n\n```text\n" + code
            + "```\n\n" + QString("段落\n\n").repeated(20) + "## Target\n\n" + QString("End\n\n").repeated(20);
    render(preview, source, "actions");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native) qFatal("Wrong backend");
    auto *web = native ? nullptr : &webView(preview);
    auto click = [&](const QPoint &pos, const QString &selector) {
        if (native || selector == "article .code-copy") {
            auto *surface = native ? reader->viewport()->childAt(pos) : web->focusProxy();
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
        } else {
            evaluate(*web, "document.querySelector('" + selector + "').click(); true");
        }
        waitForEvents(180);
    };
    waitForEvents(200);
    if (!preview.grab().save("initial.png")) qFatal("Cannot capture initial");
    QUrl local;
    QObject::connect(&preview, &MarkdownPreview::localLinkActivated, &preview, [&](const QUrl &url) { local = url; });
    click({32, 46}, "article a");
    if (local.toLocalFile() != QDir::current().absoluteFilePath("next note.md") || local.fragment() != "part")
        qFatal("Wrong local URL: %s", qPrintable(local.toString()));
    click({60, 100}, "article img");
    if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
    auto enlarged = [&] {
        const auto snapshot = preview.grab().toImage();
        return snapshot.pixelColor(350, 250) == QColor("#268754");
    };
    if (!enlarged()) qFatal("Missing enlarged image");
    click({350, 250}, "dialog img");
    if (enlarged()) qFatal("Image viewer remained open");
    preview.setFocus();
    waitForEvents(100);
    QApplication::clipboard()->clear();
    click({644, 208}, "article .code-copy");
    if (QApplication::clipboard()->text() != code) qFatal("Wrong code: %s", qPrintable(QApplication::clipboard()->text()));
    if (!preview.grab().save("copied.png")) qFatal("Cannot capture copy");
    click({72, 46}, "article a:nth-of-type(2)");
    int line = -1;
    preview.querySyncLine(false, [&](int value) { line = value; });
    for (int i = 0; i < 100 && line < 0; ++i) waitForEvents(10);
    if (line != source.left(source.indexOf("## Target")).count('\n')) qFatal("Wrong fragment line %d", line);
    render(preview, "```\n" + code + "```\n\n![图](sample.png)\n", "plain");
    waitForEvents(180);
    QApplication::clipboard()->clear();
    click({644, 52}, "article .code-copy");
    if (QApplication::clipboard()->text() != code) qFatal("Wrong unlabelled code");
    click({60, 250}, "article img");
    if (!preview.grab().save("natural.png")) qFatal("Cannot capture natural image");
    if (!enlarged()) qFatal("Missing natural image");
    click({350, 250}, "dialog img");
    printf("%s local URL and fragment OK, zoom open/close OK, code %d UTF-16 units, anchor line %d\n", qPrintable(backend), int(code.size()), line);
    return 0;
}

int probeReadingModes(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    const auto source = QString("## 标题\n\nTest **word**\n\n").repeated(60);
    saveFixture("modes.md", source);
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    auto *workspace = window.findChild<EditorWorkspace *>();
    workspace->openExternalFile(QDir::current().absoluteFilePath("modes.md"));
    auto *preview = workspace->findChild<MarkdownPreview *>();
    auto *editor = workspace->findChild<QTextEdit *>("editor");
    auto *markdown = workspace->findChild<MarkdownEditor *>();
    if (bool(preview->findChild<ReadingView *>()) != native || bool(preview->findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend");
    int last = -1;
    QObject::connect(preview, &MarkdownPreview::rendered, &window, [&](int revision) { last = revision; });
    waitForPreview(*preview, last, 0);
    auto mode = [&](const char *button) {
        workspace->findChild<QPushButton *>(button)->click();
        waitForEvents(300);
        if (preview->isVisible()) waitForPreview(*preview, last, 1);
    };
    mode("editMode");
    QTextCursor cursor(editor->document()->findBlockByNumber(82));
    cursor.insertText("保留选区 ");
    cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor, 5);
    editor->setTextCursor(cursor);
    const auto edited = editor->toPlainText();
    auto checkEdit = [&] {
        if (editor->toPlainText() != edited || editor->textCursor().selectedText() != "保留选区 " || !editor->document()->isUndoAvailable())
            qFatal("Lost edit or selection: %s", qPrintable(editor->textCursor().selectedText()));
    };
    mode("splitMode");
    checkEdit();
    mode("previewMode");
    preview->scrollToLine(80);
    auto check = [&](const QString &phase, bool full) {
        waitForEvents(250);
        int line = -1;
        if (!preview->querySyncLine(false, [&](int value) { line = value; })) qFatal("No sync line");
        for (int i = 0; i < 100 && line < 0; ++i) waitForEvents(10);
        if (line != 80 || full != window.isFullScreen() || !preview->isVisible() || editor->isVisible()
            || full != window.findChild<QPushButton *>("fullScreenOutline")->isVisible())
            qFatal("Unexpected %s line %d full %d", qPrintable(phase), line, window.isFullScreen());
        checkEdit();
        if (!window.grab().save(phase + ".png")) qFatal("Cannot capture modes");
        printf("%s %s %dx%d line %d\n", qPrintable(backend), qPrintable(phase), preview->width(), preview->height(), line);
    };
    check("reading", false);
    const auto size = preview->size();
    mode("fullScreenPreview");
    check("full", true);
    if (!QApplication::focusWidget() || !preview->isAncestorOf(QApplication::focusWidget())) qFatal("Missing full-screen focus");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(QApplication::focusWidget(), &escape);
    check("restored", false);
    if (preview->size() != size) qFatal("Preview size changed after full screen");
    mode("editMode");
    checkEdit();
    if (preview->isVisible() || !editor->isVisible() || qAbs(markdown->topSourceLine() - 80) > 1)
        qFatal("Editor returned to line %d", markdown->topSourceLine());
    editor->undo();
    if (editor->toPlainText() != source) qFatal("Undo failed after full screen");
    printf("Editor line %d, selection, source and undo OK\n", markdown->topSourceLine());
    return 0;
}

int probeReadingGraphics(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    qApp->setProperty("nativeReading", backend == "native");
    const QString source = "公式 $12345$。\n\n```mermaid\nflowchart LR\n A[Start] --> B[End]\n```\n";
    saveFixture("graphics.md", source);
    MarkdownPreview preview;
    preview.resize(900, 520);
    preview.show();
    render(preview, source, "graphics");
    if (preview.findChild<ReadingView *>()) qFatal("Unexpected native graphics");
    auto &web = webView(preview);
    waitForEvents(180);
    const auto data = evaluate(web, R"JS((() => {
        const svg = document.querySelector('.diagram svg');
        const box = svg.viewBox.baseVal;
        const r = svg.getBoundingClientRect();
        return [document.querySelector('.katex-mathml').textContent, qsnotePreview.findText().text,
                r.x+r.width/2, r.y+r.height/2, Math.ceil(box.width)*2, Math.ceil(box.height)*2];
    })())JS").toList();
    if (data.size() != 6 || !data[0].toString().contains("12345") || data[1].toString().count("12345") != 1)
        qFatal("Formula search duplication: %s", qPrintable(data.value(1).toString()));
    preview.showFind();
    evaluate(web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    dialog->findChild<QComboBox *>("findText")->setEditText("12345");
    dialog->findChild<QPushButton *>("findAction2")->click();
    if (!dialog->findChild<QLabel *>("findResult")->text().startsWith("1 ")) qFatal("Wrong formula match count");
    dialog->close();
    if (!preview.grab().save("reading.png")) qFatal("Cannot capture graphics");
    const auto path = QDir::current().absoluteFilePath("saved.png");
    QTimer timer;
    bool requested = false;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
            for (auto *action : menu->actions()) {
                if (action->text() == "保存图片…") {
                    action->trigger();
                    menu->close();
                    return;
                }
            }
            qFatal("Missing save action");
        }
        if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
            file->findChild<QLineEdit *>("fileNameEdit")->setText(path);
            static_cast<QDialog *>(file)->accept();
            requested = true;
            timer.stop();
        }
    });
    timer.start(30);
    preview.setFocus();
    auto *surface = web.focusProxy();
    const QPoint pos(data[2].toInt(), data[3].toInt());
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                          type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &click);
    }
    for (int i = 0; i < 250 && !QFileInfo::exists(path); ++i) waitForEvents(20);
    const QImage saved(path);
    if (!requested || saved.isNull() || saved.size() != QSize(data[4].toInt(), data[5].toInt()))
        qFatal("Invalid saved diagram %dx%d", saved.width(), saved.height());
    printf("requested %s actual WebEngine formula 1 saved %dx%d\n", qPrintable(backend), saved.width(), saved.height());
    return 0;
}

int probeReadingPlantUml(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);
    MarkdownPreview preview;
    preview.resize(700, 520);
    preview.show();
    preview.setFocus();

    const QString body = "Alice -> Bob: Hi";
    const QString aliasDoc = "# PlantUML\n\n```puml\n" + body + "\n```\n\n```plantuml\n@startuml\n" + body + "\n@enduml\n```\n";
    render(preview, aliasDoc, "alias");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native) qFatal("Wrong backend after PlantUML");
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");

    auto diagramRects = [&] {
        QList<QRectF> rects;
        if (native) {
            const int scroll = reader->verticalScrollBar()->value();
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                if (!style.hasProperty(FigureImage)) continue;
                const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
                rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
            }
        } else {
            const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram img')].map(img => {
                const r = img.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : list) {
                const auto values = entry.toList();
                rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
            }
        }
        return rects;
    };

    const auto rects = diagramRects();
    if (rects.size() != 2) qFatal("Expected 2 PlantUML diagrams, got %lld", qlonglong(rects.size()));
    for (int i = 0; i < rects.size(); ++i) {
        printf("alias %d %.2f %.2f %.2f %.2f\n", i, rects[i].x(), rects[i].y(), rects[i].width(), rects[i].height());
    }
    fflush(stdout);

    // Search must not match rendered PlantUML source, only visible text.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("Alice").startsWith("0 ")) qFatal("Search matched PlantUML source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("PlantUML").startsWith("1 ")) qFatal("Search missed heading: %s", qPrintable(resultLabel->text()));
    dialog->close();

    // Left-click zoom open and close.
    auto clickLeft = [&](const QPoint &pos, const QString &selector) {
        if (native) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
        } else {
            evaluate(*web, "document.querySelector('" + selector + "').click(); true");
        }
        waitForEvents(180);
    };
    clickLeft(rects[0].center().toPoint(), ".diagram img");
    if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
    auto nativeZoomOpen = [&] {
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        return viewer && viewer->isVisible();
    };
    const bool zoomOpen = native ? nativeZoomOpen()
                                 : evaluate(*web, "!!document.querySelector('dialog.image-viewer[open] img')").toBool();
    if (!zoomOpen) qFatal("PlantUML zoom viewer did not open");
    clickLeft(preview.rect().center(), "dialog.image-viewer img");
    const bool zoomClosed = native ? !nativeZoomOpen()
                                   : evaluate(*web, "!document.querySelector('dialog.image-viewer[open]')").toBool();
    if (!zoomClosed) qFatal("PlantUML zoom viewer did not close");

    // Right-click menu helper for Copy Image and Save Image.
    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        QTimer timer;
        bool triggered = false;
        bool saved = savePath.isEmpty();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions()) {
                    if (action->text() == actionText) {
                        action->trigger();
                        triggered = true;
                        menu->close();
                        if (saved) timer.stop();
                        return;
                    }
                }
                QStringList names;
                for (auto *action : menu->actions()) names << action->text();
                qFatal("Missing context menu action: %s (got: %s, diagramId=%s)", qPrintable(actionText), qPrintable(names.join(", ")),
                       native ? qPrintable(reader->diagramIdAt(pos)) : "web");
            }
            if (!savePath.isEmpty()) {
                if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                    static_cast<QDialog *>(file)->accept();
                    saved = true;
                    timer.stop();
                }
            }
        });
        timer.start(25);
        preview.setFocus();
        if (native) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(reader->viewport(), &event);
        } else {
            auto *surface = web->focusProxy();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                                  type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &click);
            }
        }
        for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
        timer.stop();
        if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
    };

    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied PlantUML image");
    printf("copied %dx%d\n", copied.width(), copied.height());

    const auto savedPath = QDir::current().absoluteFilePath("saved.png");
    triggerMenu(rects[1].center().toPoint(), "保存图片…", savedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(savedPath); ++i) waitForEvents(15);
    const QImage savedImage(savedPath);
    if (savedImage.isNull()) qFatal("Missing saved PlantUML image");
    printf("saved %dx%d\n", savedImage.width(), savedImage.height());

    // Narrow viewport scaling.
    const QString wideDoc = "```plantuml\nAlice -> Bob: First long message across participants\n"
                            "Bob -> Charlie: Second long message across participants\n"
                            "Charlie -> Dave: Third long message\n```\n";
    preview.resize(300, 520);
    render(preview, wideDoc, "narrow");
    waitForEvents(180);
    const auto narrowRects = diagramRects();
    if (narrowRects.size() != 1 || narrowRects[0].width() > 270) qFatal("Wide PlantUML did not scale in narrow viewport");
    if (!preview.grab().save("narrow.png")) qFatal("Cannot capture narrow");
    printf("narrow %.2f %.2f %.2f %.2f\n", narrowRects[0].x(), narrowRects[0].y(), narrowRects[0].width(), narrowRects[0].height());
    preview.resize(700, 520);
    waitForEvents(120);

    // Dark theme without re-running PlantUML, then syntax error in dark and light themes.
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("dark.png")) qFatal("Cannot capture dark");

    const QString badDoc = "```puml\n@startuml\ninvalid ???\n@enduml\n```\n";
    render(preview, badDoc, "bad");
    waitForEvents(180);
    if (!preview.grab().save("error-dark.png")) qFatal("Cannot capture error-dark");
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram image on error");

    auto printErrorLayout = [&](const char *phase) {
        if (native) {
            QRectF errorRect;
            QString errorText;
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                const auto r = reader->document()->documentLayout()->blockBoundingRect(block);
                if (style.hasProperty(RawCodeHeight)) {
                    const QRectF panel(r.x() + style.leftMargin() - 16, r.y() - 16, r.width() + 32, style.doubleProperty(RawCodeHeight));
                    printf("%s PRE %.2f %.2f %.2f %.2f\n", phase, panel.x(), panel.y(), panel.width(), panel.height());
                } else if (!style.boolProperty(CodeLine) && !block.text().isEmpty()) {
                    const QRectF line(r.x(), r.y(), r.width(), block.layout()->lineCount() * style.lineHeight());
                    errorRect = errorRect.isNull() ? line : errorRect.united(line);
                    if (errorText.isEmpty()) errorText = block.text().left(40);
                }
            }
            if (!errorRect.isNull()) {
                printf("%s P %.2f %.2f %.2f %.2f\n", phase, errorRect.x(), errorRect.y(), errorRect.width(), errorRect.height());
            }
        } else {
            const auto items = evaluate(*web, R"JS([...document.querySelectorAll('#content article pre, #content article p.render-error')].map(el => {
                const r = el.getBoundingClientRect();
                return [el.tagName, r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : items) {
                const auto v = entry.toList();
                printf("%s %s %.2f %.2f %.2f %.2f\n", phase, qPrintable(v[0].toString()), v[1].toDouble(), v[2].toDouble(),
                       v[3].toDouble(), v[4].toDouble());
            }
        }
        fflush(stdout);
    };
    printErrorLayout("err-dark");

    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("invalid ???").startsWith("1 ")) qFatal("Search missed error source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("图表渲染失败").startsWith("1 ")) qFatal("Search missed error message: %s", qPrintable(resultLabel->text()));
    if (!countMatches("Syntax Error").startsWith("1 ")) qFatal("Search missed Syntax Error: %s", qPrintable(resultLabel->text()));
    dialog->close();

    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("error-light.png")) qFatal("Cannot capture error-light");
    printErrorLayout("err-light");

    // Recovery after error.
    render(preview, "```plantuml\n" + body + "\n```\n", "recovered");
    waitForEvents(180);
    const auto recoveredRects = diagramRects();
    if (recoveredRects.size() != 1) qFatal("Did not recover from PlantUML error");
    if (!preview.grab().save("recovered.png")) qFatal("Cannot capture recovered");

    // External !include refresh.
    auto writeInclude = [](const QByteArray &text) {
        QFile file("body.inc");
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size()) qFatal("Cannot write body.inc");
    };
    const QString includeDoc = "```puml\n!include body.inc\n```\n";
    writeInclude("Alice -> Bob: Before\n");
    render(preview, includeDoc, "ext");
    waitForEvents(180);
    const auto beforeRects = diagramRects();
    if (beforeRects.size() != 1) qFatal("Missing include before diagram");
    const auto beforePath = QDir::current().absoluteFilePath("before.png");
    triggerMenu(beforeRects[0].center().toPoint(), "保存图片…", beforePath);
    for (int i = 0; i < 200 && !QFileInfo::exists(beforePath); ++i) waitForEvents(15);

    writeInclude("Alice -> Bob: After\n");
    preview.cancelPyplot();
    render(preview, includeDoc, "ext");
    waitForEvents(180);
    const auto afterRects = diagramRects();
    if (afterRects.size() != 1) qFatal("Missing include after diagram");
    const auto afterPath = QDir::current().absoluteFilePath("after.png");
    triggerMenu(afterRects[0].center().toPoint(), "保存图片…", afterPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(afterPath); ++i) waitForEvents(15);
    printf("include before/after saved\n");
    fflush(stdout);

    // Cancel and real 30 s timeout using slow/plantuml.
    const auto originalPath = qgetenv("PATH");
    if (!QFile::exists("slow/plantuml")) qFatal("Missing slow/plantuml");
    qputenv("PATH", QDir::current().absoluteFilePath("slow").toLocal8Bit() + ':' + originalPath);
    QFile::remove("process.pid");
    preview.setMarkdown("```plantuml\nAlice -> Bob: cancel\n```\n", "cancel", QDir::currentPath());
    QFile pidFile("process.pid");
    for (int i = 0; !pidFile.exists() && i < 300; ++i) waitForEvents(10);
    if (!pidFile.open(QIODevice::ReadOnly)) qFatal("No PlantUML process to cancel");
    const auto procDir = "/proc/" + QString::fromLocal8Bit(pidFile.readAll().trimmed());
    pidFile.close();
    if (!QFileInfo::exists(procDir)) qFatal("Missing active PlantUML process");
    render(preview, "# Cancelled\n", "after-cancel");
    waitForEvents(300);
    if (QFileInfo::exists(procDir)) qFatal("PlantUML process survived cancel");
    printf("cancelled OK\n");
    fflush(stdout);

    QFile::remove("process.pid");
    QElapsedTimer clock;
    clock.start();
    renderTimeout(preview, "```puml\nAlice -> Bob: timeout\n```\n", "timeout", 40000);
    const auto timeoutMs = clock.elapsed();
    if (timeoutMs < 28000) qFatal("Unexpected timeout duration %lld", timeoutMs);
    waitForEvents(180);
    if (!preview.grab().save("timeout.png")) qFatal("Cannot capture timeout");
    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("PlantUML 渲染超时").startsWith("1 ")) qFatal("Missing timeout message: %s", qPrintable(resultLabel->text()));
    dialog->close();
    printf("timeout %lld ms\n", timeoutMs);
    fflush(stdout);

    qputenv("PATH", originalPath);
    render(preview, "```puml\n" + body + "\n```\n", "final");
    waitForEvents(180);
    const auto finalRects = diagramRects();
    if (finalRects.size() != 1) qFatal("Missing final diagram after timeout");
    const auto finalPath = QDir::current().absoluteFilePath("final.png");
    triggerMenu(finalRects[0].center().toPoint(), "保存图片…", finalPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(finalPath); ++i) waitForEvents(15);

    // Count invocations for duplicate fences and mixed fallback without duplicate execution.
    if (!QFile::exists("count/plantuml")) qFatal("Missing count/plantuml");
    qputenv("PATH", QDir::current().absoluteFilePath("count").toLocal8Bit() + ':' + originalPath);
    auto readCalls = [] {
        QFile log("calls.log");
        if (!log.open(QIODevice::ReadOnly)) return 0;
        return int(log.readAll().split('\n').size()) - 1;
    };
    QFile::remove("calls.log");
    render(preview, "```puml\n" + body + "\n```\n\n```plantuml\n" + body + "\n```\n", "dup");
    if (diagramRects().size() != 2) qFatal("Missing duplicate diagrams");
    const int dupCalls = readCalls();

    QFile::remove("calls.log");
    MarkdownPreview mixed;
    mixed.resize(700, 520);
    mixed.show();
    render(mixed, "$x$\n\n```puml\n" + body + "\n```\n", "mixed");
    if (mixed.findChild<ReadingView *>() || !mixed.findChild<QWebEngineView *>()) qFatal("Mixed document did not fall back to WebEngine");
    if (evaluate(webView(mixed), "document.querySelectorAll('.diagram img').length").toInt() != 1) qFatal("Missing mixed PlantUML image");
    const int fallbackCalls = readCalls();
    printf("calls dup %d fallback %d\n", dupCalls, fallbackCalls);
    if (fallbackCalls != 1) qFatal("Duplicate PlantUML execution on fallback: %d", fallbackCalls);
    return 0;
}

int probeReadingPyplot(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);

    const auto notebook = QDir::current().absoluteFilePath("notebook");
    const auto subdir = QDir::current().absoluteFilePath("notebook/sub");
    const auto outside = QDir::current().absoluteFilePath("outside");
    const auto interpA = QDir::current().absoluteFilePath("bin/python-a");
    const auto interpB = QDir::current().absoluteFilePath("bin/python-b");
    const auto slowPy = QDir::current().absoluteFilePath("slow/python");
    const auto logA = QDir::current().absoluteFilePath("py-a.log");
    const auto logB = QDir::current().absoluteFilePath("py-b.log");
    const auto slowLog = QDir::current().absoluteFilePath("slow.log");
    const auto plantLog = QDir::current().absoluteFilePath("plant.log");
    auto countLines = [](const QString &path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return 0;
        return int(f.readAll().split('\n').size()) - 1;
    };
    auto resetLogs = [&] {
        QFile::remove(logA);
        QFile::remove(logB);
        QFile::remove(slowLog);
        QFile::remove(plantLog);
    };
    auto writeData = [&](const QByteArray &text) {
        QFile f(subdir + "/data.txt");
        if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size()) qFatal("Cannot write data.txt");
    };
    auto renderDoc = [](MarkdownPreview &view, const QString &text, const QString &id, const QString &dir, const QString &root, int timeoutMs = 30000) {
        QEventLoop loop;
        int completed = -1;
        QObject::connect(&view, &MarkdownPreview::rendered, &loop, [&](int revision) {
            completed = revision;
            loop.quit();
        });
        QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
        view.setMarkdown(text, id, dir, root);
        loop.exec();
        if (completed != view.revision()) qFatal("Unexpected pyplot preview revision %d (expected %d)", completed, view.revision());
    };
    auto waitNextRendered = [](MarkdownPreview &view, int timeoutMs = 30000) {
        QEventLoop loop;
        int completed = -1;
        QObject::connect(&view, &MarkdownPreview::rendered, &loop, [&](int revision) {
            completed = revision;
            loop.quit();
        });
        QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
        loop.exec();
        if (completed != view.revision()) qFatal("Unexpected refreshed revision %d", completed);
    };

    writeData("1.0\n");
    PyplotEnvironment::instance().setEnabled(true);
    PyplotEnvironment::instance().setInterpreter(interpA);

    const QString plotCode =
        "import matplotlib.pyplot as plt\n"
        "with open('data.txt', encoding='utf-8') as f:\n"
        "    v = float(f.read().strip())\n"
        "plt.figure(figsize=(2, 1.5))\n"
        "plt.plot([0, 1], [0, v])\n";
    const QString plotDoc = "# Pyplot\n\n```pyplot\n" + plotCode + "```\n";

    {
    MarkdownPreview preview;
    preview.resize(700, 520);
    preview.show();
    preview.setFocus();

    resetLogs();
    renderDoc(preview, plotDoc, "plot", subdir, notebook);
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native) qFatal("Wrong backend after Pyplot");
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");
    if (countLines(logA) != 1) qFatal("Expected 1 python call on initial render, got %d", countLines(logA));

    auto diagramRects = [&] {
        QList<QRectF> rects;
        if (native) {
            const int scroll = reader->verticalScrollBar()->value();
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                if (!style.hasProperty(FigureImage)) continue;
                const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
                rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
            }
        } else {
            const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram img')].map(img => {
                const r = img.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : list) {
                const auto values = entry.toList();
                rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
            }
        }
        return rects;
    };

    const auto rects = diagramRects();
    if (rects.size() != 1) qFatal("Expected 1 Pyplot diagram");
    printf("plot %.2f %.2f %.2f %.2f\n", rects[0].x(), rects[0].y(), rects[0].width(), rects[0].height());
    fflush(stdout);

    // Search must not match rendered pyplot source.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("matplotlib").startsWith("0 ")) qFatal("Search matched pyplot source");
    if (!countMatches("Pyplot").startsWith("1 ")) qFatal("Search missed heading");
    dialog->close();

    // Zoom open/close.
    auto clickLeft = [&](const QPoint &pos, const QString &selector) {
        if (native) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
        } else {
            evaluate(*web, "document.querySelector('" + selector + "').click(); true");
        }
        waitForEvents(180);
    };
    auto nativeZoomOpen = [&] {
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        return viewer && viewer->isVisible();
    };
    clickLeft(rects[0].center().toPoint(), ".diagram img");
    if (!(native ? nativeZoomOpen() : evaluate(*web, "!!document.querySelector('dialog.image-viewer[open] img')").toBool()))
        qFatal("Pyplot zoom did not open");
    clickLeft(preview.rect().center(), "dialog.image-viewer img");
    if (native ? nativeZoomOpen() : evaluate(*web, "!!document.querySelector('dialog.image-viewer[open]')").toBool())
        qFatal("Pyplot zoom did not close");

    // Copy & Save Image via context menu.
    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        QTimer timer;
        bool triggered = false;
        bool saved = savePath.isEmpty();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions()) {
                    if (action->text() == actionText) {
                        action->trigger();
                        triggered = true;
                        menu->close();
                        if (saved) timer.stop();
                        return;
                    }
                }
                qFatal("Missing context menu action: %s", qPrintable(actionText));
            }
            if (!savePath.isEmpty()) {
                if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                    static_cast<QDialog *>(file)->accept();
                    saved = true;
                    timer.stop();
                }
            }
        });
        timer.start(25);
        preview.setFocus();
        if (native) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(reader->viewport(), &event);
        } else {
            auto *surface = web->focusProxy();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                                  type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &click);
            }
        }
        for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
        timer.stop();
        if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
    };

    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied pyplot image");

    const auto savedPath = QDir::current().absoluteFilePath("saved.png");
    triggerMenu(rects[0].center().toPoint(), "保存图片…", savedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(savedPath); ++i) waitForEvents(15);
    printf("copied %dx%d saved %dx%d\n", copied.width(), copied.height(), QImage(savedPath).width(), QImage(savedPath).height());

    // Narrow viewport scaling (300x225 -> 228x171 at width 260, padding 16).
    resetLogs();
    preview.resize(260, 520);
    waitForEvents(180);
    const auto narrowRects = diagramRects();
    if (narrowRects.size() != 1 || countLines(logA) != 0) qFatal("Unexpected narrow scaling or re-execution");
    printf("narrow %.2f %.2f %.2f %.2f\n", narrowRects[0].x(), narrowRects[0].y(), narrowRects[0].width(), narrowRects[0].height());
    preview.resize(700, 520);
    waitForEvents(120);

    // Dark theme without re-running Python.
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (countLines(logA) != 0 || !preview.grab().save("dark.png")) qFatal("Dark theme re-executed Python");
    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(120);

    // Unrelated edit hits PyplotEnvironment cache (0 Python calls).
    resetLogs();
    renderDoc(preview, plotDoc + "\nNote.\n", "plot", subdir, notebook);
    if (countLines(logA) != 0) qFatal("Pyplot cache missed on prose edit: %d", countLines(logA));

    // Refresh after external data change re-runs Python and updates PNG.
    resetLogs();
    writeData("5.0\n");
    QTimer::singleShot(0, [] { PyplotEnvironment::instance().refresh(); });
    waitNextRendered(preview);
    waitForEvents(180);
    if (countLines(logA) != 1) qFatal("Expected 1 python call on refresh");
    const auto refreshedPath = QDir::current().absoluteFilePath("refreshed.png");
    triggerMenu(diagramRects()[0].center().toPoint(), "保存图片…", refreshedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(refreshedPath); ++i) waitForEvents(15);

    // Interpreter switch re-runs with interpB, stays native.
    resetLogs();
    QTimer::singleShot(0, [&] { PyplotEnvironment::instance().setInterpreter(interpB); });
    waitNextRendered(preview);
    if (bool(preview.findChild<ReadingView *>()) != native || countLines(logA) != 0 || countLines(logB) != 1)
        qFatal("Interpreter switch failed: pyA=%d pyB=%d", countLines(logA), countLines(logB));
    printf("cache-edit 0 refresh 1 interpB %d/%d\n", countLines(logA), countLines(logB));
    fflush(stdout);

    // Cancel running pyplot process.
    PyplotEnvironment::instance().setInterpreter(slowPy);
    QFile::remove("process.pid");
    preview.setMarkdown("```pyplot\n# cancel\n```\n", "cancel", subdir, notebook);
    QFile pidFile("process.pid");
    for (int i = 0; !pidFile.exists() && i < 300; ++i) waitForEvents(10);
    if (!pidFile.open(QIODevice::ReadOnly)) qFatal("No pyplot process to cancel");
    const auto procDir = "/proc/" + QString::fromLocal8Bit(pidFile.readAll().trimmed());
    pidFile.close();
    if (!QFileInfo::exists(procDir)) qFatal("Missing active pyplot process");
    renderDoc(preview, "# Cancelled\n", "after-cancel", subdir, notebook);
    waitForEvents(300);
    if (QFileInfo::exists(procDir)) qFatal("Pyplot process survived cancel");
    printf("cancelled OK\n");
    fflush(stdout);

    // Real 30 s timeout: must execute slow/python ONCE (no duplicate execution on fallback!).
    resetLogs();
    QFile::remove("process.pid");
    QElapsedTimer clock;
    clock.start();
    renderDoc(preview, "```pyplot\n# timeout\n```\n", "timeout", subdir, notebook, 42000);
    const auto timeoutMs = clock.elapsed();
    if (timeoutMs < 28000 || countLines(slowLog) != 1) qFatal("Bad timeout: %lld ms, calls=%d", timeoutMs, countLines(slowLog));
    waitForEvents(180);
    if (!evaluate(webView(preview), "document.querySelector('p.render-error')?.textContent || ''").toString().contains("超时"))
        qFatal("Missing timeout error text");
    printf("timeout %lld ms calls %d\n", timeoutMs, countLines(slowLog));
    fflush(stdout);
    }

    // Isolated fallback scenarios: disabled, outside notebook, runtime error, mixed math, mixed PlantUML + failing pyplot.
    auto checkFallback = [&](const QString &name, const QString &doc, const QString &dir, bool enabled,
                             int expectPy, int expectPlant, const QString &expectText, bool expectDiagram = false) {
        resetLogs();
        PyplotEnvironment::instance().setEnabled(enabled);
        PyplotEnvironment::instance().setInterpreter(interpA);
        MarkdownPreview view;
        view.resize(700, 520);
        view.show();
        renderDoc(view, doc, name, dir, notebook);
        if (view.findChild<ReadingView *>() || !view.findChild<QWebEngineView *>()) qFatal("%s did not use WebEngine", qPrintable(name));
        auto &w = webView(view);
        waitForEvents(180);
        const int py = countLines(logA);
        const int pl = countLines(plantLog);
        const auto text = evaluate(w, "document.getElementById('content').innerText").toString();
        const int diagrams = evaluate(w, "document.querySelectorAll('.diagram img').length").toInt();
        const bool highlighted = evaluate(w, "!!document.querySelector('figure.code-block[data-language=\"pyplot\"] code.language-python .token')").toBool();
        if (py != expectPy || pl != expectPlant || !text.contains(expectText)
            || (expectDiagram && diagrams < 1) || (!expectDiagram && !highlighted))
            qFatal("%s mismatch: py=%d plant=%d diagrams=%d highlighted=%d", qPrintable(name), py, pl, diagrams, highlighted);
        printf("fallback %s py %d plant %d diagrams %d highlighted %d\n", qPrintable(name), py, pl, diagrams, highlighted);
        fflush(stdout);
    };
    checkFallback("disabled", plotDoc, subdir, false, 0, 0, "请先在“设置 → Python 绘图”中启用 Python 绘图。");
    checkFallback("outside", plotDoc, outside, true, 0, 0, "Python 绘图仅支持已登记笔记本内的笔记。");
    checkFallback("runtime", "```pyplot\nraise ValueError('boom')\n```\n", subdir, true, 1, 0, "ValueError: boom");
    checkFallback("mixed-math", "$x$\n\n" + plotDoc, subdir, true, 1, 0, "Pyplot", true);
    checkFallback("mixed-plant-err", "```puml\nAlice -> Bob: Hi\n```\n\n```pyplot\nraise ValueError('boom')\n```\n",
                  subdir, true, 1, 1, "ValueError: boom", true);
    return 0;
}

int probeReadingGraphviz(const QString &backend) {
    if (backend != "native" && backend != "web" && backend != "nodot") qFatal("Unknown reading backend");
    const bool requestNative = backend != "web";
    const bool expectNative = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", requestNative);

    const auto dotLog = QDir::current().absoluteFilePath("dot.log");
    auto countCalls = [&] {
        QFile f(dotLog);
        if (!f.open(QIODevice::ReadOnly)) return 0;
        return int(f.readAll().split('\n').size()) - 1;
    };
    auto resetLog = [&] { QFile::remove(dotLog); };

    MarkdownPreview preview;
    preview.resize(700, 520);
    preview.show();
    preview.setFocus();

    const QString baseDoc =
        "# Graphviz\n\n"
        "```graphviz\ndigraph { a -> b; }\n```\n\n"
        "```dot\ndigraph { graph [bgcolor=transparent]; a [shape=diamond, style=filled, fillcolor=\"#eef4ff\"]; a -> b [arrowhead=vee]; }\n```\n";
    resetLog();
    render(preview, baseDoc, "base");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != expectNative || bool(preview.findChild<QWebEngineView *>()) == expectNative)
        qFatal("Wrong backend after Graphviz (expectNative=%d, reader=%d)", int(expectNative), int(bool(reader)));
    auto *web = expectNative ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");

    auto diagramRects = [&] {
        QList<QRectF> rects;
        if (expectNative) {
            const int scroll = reader->verticalScrollBar()->value();
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                if (!style.hasProperty(FigureImage)) continue;
                const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
                rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
            }
        } else {
            const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram svg')].map(svg => {
                const r = svg.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : list) {
                const auto values = entry.toList();
                rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
            }
        }
        return rects;
    };

    const auto rects = diagramRects();
    if (rects.size() != 2) qFatal("Expected 2 Graphviz diagrams, got %lld", qlonglong(rects.size()));
    for (int i = 0; i < rects.size(); ++i) {
        printf("base %d %.2f %.2f %.2f %.2f\n", i, rects[i].x(), rects[i].y(), rects[i].width(), rects[i].height());
    }
    if (expectNative && countCalls() != 2) qFatal("Expected 2 dot calls on base, got %d", countCalls());
    fflush(stdout);

    // Search finds heading and does not match Graphviz syntax keywords.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("bgcolor").startsWith("0 ")) qFatal("Search matched Graphviz source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("Graphviz").startsWith("1 ")) qFatal("Search missed heading: %s", qPrintable(resultLabel->text()));
    dialog->close();

    // Right-click menu helper for Copy Image and Save Image.
    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        QTimer timer;
        bool triggered = false;
        bool saved = savePath.isEmpty();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions()) {
                    if (action->text() == actionText) {
                        action->trigger();
                        triggered = true;
                        menu->close();
                        if (saved) timer.stop();
                        return;
                    }
                }
                qFatal("Missing context menu action: %s", qPrintable(actionText));
            }
            if (!savePath.isEmpty()) {
                if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                    static_cast<QDialog *>(file)->accept();
                    saved = true;
                    timer.stop();
                }
            }
        });
        timer.start(25);
        preview.setFocus();
        if (expectNative) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(reader->viewport(), &event);
        } else {
            auto *surface = web->focusProxy();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                                  type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &click);
            }
        }
        for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
        timer.stop();
        if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
    };

    // Copy opaque graphviz diagram and save both opaque + transparent 2x PNGs.
    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied Graphviz image");
    printf("copied %dx%d\n", copied.width(), copied.height());

    const auto opaquePath = QDir::current().absoluteFilePath("saved-opaque.png");
    triggerMenu(rects[0].center().toPoint(), "保存图片…", opaquePath);
    for (int i = 0; i < 200 && !QFileInfo::exists(opaquePath); ++i) waitForEvents(15);
    const QImage opaqueImg(opaquePath);
    if (opaqueImg.isNull()) qFatal("Missing saved opaque Graphviz image");
    printf("saved-opaque %dx%d\n", opaqueImg.width(), opaqueImg.height());

    const auto transPath = QDir::current().absoluteFilePath("saved-transparent.png");
    triggerMenu(rects[1].center().toPoint(), "保存图片…", transPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(transPath); ++i) waitForEvents(15);
    const QImage transImg(transPath);
    if (transImg.isNull()) qFatal("Missing saved transparent Graphviz image");
    printf("saved-transparent %dx%d\n", transImg.width(), transImg.height());

    // Native click-zoom check.
    if (expectNative) {
        auto clickLeft = [&](const QPoint &pos) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
            waitForEvents(180);
        };
        clickLeft(rects[0].center().toPoint());
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (!viewer || !viewer->isVisible()) qFatal("Graphviz zoom viewer did not open");
        if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
        clickLeft(preview.rect().center());
        viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (viewer && viewer->isVisible()) qFatal("Graphviz zoom viewer did not close");
    }

    // Dark theme switch without re-running dot.
    resetLog();
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (expectNative && countCalls() != 0) qFatal("Dark theme switch re-ran dot: %d", countCalls());
    if (!preview.grab().save("dark.png")) qFatal("Cannot capture dark");

    // Unrelated prose edit reuses cached Graphviz result (0 dot calls).
    resetLog();
    render(preview, baseDoc + "\nAdded prose paragraph.\n", "base");
    waitForEvents(150);
    if (expectNative && countCalls() != 0) qFatal("Prose edit re-ran dot: %d", countCalls());

    if (backend == "nodot") return 0;

    // Remaining engines & rich features.
    const QList<QPair<QString, QString>> extra = {
        {"dot", "```dot\ndigraph { a -> b [label=\"edge\"]; }\n```\n"},
        {"neato", "```neato\ndigraph { a -> b; }\n```\n"},
        {"twopi", "```twopi\ndigraph { a -> b; }\n```\n"},
        {"circo", "```circo\ndigraph { a -> b; }\n```\n"},
        {"fdp", "```fdp\ndigraph { a -> b; }\n```\n"},
        {"osage", "```osage\ndigraph { a -> b; }\n```\n"},
        {"patchwork", "```patchwork\ngraph { a [area=2]; b [area=1]; }\n```\n"},
        {"chinese", "```dot\ndigraph { node [shape=box]; \"开始\" -> \"结束\" [label=\"流向\"]; }\n```\n"},
        {"html", "```dot\ndigraph { a [shape=none, label=<<table border=\"1\" cellborder=\"1\" cellspacing=\"0\"><tr><td><b>Bold</b></td><td><i>Italic</i></td></tr></table>>]; a -> b; }\n```\n"},
        {"record", "```dot\ndigraph { a [shape=record, label=\"left|{mid1|mid2}|right\"]; a -> b [dir=both]; }\n```\n"},
    };
    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    for (const auto &[name, doc] : extra) {
        render(preview, doc, "eng-" + name);
        waitForEvents(120);
        const auto r = diagramRects();
        if (r.size() != 1) qFatal("Missing %s diagram", qPrintable(name));
        printf("engine %s %.2f %.2f %.2f %.2f\n", qPrintable(name), r[0].x(), r[0].y(), r[0].width(), r[0].height());
    }
    if (expectNative) {
        render(preview, "```sfdp\ndigraph { a -> b; }\n```\n", "eng-sfdp");
        waitForEvents(120);
        const auto r = diagramRects();
        if (r.size() != 1) qFatal("Missing native sfdp diagram");
        printf("engine sfdp %.2f %.2f %.2f %.2f\n", r[0].x(), r[0].y(), r[0].width(), r[0].height());
    }
    fflush(stdout);

    // Narrow viewport scaling.
    const QString wideDoc = "```dot\ndigraph { rankdir=LR; NodeAlpha -> NodeBeta -> NodeGamma -> NodeDelta -> NodeEpsilon; }\n```\n";
    preview.resize(300, 520);
    render(preview, wideDoc, "narrow");
    waitForEvents(180);
    const auto narrowRects = diagramRects();
    if (narrowRects.size() != 1 || narrowRects[0].width() > 270) qFatal("Wide Graphviz did not scale in narrow viewport");
    if (!preview.grab().save("narrow.png")) qFatal("Cannot capture narrow");
    printf("narrow %.2f %.2f %.2f %.2f\n", narrowRects[0].x(), narrowRects[0].y(), narrowRects[0].width(), narrowRects[0].height());
    preview.resize(700, 520);
    waitForEvents(120);

    // Syntax error layout in dark and light themes + search + recovery.
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    const QString badDoc = "```dot\ndigraph {\n```\n";
    render(preview, badDoc, "bad");
    waitForEvents(180);
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram on Graphviz error");
    if (!preview.grab().save("error-dark.png")) qFatal("Cannot capture error-dark");

    auto printErrorLayout = [&](const char *phase) {
        if (expectNative) {
            QRectF errorRect;
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                const auto r = reader->document()->documentLayout()->blockBoundingRect(block);
                if (style.hasProperty(RawCodeHeight)) {
                    const QRectF panel(r.x() + style.leftMargin() - 16, r.y() - 16, r.width() + 32, style.doubleProperty(RawCodeHeight));
                    printf("%s PRE %.2f %.2f %.2f %.2f\n", phase, panel.x(), panel.y(), panel.width(), panel.height());
                } else if (!style.boolProperty(CodeLine) && !block.text().isEmpty()) {
                    const QRectF line(r.x(), r.y(), r.width(), block.layout()->lineCount() * style.lineHeight());
                    errorRect = errorRect.isNull() ? line : errorRect.united(line);
                }
            }
            if (!errorRect.isNull())
                printf("%s P %.2f %.2f %.2f %.2f\n", phase, errorRect.x(), errorRect.y(), errorRect.width(), errorRect.height());
        } else {
            const auto items = evaluate(*web, R"JS([...document.querySelectorAll('#content article pre, #content article p.render-error')].map(el => {
                const r = el.getBoundingClientRect();
                return [el.tagName, r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : items) {
                const auto v = entry.toList();
                printf("%s %s %.2f %.2f %.2f %.2f\n", phase, qPrintable(v[0].toString()), v[1].toDouble(), v[2].toDouble(),
                       v[3].toDouble(), v[4].toDouble());
            }
        }
        fflush(stdout);
    };
    printErrorLayout("err-dark");

    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("digraph {").startsWith("1 ")) qFatal("Search missed Graphviz error source");
    if (!countMatches("图表渲染失败").startsWith("1 ")) qFatal("Search missed Graphviz error prefix");
    if (!countMatches("syntax error").startsWith("1 ")) qFatal("Search missed syntax error text");
    dialog->close();

    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("error-light.png")) qFatal("Cannot capture error-light");
    printErrorLayout("err-light");

    render(preview, "```graphviz\ndigraph { a -> b; }\n```\n", "recovered");
    waitForEvents(180);
    if (diagramRects().size() != 1) qFatal("Did not recover from Graphviz error");

    if (!expectNative) return 0;

    // Duplicate dedup & mixed $x$ fallback with 0 dot calls.
    resetLog();
    render(preview, "```dot\ndigraph { a -> b; }\n```\n\n```graphviz\ndigraph { a -> b; }\n```\n", "dup");
    if (diagramRects().size() != 2 || countCalls() != 1) qFatal("Expected 1 dot call for duplicate fences, got %d", countCalls());
    const int dupCalls = countCalls();

    resetLog();
    {
        MarkdownPreview mixed;
        mixed.resize(700, 520);
        mixed.show();
        render(mixed, "$x$\n\n```dot\ndigraph { a -> b; }\n```\n", "mixed");
        if (mixed.findChild<ReadingView *>() || !mixed.findChild<QWebEngineView *>()) qFatal("Mixed document did not fall back");
        if (evaluate(webView(mixed), "document.querySelectorAll('.diagram svg').length").toInt() != 1) qFatal("Missing mixed Graphviz svg");
    }
    const int mixedCalls = countCalls();
    printf("calls dup %d mixed %d\n", dupCalls, mixedCalls);
    if (mixedCalls != 0) qFatal("Mixed fallback invoked dot %d times, expected 0", mixedCalls);
    fflush(stdout);

    // Cancel & real 30 s timeout using slow/dot.
    const auto savedPath = qgetenv("PATH");
    if (!QFile::exists("slow/dot")) qFatal("Missing slow/dot");
    qputenv("PATH", QDir::current().absoluteFilePath("slow").toLocal8Bit() + ':' + savedPath);
    QFile::remove("process.pid");
    preview.setMarkdown("```dot\ndigraph { cancel -> b; }\n```\n", "cancel", QDir::currentPath());
    QFile pidFile("process.pid");
    for (int i = 0; !pidFile.exists() && i < 300; ++i) waitForEvents(10);
    if (!pidFile.open(QIODevice::ReadOnly)) qFatal("No dot process to cancel");
    const auto procDir = "/proc/" + QString::fromLocal8Bit(pidFile.readAll().trimmed());
    pidFile.close();
    if (!QFileInfo::exists(procDir)) qFatal("Missing active dot process");
    render(preview, "# Cancelled\n", "after-cancel");
    waitForEvents(300);
    if (QFileInfo::exists(procDir)) qFatal("dot process survived cancel");
    printf("cancelled OK\n");
    fflush(stdout);

    QFile::remove("process.pid");
    QElapsedTimer clock;
    clock.start();
    renderTimeout(preview, "```dot\ndigraph { timeout -> b; }\n```\n", "timeout", 42000);
    const auto timeoutMs = clock.elapsed();
    if (timeoutMs < 28000) qFatal("Unexpected Graphviz timeout duration %lld", timeoutMs);
    waitForEvents(180);
    if (!preview.grab().save("timeout.png")) qFatal("Cannot capture timeout");
    preview.showFind();
    if (!countMatches("Graphviz 渲染超时").startsWith("1 ")) qFatal("Missing Graphviz timeout text");
    dialog->close();
    printf("timeout %lld ms\n", timeoutMs);
    fflush(stdout);

    qputenv("PATH", savedPath);
    resetLog();
    render(preview, "```graphviz\ndigraph { a -> b; }\n```\n", "final");
    waitForEvents(180);
    if (diagramRects().size() != 1 || countCalls() != 1) qFatal("Failed recovery after timeout");
    return 0;
}

int probeReadingLayerArch(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);

    MarkdownPreview preview;
    preview.resize(700, 520);
    preview.show();
    preview.setFocus();

    const QString basicDoc =
        "# LayerArch\n\n"
        "```layer-arch\n"
        "@theme azure\n"
        "# 应用层 @color(mint)\n"
        "- Web\n"
        "- App\n"
        "-->\n"
        "# 系统层 @color(gray)\n"
        "- Linux\n"
        "```\n";
    render(preview, basicDoc, "basic");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend after LayerArch (native=%d, reader=%d)", int(native), int(bool(reader)));
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");

    auto diagramRects = [&] {
        QList<QRectF> rects;
        if (native) {
            const int scroll = reader->verticalScrollBar()->value();
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                if (!style.hasProperty(FigureImage)) continue;
                const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
                rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
            }
        } else {
            const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram svg')].map(svg => {
                const r = svg.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : list) {
                const auto values = entry.toList();
                rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
            }
        }
        return rects;
    };

    const auto rects = diagramRects();
    if (rects.size() != 1) qFatal("Expected 1 LayerArch diagram, got %lld", qlonglong(rects.size()));
    printf("basic %.2f %.2f %.2f %.2f\n", rects[0].x(), rects[0].y(), rects[0].width(), rects[0].height());
    fflush(stdout);

    // Search finds heading and does not match @color syntax keyword.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("@color").startsWith("0 ")) qFatal("Search matched LayerArch source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("LayerArch").startsWith("1 ")) qFatal("Search missed heading: %s", qPrintable(resultLabel->text()));
    dialog->close();

    // Right-click menu helper for Copy Image and Save Image.
    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        QTimer timer;
        bool triggered = false;
        bool saved = savePath.isEmpty();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions()) {
                    if (action->text() == actionText) {
                        action->trigger();
                        triggered = true;
                        menu->close();
                        if (saved) timer.stop();
                        return;
                    }
                }
                qFatal("Missing context menu action: %s", qPrintable(actionText));
            }
            if (!savePath.isEmpty()) {
                if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                    static_cast<QDialog *>(file)->accept();
                    saved = true;
                    timer.stop();
                }
            }
        });
        timer.start(25);
        preview.setFocus();
        if (native) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(reader->viewport(), &event);
        } else {
            auto *surface = web->focusProxy();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                                  type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &click);
            }
        }
        for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
        timer.stop();
        if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
    };

    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied LayerArch image");
    printf("copied %dx%d\n", copied.width(), copied.height());

    const auto savedPath = QDir::current().absoluteFilePath("saved-basic.png");
    triggerMenu(rects[0].center().toPoint(), "保存图片…", savedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(savedPath); ++i) waitForEvents(15);
    const QImage savedImg(savedPath);
    if (savedImg.isNull()) qFatal("Missing saved LayerArch image");
    printf("saved-basic %dx%d\n", savedImg.width(), savedImg.height());

    if (native) {
        auto clickLeft = [&](const QPoint &pos) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
            waitForEvents(180);
        };
        clickLeft(rects[0].center().toPoint());
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (!viewer || !viewer->isVisible()) qFatal("LayerArch zoom viewer did not open");
        if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
        clickLeft(preview.rect().center());
        viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (viewer && viewer->isVisible()) qFatal("LayerArch zoom viewer did not close");
    }

    // Dark theme + multi-column span + inheritance.
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    const QString complexDoc =
        "```layer-arch\n"
        "@theme dark\n"
        "@color(purple)\n"
        "# 服务层\n"
        "## 核心 @cols(2)\n"
        "- A @color(#1F6FEB)\n"
        "- B @fill(soft)\n"
        "- 集群 @span(2) @cols(2) @border(dashed) @fill(none)\n"
        "  - S1 @color(orange)\n"
        "  - S2 @color(mint)\n"
        "```\n";
    render(preview, complexDoc, "complex");
    waitForEvents(180);
    const auto cRects = diagramRects();
    if (cRects.size() != 1) qFatal("Missing complex LayerArch diagram");
    if (!preview.grab().save("dark-complex.png")) qFatal("Cannot capture dark-complex");
    printf("complex %.2f %.2f %.2f %.2f\n", cRects[0].x(), cRects[0].y(), cRects[0].width(), cRects[0].height());

    const auto complexPath = QDir::current().absoluteFilePath("saved-complex.png");
    triggerMenu(cRects[0].center().toPoint(), "保存图片…", complexPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(complexPath); ++i) waitForEvents(15);
    const QImage complexImg(complexPath);
    if (complexImg.isNull()) qFatal("Missing saved complex image");
    printf("saved-complex %dx%d\n", complexImg.width(), complexImg.height());

    // Error E006 layout in dark & light themes + search + recovery.
    const QString badDoc = "```layer-arch\n# Top\n## Row @cols(2)\n- Wide @span(3)\n```\n";
    render(preview, badDoc, "bad");
    waitForEvents(180);
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram on LayerArch error");
    if (!preview.grab().save("error-dark.png")) qFatal("Cannot capture error-dark");

    auto printErrorLayout = [&](const char *phase) {
        if (native) {
            QRectF errorRect;
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                const auto r = reader->document()->documentLayout()->blockBoundingRect(block);
                if (style.hasProperty(RawCodeHeight)) {
                    const QRectF panel(r.x() + style.leftMargin() - 16, r.y() - 16, r.width() + 32, style.doubleProperty(RawCodeHeight));
                    printf("%s PRE %.2f %.2f %.2f %.2f\n", phase, panel.x(), panel.y(), panel.width(), panel.height());
                } else if (!style.boolProperty(CodeLine) && !block.text().isEmpty()) {
                    const QRectF line(r.x(), r.y(), r.width(), block.layout()->lineCount() * style.lineHeight());
                    errorRect = errorRect.isNull() ? line : errorRect.united(line);
                }
            }
            if (!errorRect.isNull())
                printf("%s P %.2f %.2f %.2f %.2f\n", phase, errorRect.x(), errorRect.y(), errorRect.width(), errorRect.height());
        } else {
            const auto items = evaluate(*web, R"JS([...document.querySelectorAll('#content article pre, #content article p.render-error')].map(el => {
                const r = el.getBoundingClientRect();
                return [el.tagName, r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : items) {
                const auto v = entry.toList();
                printf("%s %s %.2f %.2f %.2f %.2f\n", phase, qPrintable(v[0].toString()), v[1].toDouble(), v[2].toDouble(),
                       v[3].toDouble(), v[4].toDouble());
            }
        }
        fflush(stdout);
    };
    printErrorLayout("err-dark");

    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("Wide @span(3)").startsWith("1 ")) qFatal("Search missed LayerArch error source");
    if (!countMatches("layer-arch E006 (line 3):").startsWith("1 ")) qFatal("Search missed E006 line 3 message");
    dialog->close();

    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("error-light.png")) qFatal("Cannot capture error-light");
    printErrorLayout("err-light");

    render(preview, basicDoc, "recovered");
    waitForEvents(180);
    if (diagramRects().size() != 1) qFatal("Did not recover from LayerArch error");

    // Mixed $x$ + layer-arch falls back cleanly to WebEngine.
    if (native) {
        MarkdownPreview mixed;
        mixed.resize(700, 520);
        mixed.show();
        render(mixed, "$x$\n\n```layer-arch\n# Top\n- Item\n```\n", "mixed");
        if (mixed.findChild<ReadingView *>() || !mixed.findChild<QWebEngineView *>()) qFatal("Mixed LayerArch did not fall back");
        if (evaluate(webView(mixed), "document.querySelectorAll('.diagram svg').length").toInt() != 1) qFatal("Missing mixed LayerArch svg");
        printf("mixed fallback OK\n");
    }
    return 0;
}

int probeReadingPlot(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);

    MarkdownPreview preview;
    preview.resize(700, 520);
    preview.show();
    preview.setFocus();

    const QString basicDoc =
        "# Plot\n\n"
        "```plot\n"
        "title: 波形对照\n"
        "x: -2pi..2pi\n"
        "y: -2..2\n"
        "xlabel: 角度\n"
        "ylabel: 幅度\n"
        "height: 260\n"
        "sin(x) # Sine\n"
        "cos(x) # Cosine\n"
        "```\n";
    render(preview, basicDoc, "basic");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend after Plot (native=%d, reader=%d)", int(native), int(bool(reader)));
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");

    auto diagramRects = [&] {
        QList<QRectF> rects;
        if (native) {
            const int scroll = reader->verticalScrollBar()->value();
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                if (!style.hasProperty(FigureImage)) continue;
                const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
                rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
            }
        } else {
            const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram svg')].map(svg => {
                const r = svg.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : list) {
                const auto values = entry.toList();
                rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
            }
        }
        return rects;
    };

    const auto rects = diagramRects();
    if (rects.size() != 1) qFatal("Expected 1 Plot diagram, got %lld", qlonglong(rects.size()));
    printf("basic %.2f %.2f %.2f %.2f\n", rects[0].x(), rects[0].y(), rects[0].width(), rects[0].height());
    fflush(stdout);

    // Search finds heading and does not match plot directive syntax.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("height: 260").startsWith("0 ")) qFatal("Search matched Plot source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("Plot").startsWith("1 ")) qFatal("Search missed heading: %s", qPrintable(resultLabel->text()));
    dialog->close();

    // Right-click menu helper for Copy Image and Save Image.
    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        QTimer timer;
        bool triggered = false;
        bool saved = savePath.isEmpty();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions()) {
                    if (action->text() == actionText) {
                        action->trigger();
                        triggered = true;
                        menu->close();
                        if (saved) timer.stop();
                        return;
                    }
                }
                qFatal("Missing context menu action: %s", qPrintable(actionText));
            }
            if (!savePath.isEmpty()) {
                if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                    static_cast<QDialog *>(file)->accept();
                    saved = true;
                    timer.stop();
                }
            }
        });
        timer.start(25);
        preview.setFocus();
        if (native) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(reader->viewport(), &event);
        } else {
            auto *surface = web->focusProxy();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                                  type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &click);
            }
        }
        for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
        timer.stop();
        if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
    };

    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied Plot image");
    printf("copied %dx%d\n", copied.width(), copied.height());

    const auto savedPath = QDir::current().absoluteFilePath("saved-basic.png");
    triggerMenu(rects[0].center().toPoint(), "保存图片…", savedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(savedPath); ++i) waitForEvents(15);
    const QImage savedImg(savedPath);
    if (savedImg.isNull()) qFatal("Missing saved Plot image");
    printf("saved-basic %dx%d\n", savedImg.width(), savedImg.height());

    if (native) {
        auto clickLeft = [&](const QPoint &pos) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
            waitForEvents(180);
        };
        clickLeft(rects[0].center().toPoint());
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (!viewer || !viewer->isVisible()) qFatal("Plot zoom viewer did not open");
        if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
        clickLeft(preview.rect().center());
        viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (viewer && viewer->isVisible()) qFatal("Plot zoom viewer did not close");
    }

    // Dark theme + asymptotes + auto-Y + wrapped legend chips.
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    const QString complexDoc =
        "```plot\n"
        "x: -6..6\n"
        "y: -5..5\n"
        "1/x # reciprocal\n"
        "tan(x) # tangent\n"
        "x² - 3 # parabola\n"
        "ln(x) # logarithm\n"
        "sqrt(x) # root\n"
        "2x + 1 # linear\n"
        "```\n";
    render(preview, complexDoc, "complex");
    waitForEvents(180);
    const auto cRects = diagramRects();
    if (cRects.size() != 1) qFatal("Missing complex Plot diagram");
    if (!preview.grab().save("dark-complex.png")) qFatal("Cannot capture dark-complex");
    printf("complex %.2f %.2f %.2f %.2f\n", cRects[0].x(), cRects[0].y(), cRects[0].width(), cRects[0].height());

    const auto complexPath = QDir::current().absoluteFilePath("saved-complex.png");
    triggerMenu(cRects[0].center().toPoint(), "保存图片…", complexPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(complexPath); ++i) waitForEvents(15);
    const QImage complexImg(complexPath);
    if (complexImg.isNull()) qFatal("Missing saved complex Plot image");
    printf("saved-complex %dx%d\n", complexImg.width(), complexImg.height());

    // Error layout in dark & light themes + search + recovery.
    const QString badDoc = "```plot\nx: 0..x\nsin(x)\n```\n";
    render(preview, badDoc, "bad");
    waitForEvents(180);
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram on Plot error");
    if (!preview.grab().save("error-dark.png")) qFatal("Cannot capture error-dark");

    auto printErrorLayout = [&](const char *phase) {
        if (native) {
            QRectF errorRect;
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                const auto r = reader->document()->documentLayout()->blockBoundingRect(block);
                if (style.hasProperty(RawCodeHeight)) {
                    const QRectF panel(r.x() + style.leftMargin() - 16, r.y() - 16, r.width() + 32, style.doubleProperty(RawCodeHeight));
                    printf("%s PRE %.2f %.2f %.2f %.2f\n", phase, panel.x(), panel.y(), panel.width(), panel.height());
                } else if (!style.boolProperty(CodeLine) && !block.text().isEmpty()) {
                    const QRectF line(r.x(), r.y(), r.width(), block.layout()->lineCount() * style.lineHeight());
                    errorRect = errorRect.isNull() ? line : errorRect.united(line);
                }
            }
            if (!errorRect.isNull())
                printf("%s P %.2f %.2f %.2f %.2f\n", phase, errorRect.x(), errorRect.y(), errorRect.width(), errorRect.height());
        } else {
            const auto items = evaluate(*web, R"JS([...document.querySelectorAll('#content article pre, #content article p.render-error')].map(el => {
                const r = el.getBoundingClientRect();
                return [el.tagName, r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : items) {
                const auto v = entry.toList();
                printf("%s %s %.2f %.2f %.2f %.2f\n", phase, qPrintable(v[0].toString()), v[1].toDouble(), v[2].toDouble(),
                       v[3].toDouble(), v[4].toDouble());
            }
        }
        fflush(stdout);
    };
    printErrorLayout("err-dark");

    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("x: 0..x").startsWith("1 ")) qFatal("Search missed Plot error source");
    if (!countMatches("plot: line 1: Range endpoints must be constants").startsWith("1 ")) qFatal("Search missed Plot error message");
    dialog->close();

    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("error-light.png")) qFatal("Cannot capture error-light");
    printErrorLayout("err-light");

    render(preview, basicDoc, "recovered");
    waitForEvents(180);
    if (diagramRects().size() != 1) qFatal("Did not recover from Plot error");

    // Mixed $x$ + plot falls back cleanly to WebEngine.
    if (native) {
        MarkdownPreview mixed;
        mixed.resize(700, 520);
        mixed.show();
        render(mixed, "$x$\n\n```plot\nsin(x)\n```\n", "mixed");
        if (mixed.findChild<ReadingView *>() || !mixed.findChild<QWebEngineView *>()) qFatal("Mixed Plot did not fall back");
        if (evaluate(webView(mixed), "document.querySelectorAll('.diagram svg').length").toInt() != 1) qFatal("Missing mixed Plot svg");
        printf("mixed fallback OK\n");
    }
    return 0;
}

int probeReadingFunctionPlot(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);

    MarkdownPreview preview;
    preview.resize(700, 520);
    preview.show();
    preview.setFocus();

    const QString basicDoc =
        "# FunctionPlot\n\n"
        "```function-plot\n"
        "{\n"
        "  // JSON5 + stripped controlled fields; disableZoom defaults to true\n"
        "  target: '#stripped',\n"
        "  height: 300,\n"
        "  grid: true,\n"
        "  xAxis: { label: 'x', domain: [-6, 6] },\n"
        "  yAxis: { label: 'y', domain: [-2, 2] },\n"
        "  data: [{ fn: 'sin(x)' }, { fn: 'cos(x)' }],\n"
        "},\n"
        "```\n\n"
        + QString("Paragraph filler line.\n\n").repeated(12);
    render(preview, basicDoc, "basic");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend after FunctionPlot (native=%d, reader=%d)", int(native), int(bool(reader)));
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");

    auto diagramRects = [&] {
        QList<QRectF> rects;
        if (native) {
            const int scroll = reader->verticalScrollBar()->value();
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                if (!style.hasProperty(FigureImage)) continue;
                const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
                rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
            }
        } else {
            const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram svg')].map(svg => {
                const r = svg.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : list) {
                const auto values = entry.toList();
                rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
            }
        }
        return rects;
    };

    const auto rects = diagramRects();
    if (rects.size() != 1) qFatal("Expected 1 FunctionPlot diagram, got %lld", qlonglong(rects.size()));
    printf("basic %.2f %.2f %.2f %.2f\n", rects[0].x(), rects[0].y(), rects[0].width(), rects[0].height());
    fflush(stdout);

    // Search finds heading and does not match JSON5 source text.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("#stripped").startsWith("0 ")) qFatal("Search matched FunctionPlot source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("FunctionPlot").startsWith("1 ")) qFatal("Search missed heading: %s", qPrintable(resultLabel->text()));
    dialog->close();

    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        QTimer timer;
        bool triggered = false;
        bool saved = savePath.isEmpty();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions()) {
                    if (action->text() == actionText) {
                        action->trigger();
                        triggered = true;
                        menu->close();
                        if (saved) timer.stop();
                        return;
                    }
                }
                qFatal("Missing context menu action: %s", qPrintable(actionText));
            }
            if (!savePath.isEmpty()) {
                if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                    static_cast<QDialog *>(file)->accept();
                    saved = true;
                    timer.stop();
                }
            }
        });
        timer.start(25);
        preview.setFocus();
        if (native) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(reader->viewport(), &event);
        } else {
            auto *surface = web->focusProxy();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                                  type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &click);
            }
        }
        for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
        timer.stop();
        if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
    };

    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied FunctionPlot image");
    printf("copied %dx%d\n", copied.width(), copied.height());

    const auto savedPath = QDir::current().absoluteFilePath("saved-basic.png");
    triggerMenu(rects[0].center().toPoint(), "保存图片…", savedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(savedPath); ++i) waitForEvents(15);
    const QImage savedImg(savedPath);
    if (savedImg.isNull()) qFatal("Missing saved FunctionPlot image");
    printf("saved-basic %dx%d\n", savedImg.width(), savedImg.height());

    // Default disableZoom=true must let wheel scroll the article rather than zooming the plot.
    if (native) {
        const QPoint center = rects[0].center().toPoint();
        QWheelEvent wheel(center, reader->viewport()->mapToGlobal(center), QPoint(), QPoint(0, -120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(reader->viewport(), &wheel);
        waitForEvents(120);
        if (reader->verticalScrollBar()->value() <= 0) qFatal("Default disableZoom=true blocked document wheel scroll");
        reader->verticalScrollBar()->setValue(0);
        waitForEvents(80);
        printf("static-wheel-scrolled OK\n");

        auto clickLeft = [&](const QPoint &pos) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
            waitForEvents(180);
        };
        clickLeft(rects[0].center().toPoint());
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (!viewer || !viewer->isVisible()) qFatal("FunctionPlot zoom viewer did not open");
        if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
        clickLeft(preview.rect().center());
        viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (viewer && viewer->isVisible()) qFatal("FunctionPlot zoom viewer did not close");
    }

    // Interactive mode (disableZoom: false) in dark theme: wheel zooms without scrolling, drag pans, hover shows tip + live derivative.
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    const QString interactiveDoc =
        "```function-plot\n"
        "{\n"
        "  title: 'Interactive',\n"
        "  height: 320,\n"
        "  grid: true,\n"
        "  disableZoom: false,\n"
        "  tip: { xLine: true, yLine: true },\n"
        "  xAxis: { domain: [-4, 4] },\n"
        "  yAxis: { domain: [-2, 6] },\n"
        "  data: [\n"
        "    { fn: 'x^2', title: 'parabola', derivative: { fn: '2*x', x0: 1, updateOnMouseMove: true } },\n"
        "    { fn: 'sin(x)', title: 'sine' },\n"
        "  ],\n"
        "}\n"
        "```\n\n"
        + QString("Below interactive plot.\n\n").repeated(12);
    render(preview, interactiveDoc, "interactive");
    waitForEvents(180);
    const auto iRects = diagramRects();
    if (iRects.size() != 1) qFatal("Missing interactive FunctionPlot diagram");
    if (!preview.grab().save("interactive-initial.png")) qFatal("Cannot capture interactive-initial");
    printf("interactive %.2f %.2f %.2f %.2f\n", iRects[0].x(), iRects[0].y(), iRects[0].width(), iRects[0].height());

    const auto beforePath = QDir::current().absoluteFilePath("saved-interactive.png");
    triggerMenu(iRects[0].center().toPoint(), "保存图片…", beforePath);
    for (int i = 0; i < 200 && !QFileInfo::exists(beforePath); ++i) waitForEvents(15);
    const QImage beforeImg(beforePath);
    if (beforeImg.isNull()) qFatal("Missing saved interactive FunctionPlot image");
    printf("saved-interactive %dx%d\n", beforeImg.width(), beforeImg.height());

    if (native) {
        const QPoint center = iRects[0].center().toPoint();
        // 1. Hover shows tip & live derivative.
        QMouseEvent hoverEv(QEvent::MouseMove, center + QPoint(40, -10), reader->viewport()->mapToGlobal(center + QPoint(40, -10)),
                            Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(reader->viewport(), &hoverEv);
        waitForEvents(120);
        if (!preview.grab().save("interactive-hover.png")) qFatal("Cannot capture interactive-hover");

        // 2. Wheel zooms plot in without scrolling document.
        QWheelEvent zoomWheel(center, reader->viewport()->mapToGlobal(center), QPoint(), QPoint(0, 240),
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(reader->viewport(), &zoomWheel);
        waitForEvents(120);
        if (reader->verticalScrollBar()->value() != 0) qFatal("Interactive disableZoom=false scrolled document on wheel");
        const auto zoomedPath = QDir::current().absoluteFilePath("saved-zoomed.png");
        triggerMenu(center, "保存图片…", zoomedPath);
        for (int i = 0; i < 200 && !QFileInfo::exists(zoomedPath); ++i) waitForEvents(15);
        const QImage zoomedImg(zoomedPath);
        if (zoomedImg.isNull() || zoomedImg.size() != beforeImg.size() || zoomedImg == beforeImg)
            qFatal("Interactive wheel zoom did not update plot image");
        if (!preview.grab().save("interactive-zoomed.png")) qFatal("Cannot capture interactive-zoomed");

        // 3. Left drag pans plot without opening ImageViewer.
        QMouseEvent press(QEvent::MouseButtonPress, center, reader->viewport()->mapToGlobal(center),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(reader->viewport(), &press);
        QMouseEvent drag(QEvent::MouseMove, center + QPoint(80, 30), reader->viewport()->mapToGlobal(center + QPoint(80, 30)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(reader->viewport(), &drag);
        QMouseEvent release(QEvent::MouseButtonRelease, center + QPoint(80, 30), reader->viewport()->mapToGlobal(center + QPoint(80, 30)),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(reader->viewport(), &release);
        waitForEvents(120);
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (viewer && viewer->isVisible()) qFatal("Drag on interactive plot unexpectedly opened ImageViewer");
        const auto pannedPath = QDir::current().absoluteFilePath("saved-panned.png");
        triggerMenu(center, "保存图片…", pannedPath);
        for (int i = 0; i < 200 && !QFileInfo::exists(pannedPath); ++i) waitForEvents(15);
        const QImage pannedImg(pannedPath);
        if (pannedImg.isNull() || pannedImg == zoomedImg) qFatal("Interactive drag pan did not update plot image");
        if (!preview.grab().save("interactive-panned.png")) qFatal("Cannot capture interactive-panned");
        printf("interactive-controls OK\n");
    }

    // Error layout in dark & light themes + JS callback rejection + search + recovery.
    const QString badDoc = "```function-plot\n{\n  data: []\n}\n```\n";
    render(preview, badDoc, "bad");
    waitForEvents(180);
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram on FunctionPlot error");
    if (!preview.grab().save("error-dark.png")) qFatal("Cannot capture error-dark");

    auto printErrorLayout = [&](const char *phase) {
        if (native) {
            QRectF errorRect;
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                const auto r = reader->document()->documentLayout()->blockBoundingRect(block);
                if (style.hasProperty(RawCodeHeight)) {
                    const QRectF panel(r.x() + style.leftMargin() - 16, r.y() - 16, r.width() + 32, style.doubleProperty(RawCodeHeight));
                    printf("%s PRE %.2f %.2f %.2f %.2f\n", phase, panel.x(), panel.y(), panel.width(), panel.height());
                } else if (!style.boolProperty(CodeLine) && !block.text().isEmpty()) {
                    const QRectF line(r.x(), r.y(), r.width(), block.layout()->lineCount() * style.lineHeight());
                    errorRect = errorRect.isNull() ? line : errorRect.united(line);
                }
            }
            if (!errorRect.isNull())
                printf("%s P %.2f %.2f %.2f %.2f\n", phase, errorRect.x(), errorRect.y(), errorRect.width(), errorRect.height());
        } else {
            const auto items = evaluate(*web, R"JS([...document.querySelectorAll('#content article pre, #content article p.render-error')].map(el => {
                const r = el.getBoundingClientRect();
                return [el.tagName, r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : items) {
                const auto v = entry.toList();
                printf("%s %s %.2f %.2f %.2f %.2f\n", phase, qPrintable(v[0].toString()), v[1].toDouble(), v[2].toDouble(),
                       v[3].toDouble(), v[4].toDouble());
            }
        }
        fflush(stdout);
    };
    printErrorLayout("err-dark");

    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("data: []").startsWith("1 ")) qFatal("Search missed FunctionPlot error source");
    if (!countMatches("function-plot: expected an object with a non-empty data array").startsWith("1 "))
        qFatal("Search missed FunctionPlot error message");
    dialog->close();

    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("error-light.png")) qFatal("Cannot capture error-light");
    printErrorLayout("err-light");

    // JS callback must be rejected cleanly with no diagram and no execution.
    render(preview, "```function-plot\n{ data: [{ fn: (s) => s.x }] }\n```\n", "bad-js");
    waitForEvents(180);
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram on JS callback");

    render(preview, basicDoc, "recovered");
    waitForEvents(180);
    if (diagramRects().size() != 1) qFatal("Did not recover from FunctionPlot error");

    // Mixed $x$ + function-plot falls back cleanly to WebEngine.
    if (native) {
        MarkdownPreview mixed;
        mixed.resize(700, 520);
        mixed.show();
        render(mixed, "$x$\n\n```function-plot\n{ data: [{ fn: 'sin(x)' }] }\n```\n", "mixed");
        if (mixed.findChild<ReadingView *>() || !mixed.findChild<QWebEngineView *>()) qFatal("Mixed FunctionPlot did not fall back");
        if (evaluate(webView(mixed), "document.querySelectorAll('.diagram svg').length").toInt() != 1) qFatal("Missing mixed FunctionPlot svg");
        printf("mixed fallback OK\n");
    }
    return 0;
}

int probeReadingFlowchart(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);

    MarkdownPreview preview;
    preview.resize(700, 520);
    preview.show();
    preview.setFocus();

    const QString basicDoc =
        "# Flowchart\n\n"
        "```flow\n"
        "st=>start: Start\n"
        "write=>operation: Write\n"
        "check=>condition: Ready?\n"
        "finish=>end: Publish\n"
        "st->write->check\n"
        "check(yes)->finish\n"
        "check(no)->write\n"
        "```\n";
    render(preview, basicDoc, "basic");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend after Flowchart (native=%d, reader=%d)", int(native), int(bool(reader)));
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");

    auto diagramRects = [&] {
        QList<QRectF> rects;
        if (native) {
            const int scroll = reader->verticalScrollBar()->value();
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                if (!style.hasProperty(FigureImage)) continue;
                const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
                rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
            }
        } else {
            const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram svg')].map(svg => {
                const r = svg.getBoundingClientRect();
                return [r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : list) {
                const auto values = entry.toList();
                rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
            }
        }
        return rects;
    };

    const auto rects = diagramRects();
    if (rects.size() != 1) qFatal("Expected 1 Flowchart diagram, got %lld", qlonglong(rects.size()));
    printf("basic %.2f %.2f %.2f %.2f\n", rects[0].x(), rects[0].y(), rects[0].width(), rects[0].height());
    fflush(stdout);

    // Search finds heading and does not match flowchart syntax arrows.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("=>condition:").startsWith("0 ")) qFatal("Search matched Flowchart source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("Flowchart").startsWith("1 ")) qFatal("Search missed heading: %s", qPrintable(resultLabel->text()));
    dialog->close();

    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        QTimer timer;
        bool triggered = false;
        bool saved = savePath.isEmpty();
        QObject::connect(&timer, &QTimer::timeout, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions()) {
                    if (action->text() == actionText) {
                        action->trigger();
                        triggered = true;
                        menu->close();
                        if (saved) timer.stop();
                        return;
                    }
                }
                qFatal("Missing context menu action: %s", qPrintable(actionText));
            }
            if (!savePath.isEmpty()) {
                if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                    static_cast<QDialog *>(file)->accept();
                    saved = true;
                    timer.stop();
                }
            }
        });
        timer.start(25);
        preview.setFocus();
        if (native) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(reader->viewport(), &event);
        } else {
            auto *surface = web->focusProxy();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                                  type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &click);
            }
        }
        for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
        timer.stop();
        if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
    };

    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied Flowchart image");
    printf("copied %dx%d\n", copied.width(), copied.height());

    const auto savedPath = QDir::current().absoluteFilePath("saved-basic.png");
    triggerMenu(rects[0].center().toPoint(), "保存图片…", savedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(savedPath); ++i) waitForEvents(15);
    const QImage savedImg(savedPath);
    if (savedImg.isNull()) qFatal("Missing saved Flowchart image");
    printf("saved-basic %dx%d\n", savedImg.width(), savedImg.height());

    if (native) {
        auto clickLeft = [&](const QPoint &pos) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
            waitForEvents(180);
        };
        clickLeft(rects[0].center().toPoint());
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (!viewer || !viewer->isVisible()) qFatal("Flowchart zoom viewer did not open");
        if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
        clickLeft(preview.rect().center());
        viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (viewer && viewer->isVisible()) qFatal("Flowchart zoom viewer did not close");
    }

    // Dark theme + multi-direction annotations + parallel jump arc.
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    const QString complexDoc =
        "```flowchart\n"
        "st=>start: Start\n"
        "op1=>operation: Step 1\n"
        "op2=>operation: Step 2\n"
        "cond=>condition: Choice?\n"
        "op3=>operation: Left Branch\n"
        "e=>end: End\n"
        "st(right)->op1(bottom)->cond\n"
        "cond(yes@Accept, bottom)->op2(right)->e\n"
        "cond(no@Retry, right)->op3(top)->op1\n"
        "```\n";
    render(preview, complexDoc, "complex");
    waitForEvents(180);
    const auto cRects = diagramRects();
    if (cRects.size() != 1) qFatal("Missing complex Flowchart diagram");
    if (!preview.grab().save("dark-complex.png")) qFatal("Cannot capture dark-complex");
    printf("complex %.2f %.2f %.2f %.2f\n", cRects[0].x(), cRects[0].y(), cRects[0].width(), cRects[0].height());

    const auto complexPath = QDir::current().absoluteFilePath("saved-complex.png");
    triggerMenu(cRects[0].center().toPoint(), "保存图片…", complexPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(complexPath); ++i) waitForEvents(15);
    const QImage complexImg(complexPath);
    if (complexImg.isNull()) qFatal("Missing saved complex Flowchart image");
    printf("saved-complex %dx%d\n", complexImg.width(), complexImg.height());

    // Error layout in dark & light themes + search + recovery.
    const QString badDoc = "```flowchart\nst=>unknown: Bad\ne=>end: End\nst->e\n```\n";
    render(preview, badDoc, "bad");
    waitForEvents(180);
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram on Flowchart error");
    if (!preview.grab().save("error-dark.png")) qFatal("Cannot capture error-dark");

    auto printErrorLayout = [&](const char *phase) {
        if (native) {
            QRectF errorRect;
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                const auto r = reader->document()->documentLayout()->blockBoundingRect(block);
                if (style.hasProperty(RawCodeHeight)) {
                    const QRectF panel(r.x() + style.leftMargin() - 16, r.y() - 16, r.width() + 32, style.doubleProperty(RawCodeHeight));
                    printf("%s PRE %.2f %.2f %.2f %.2f\n", phase, panel.x(), panel.y(), panel.width(), panel.height());
                } else if (!style.boolProperty(CodeLine) && !block.text().isEmpty()) {
                    const QRectF line(r.x(), r.y(), r.width(), block.layout()->lineCount() * style.lineHeight());
                    errorRect = errorRect.isNull() ? line : errorRect.united(line);
                }
            }
            if (!errorRect.isNull())
                printf("%s P %.2f %.2f %.2f %.2f\n", phase, errorRect.x(), errorRect.y(), errorRect.width(), errorRect.height());
        } else {
            const auto items = evaluate(*web, R"JS([...document.querySelectorAll('#content article pre, #content article p.render-error')].map(el => {
                const r = el.getBoundingClientRect();
                return [el.tagName, r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : items) {
                const auto v = entry.toList();
                printf("%s %s %.2f %.2f %.2f %.2f\n", phase, qPrintable(v[0].toString()), v[1].toDouble(), v[2].toDouble(),
                       v[3].toDouble(), v[4].toDouble());
            }
        }
        fflush(stdout);
    };
    printErrorLayout("err-dark");

    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("st=>unknown: Bad").startsWith("1 ")) qFatal("Search missed Flowchart error source");
    if (!countMatches("图表渲染失败：").startsWith("1 ")) qFatal("Search missed Flowchart error prefix");
    dialog->close();

    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("error-light.png")) qFatal("Cannot capture error-light");
    printErrorLayout("err-light");

    render(preview, basicDoc, "recovered");
    waitForEvents(180);
    if (diagramRects().size() != 1) qFatal("Did not recover from Flowchart error");

    // Mixed $x$ + flowchart falls back cleanly to WebEngine.
    if (native) {
        MarkdownPreview mixed;
        mixed.resize(700, 520);
        mixed.show();
        render(mixed, "$x$\n\n```flow\nst=>start: Start\ne=>end: End\nst->e\n```\n", "mixed");
        if (mixed.findChild<ReadingView *>() || !mixed.findChild<QWebEngineView *>()) qFatal("Mixed Flowchart did not fall back");
        if (evaluate(webView(mixed), "document.querySelectorAll('.diagram svg').length").toInt() != 1) qFatal("Missing mixed Flowchart svg");
        printf("mixed fallback OK\n");
    }
    return 0;
}

static QList<QRectF> readingDiagramRects(ReadingView *reader, QWebEngineView *web) {
    QList<QRectF> rects;
    if (reader) {
        const int scroll = reader->verticalScrollBar()->value();
        for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
            const auto style = block.blockFormat();
            if (!style.hasProperty(DiagramId)) continue;
            const auto rect = reader->document()->documentLayout()->blockBoundingRect(block);
            rects.append(style.property(FigureRect).toRectF().translated(rect.topLeft() - QPointF(0, scroll)));
        }
    } else {
        const auto list = evaluate(*web, R"JS([...document.querySelectorAll('.diagram svg')].map(svg => {
            const r = svg.getBoundingClientRect();
            return [r.x, r.y, r.width, r.height];
        }))JS").toList();
        for (const auto &entry : list) {
            const auto values = entry.toList();
            rects.append({values[0].toDouble(), values[1].toDouble(), values[2].toDouble(), values[3].toDouble()});
        }
    }
    return rects;
}

static void triggerDiagramMenu(MarkdownPreview &preview, ReadingView *reader, QWebEngineView *web, const QPoint &pos,
                               const QString &actionText, const QString &savePath = {}) {
    QTimer timer;
    bool triggered = false;
    bool saved = savePath.isEmpty();
    QObject::connect(&timer, &QTimer::timeout, [&] {
        if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
            for (auto *action : menu->actions()) {
                if (action->text() == actionText) {
                    action->trigger();
                    triggered = true;
                    menu->close();
                    if (saved) timer.stop();
                    return;
                }
            }
            qFatal("Missing context menu action: %s", qPrintable(actionText));
        }
        if (!savePath.isEmpty()) {
            if (auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                file->findChild<QLineEdit *>("fileNameEdit")->setText(savePath);
                static_cast<QDialog *>(file)->accept();
                saved = true;
                timer.stop();
            }
        }
    });
    timer.start(25);
    preview.setFocus();
    if (reader) {
        QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
        QApplication::sendEvent(reader->viewport(), &event);
    } else {
        auto *surface = web->focusProxy();
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent click(type, pos, surface->mapToGlobal(pos), Qt::RightButton,
                              type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(surface, &click);
        }
    }
    for (int i = 0; i < 250 && (!triggered || !saved); ++i) waitForEvents(20);
    timer.stop();
    if (!triggered || !saved) qFatal("Context menu action timed out: %s", qPrintable(actionText));
}

static void findDiagramLabel(MarkdownPreview &preview, QWebEngineView *web, const QString &label, bool visible, bool select = false) {
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    dialog->findChild<QComboBox *>("findText")->setEditText(label);
    dialog->findChild<QPushButton *>("findAction2")->click();
    const auto count = dialog->findChild<QLabel *>("findResult")->text();
    if (!count.startsWith(visible ? "1 " : "0 ")) qFatal("Wrong visible label count: %s", qPrintable(count));
    if (select) dialog->findChild<QPushButton *>("findAction1")->click();
    dialog->close();
    preview.setFocus();
    waitForEvents(100);
}

static void copyAndSaveDiagram(MarkdownPreview &preview, ReadingView *reader, QWebEngineView *web, const QPoint &pos,
                               const QString &prefix = {}) {
    QApplication::clipboard()->clear();
    triggerDiagramMenu(preview, reader, web, pos, "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    if (!QApplication::clipboard()->image().save(prefix + "copied.png")) qFatal("Missing copied diagram");
    const auto path = QDir::current().absoluteFilePath(prefix + "saved.png");
    triggerDiagramMenu(preview, reader, web, pos, "保存图片…", path);
    for (int i = 0; i < 200 && !QFileInfo::exists(path); ++i) waitForEvents(15);
    if (QImage(path).isNull()) qFatal("Missing saved diagram");
}

int probeReadingMermaidFlow(const QString &backend) {
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);
    MarkdownPreview preview;
    preview.resize(700, 560);
    preview.show();
    preview.setFocus();
    const QString basic = "# Plan\n\n```mermaid\ngraph LR\nA[Start] --> B[End]\n```\n";
    const QString down = "\n```mermaid\nflowchart TD\nA[开始] --> B[编写文档] --> C[发布]\n```\n";
    render(preview, basic, "basic");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend after Mermaid (native=%d, reader=%d)", int(native), int(bool(reader)));
    auto *web = native ? nullptr : &webView(preview);
    auto capture = [&](const QString &name, int count) {
        waitForEvents(400);
        const auto rects = readingDiagramRects(reader, web);
        if (rects.size() != count) qFatal("Wrong Mermaid diagram count");
        for (int i = 0; i < count; ++i) {
            const auto box = rects[i];
            printf("%s-%d %.2f %.2f %.2f %.2f\n", qPrintable(name), i, box.x(), box.y(), box.width(), box.height());
        }
        fflush(stdout);
        if (!preview.grab().save(name + ".png")) qFatal("Cannot capture Mermaid");
        if (web) {
            QFile file(name + ".html");
            if (!file.open(QIODevice::WriteOnly)) qFatal("Cannot save Mermaid HTML");
            file.write(evaluate(*web, "document.querySelector('main').innerHTML").toString().toUtf8());
        }
        return rects.first();
    };
    const auto box = capture("basic", 1);
    copyAndSaveDiagram(preview, reader, web, box.center().toPoint());
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    preview.resize(320, 560);
    capture("narrow", 1);
    render(preview, basic + down, "multi");
    capture("multi", 2);
    findDiagramLabel(preview, web, "编写", true, true);
    capture("found", 2);
    copyAndSaveDiagram(preview, reader, web, readingDiagramRects(reader, web).last().center().toPoint(), "down-");
    const QString fork = "```mermaid\nflowchart LR\nA[Start] --> B[Build]\nA --> C[Test]\n```\n";
    const QString three = "\n```mermaid\ngraph BT\nA[选项]-->B[甲]\nA-->C[乙]\nA-->D[丙]\n```\n";
    render(preview, fork + three, "forks");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid forks fell back to WebEngine");
    const auto first = capture("forks", 2);
    copyAndSaveDiagram(preview, reader, web, first.center().toPoint(), "fork-");
    findDiagramLabel(preview, web, "乙", true, true);
    capture("fork-found", 2);
    copyAndSaveDiagram(preview, reader, web, readingDiagramRects(reader, web).last().center().toPoint(), "three-");
    render(preview, "```mermaid\nflowchart LR\nA[Start]-->B[One]\nA-->C[Two]\nB-->D[End]\nC-->D\n```\n", "join");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid join fell back to WebEngine");
    const auto join = capture("join", 1);
    findDiagramLabel(preview, web, "End", true);
    copyAndSaveDiagram(preview, reader, web, join.center().toPoint(), "join-");
    render(preview, "```mermaid\nflowchart TD\nA[开始]-->B[结束]\nB-->A\n```\n", "cycle");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid cycle fell back to WebEngine");
    const auto cycle = capture("cycle", 1);
    findDiagramLabel(preview, web, "开始", true);
    copyAndSaveDiagram(preview, reader, web, cycle.center().toPoint(), "cycle-");
    render(preview, "```mermaid\nflowchart TD\nA{Ready} -->|yes| B[Go]\nA -->|no| C[Stop]\n```\n", "decision");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid decision fell back to WebEngine");
    const auto decision = capture("decision", 1);
    findDiagramLabel(preview, web, "yes", true, true);
    capture("decision-found", 1);
    copyAndSaveDiagram(preview, reader, web, decision.center().toPoint(), "decision-");
    render(preview, "```mermaid\nflowchart TD\nA[编写文档] --> B{示例通过？}\nB -->|是| C[发布]\nB -->|否| A\n```\n", "retry");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid retry fell back to WebEngine");
    const auto retry = capture("retry", 1);
    findDiagramLabel(preview, web, "否", true, true);
    capture("retry-found", 1);
    copyAndSaveDiagram(preview, reader, web, retry.center().toPoint(), "retry-");
    render(preview, "```mermaid\nflowchart LR\nA[Long sample label for node] --> B[End]\n```\n", "wrapped");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid wrapped fell back to WebEngine");
    const auto wrapped = capture("wrapped", 1);
    findDiagramLabel(preview, web, "label", true, true);
    capture("wrapped-found", 1);
    copyAndSaveDiagram(preview, reader, web, wrapped.center().toPoint(), "wrapped-");
    render(preview, "```mermaid\nflowchart LR\n    A[\"<b> Bold </b> and <i> Italic </i>\"] --> B[\"<strong> Strong </strong> <em> Em </em>\"]\n```\n", "labels");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid labels fell back to WebEngine");
    const auto labels = capture("labels", 1);
    findDiagramLabel(preview, web, "Italic", true, true);
    capture("labels-found", 1);
    copyAndSaveDiagram(preview, reader, web, labels.center().toPoint(), "labels-");
    render(preview, "```mermaid\nsequenceDiagram\n    participant U as 用户\n    participant N as QSNote\n    U->>N: 修改正文\n    N-->>U: 实时更新预览\n```\n", "sequence");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid sequence fell back to WebEngine");
    const auto seq = capture("sequence", 1);
    findDiagramLabel(preview, web, "修改正文", true, true);
    capture("sequence-found", 1);
    copyAndSaveDiagram(preview, reader, web, seq.center().toPoint(), "sequence-");
    render(preview, "```mermaid\nclassDiagram\n    Notebook \"1\" --> \"many\" Note\n    class Note {\n        +String title\n        +save()\n    }\n```\n", "classdiag");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid classDiagram fell back to WebEngine");
    const auto cls = capture("classdiag", 1);
    findDiagramLabel(preview, web, "title", true, true);
    capture("classdiag-found", 1);
    copyAndSaveDiagram(preview, reader, web, cls.center().toPoint(), "classdiag-");
    render(preview, "```mermaid\ngantt\n    title 迭代计划\n    dateFormat YYYY-MM-DD\n    section 开发\n    核心功能 :a, 2026-12-01, 3d\n    文档整理 :b, after a, 2d\n```\n", "gantt");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid gantt fell back to WebEngine");
    const auto gantt = capture("gantt", 1);
    findDiagramLabel(preview, web, "核心功能", true, true);
    capture("gantt-found", 1);
    copyAndSaveDiagram(preview, reader, web, gantt.center().toPoint(), "gantt-");
    render(preview, "```mermaid\npie title 时间分配\n    \"研发\" : 6\n    \"文档\" : 3\n    \"发布\" : 1\n```\n", "pie");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid pie fell back to WebEngine");
    const auto pie = capture("pie", 1);
    findDiagramLabel(preview, web, "研发", true, true);
    capture("pie-found", 1);
    copyAndSaveDiagram(preview, reader, web, pie.center().toPoint(), "pie-");
    render(preview, "```mermaid\nxychart\n    title \"每周完成篇数\"\n    x-axis [\"第一周\", \"第二周\", \"第三周\"]\n    y-axis \"篇数\" 0 --> 10\n    bar [2, 5, 8]\n    line [3, 6, 9]\n```\n", "xychart");
    if (native && !preview.findChild<ReadingView *>()) qFatal("Mermaid xychart fell back to WebEngine");
    const auto xy = capture("xychart", 1);
    findDiagramLabel(preview, web, "第二周", true, true);
    capture("xychart-found", 1);
    copyAndSaveDiagram(preview, reader, web, xy.center().toPoint(), "xychart-");
    if (native) {
        render(preview, basic + "\n```mermaid\nflowchart TD\nA-->B{Ready}\n```\n", "mixed");
        if (preview.findChild<ReadingView *>() || evaluate(webView(preview), "document.querySelectorAll('.diagram svg').length").toInt() != 2)
            qFatal("Expected full Mermaid WebEngine fallback");
    }
    return 0;
}

int probeReadingMarkmap(const QString &backend, const QString &variant) {
    const bool mindmap = variant == "mindmap";
    const bool cards = variant == "cards";
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);
    MarkdownPreview preview;
    preview.resize(700, 560);
    preview.show();
    preview.setFocus();
    QString project = mindmap
        ? "# Plan\n\n```mermaid\nmindmap\n    root((项目计划))\n        需求\n            用户调研\n                访谈\n                问卷\n        开发\n            编码\n            测试\n```\n\nEnd\n"
        : "# Plan\n\n```markmap\n# 项目计划\n\n## 需求\n- 用户调研\n  - 访谈\n  - 问卷\n\n## 开发\n- 编码\n- 测试\n```\n\nEnd\n";
    if (variant == "rich") project.replace("需求", "**需求**").replace("访谈", "*访谈*").replace("测试", "**测试**");
    if (cards) project.replace("# 项目计划", "---\nmarkmap:\n  theme: cards\n---\n# 项目计划");
    render(preview, project, "project");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend after Markmap (native=%d, reader=%d)", int(native), int(bool(reader)));
    auto *web = native ? nullptr : &webView(preview);
    auto *surface = native ? reader->viewport() : web->focusProxy();
    auto capture = [&](const QString &name) {
        waitForEvents(680);
        const auto rects = readingDiagramRects(reader, web);
        if (rects.isEmpty()) qFatal("Missing Markmap");
        const auto box = rects.first();
        printf("%s %.2f %.2f %.2f %.2f\n", qPrintable(name), box.x(), box.y(), box.width(), box.height());
        fflush(stdout);
        if (!preview.grab().save(name + ".png")) qFatal("Cannot capture Markmap");
        return box;
    };
    const auto box = capture("initial");
    if (web) {
        const auto svg = evaluate(*web, "document.querySelector('.diagram svg').outerHTML").toString();
        if (mindmap && (!svg.contains("class=\"markmap ") || evaluate(*web, "typeof mermaid").toString() != "undefined"))
            qFatal("Expected Markmap without loading Mermaid");
        QFile file("map.svg");
        if (!file.open(QIODevice::WriteOnly)) qFatal("Cannot save SVG");
        file.write(svg.toUtf8());
    }
    auto gesture = [&](const QPoint &pos, const QPoint &delta = {}) {
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease}) {
            if (type == QEvent::MouseMove && delta.isNull()) continue;
            const auto at = type == QEvent::MouseButtonPress ? pos : pos + delta;
            QMouseEvent event(type, at, surface->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(surface, &event);
            waitForEvents(35);
        }
    };
    // Toggle the first branch. Its anchor stays fixed across the layout change.
    const qreal scale = (box.width() - 48) / (cards ? 530 : 498.6875);
    const auto anchor = cards ? QPointF(224 - 263.75, -30.25) : QPointF(208 - 247.34375, -10 - .875);
    const auto toggle = (box.center() + QPointF(-4, 0) + anchor * scale).toPoint();
    gesture(toggle);
    capture("folded");
    findDiagramLabel(preview, web, "访谈", false);
    gesture(toggle);
    capture("expanded");
    findDiagramLabel(preview, web, "访谈", true);
    gesture(box.center().toPoint(), {12, 36});
    capture("dragged");
    gesture(toggle + QPoint(12, 36));
    capture("drag-folded");

    copyAndSaveDiagram(preview, reader, web, box.center().toPoint());

    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    preview.resize(480, 560);
    capture("narrow");
    render(preview, project + "\n```markmap\n# Root\n- Branch\n```\n" + QString("\nText.\n").repeated(30), "multi");
    const auto center = capture("multi").center().toPoint();
    if (readingDiagramRects(reader, web).size() != 2) qFatal("Missing second map");
    QWheelEvent wheel(center, surface->mapToGlobal(center), {}, {0, -120}, Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QApplication::sendEvent(surface, &wheel);
    const auto scrolled = capture("wheel");
    if (scrolled.center().y() >= center.y() - 1) qFatal("Markmap swallowed wheel");
    if (native) {
        render(preview, project + "\n```markmap\n# **Bold**\n- Child\n```\n", "mixed");
        if (!preview.findChild<ReadingView *>()) qFatal("Unexpected fallback for a bold Markmap label");
        render(preview, project + "\n```markmap\n# **Root**\n- [link](https://example.org)\n```\n", "linked");
        if (preview.findChild<ReadingView *>() || evaluate(webView(preview), "document.querySelectorAll('.diagram svg').length").toInt() != 2)
            qFatal("Expected full Markmap WebEngine fallback");
        if (evaluate(webView(preview), "document.querySelector('.diagram svg a')?.getAttribute('href')") != "https://example.org")
            qFatal("Markmap link target lost");
    }
    return 0;
}

int probeReadingWaveDrom(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    QSettings().setValue("Appearance/mode", "light");
    qApp->setProperty("nativeReading", native);

    MarkdownPreview preview;
    preview.resize(700, 560);
    preview.show();
    preview.setFocus();

    const QString basicDoc =
        "# WaveDrom\n\n"
        "```wave\n"
        "{\n"
        "  \"signal\": [\n"
        "    { \"name\": \"clk\", \"wave\": \"p.......\" },\n"
        "    { \"name\": \"valid\", \"wave\": \"0.1..0..\" },\n"
        "    { \"name\": \"data\", \"wave\": \"x.==.x..\", \"data\": [\"A\", \"B\"] }\n"
        "  ]\n"
        "}\n"
        "```\n";
    render(preview, basicDoc, "basic");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native)
        qFatal("Wrong backend after WaveDrom (native=%d, reader=%d)", int(native), int(bool(reader)));
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(180);
    if (!preview.grab().save("light.png")) qFatal("Cannot capture light");

    auto diagramRects = [&] { return readingDiagramRects(reader, web); };

    const auto rects = diagramRects();
    if (rects.size() != 1) qFatal("Expected 1 WaveDrom diagram, got %lld", qlonglong(rects.size()));
    printf("basic %.2f %.2f %.2f %.2f\n", rects[0].x(), rects[0].y(), rects[0].width(), rects[0].height());
    fflush(stdout);

    // Search finds heading and does not match JSON source keys.
    preview.showFind();
    if (web) evaluate(*web, "true");
    auto *dialog = preview.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *resultLabel = dialog->findChild<QLabel *>("findResult");
    auto countMatches = [&](const QString &term) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction2")->click();
        return resultLabel->text();
    };
    if (!countMatches("\"signal\"").startsWith("0 ")) qFatal("Search matched WaveDrom source: %s", qPrintable(resultLabel->text()));
    if (!countMatches("WaveDrom").startsWith("1 ")) qFatal("Search missed heading: %s", qPrintable(resultLabel->text()));
    dialog->close();

    auto triggerMenu = [&](const QPoint &pos, const QString &actionText, const QString &savePath = {}) {
        triggerDiagramMenu(preview, reader, web, pos, actionText, savePath);
    };

    QApplication::clipboard()->clear();
    triggerMenu(rects[0].center().toPoint(), "复制图片");
    for (int i = 0; i < 200 && QApplication::clipboard()->image().isNull(); ++i) waitForEvents(15);
    const auto copied = QApplication::clipboard()->image();
    if (copied.isNull() || !copied.save("copied.png")) qFatal("Missing copied WaveDrom image");
    printf("copied %dx%d\n", copied.width(), copied.height());

    const auto savedPath = QDir::current().absoluteFilePath("saved-basic.png");
    triggerMenu(rects[0].center().toPoint(), "保存图片…", savedPath);
    for (int i = 0; i < 200 && !QFileInfo::exists(savedPath); ++i) waitForEvents(15);
    const QImage savedImg(savedPath);
    if (savedImg.isNull()) qFatal("Missing saved WaveDrom image");
    printf("saved-basic %dx%d\n", savedImg.width(), savedImg.height());

    if (native) {
        auto clickLeft = [&](const QPoint &pos) {
            auto *surface = reader->viewport()->childAt(pos);
            if (!surface) surface = reader->viewport();
            const auto point = surface->mapFrom(&preview, pos);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, point, surface->mapToGlobal(point), Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(surface, &event);
            }
            waitForEvents(180);
        };
        clickLeft(rects[0].center().toPoint());
        auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (!viewer || !viewer->isVisible()) qFatal("WaveDrom zoom viewer did not open");
        if (!preview.grab().save("zoom.png")) qFatal("Cannot capture zoom");
        clickLeft(preview.rect().center());
        viewer = reader->viewport()->findChild<QAbstractButton *>();
        if (viewer && viewer->isVisible()) qFatal("WaveDrom zoom viewer did not close");
    }

    // Dark theme + multi-diagram on same page (groups + edges/tspan + reg bitfield scaled to viewport).
    QSettings().setValue("Appearance/mode", "dark");
    preview.applyReaderSettings();
    const QString multiDoc =
        "```wavedrom\n"
        "{\n"
        "  \"signal\": [\n"
        "    { \"name\": \"clk\", \"wave\": \"P....\" },\n"
        "    [\"Bus\", { \"name\": \"req\", \"wave\": \"01..0\" }, { \"name\": \"d\", \"wave\": \"x3.4x\", \"data\": [\"A\", \"B\"] }]\n"
        "  ],\n"
        "  \"head\": { \"text\": \"Multi-0\", \"tick\": 0 }\n"
        "}\n"
        "```\n\n"
        "```wave\n"
        "{\n"
        "  \"signal\": [\n"
        "    { \"name\": \"<b>CLK</b>\", \"wave\": \"p....\", \"node\": \".a..b\" },\n"
        "    { \"name\": \"D<sub>0</sub>\", \"wave\": \"x3.4x\", \"data\": [\"<i>in</i>\", \"out\"], \"node\": \"..c.d\" }\n"
        "  ],\n"
        "  \"edge\": [\"a~>c t_su\", \"c->d hold\"]\n"
        "}\n"
        "```\n\n"
        "```wavedrom\n"
        "{\n"
        "  \"reg\": [\n"
        "    { \"bits\": 8, \"name\": \"opcode\", \"type\": 4 },\n"
        "    { \"bits\": 8, \"name\": \"addr\", \"type\": 2 },\n"
        "    { \"bits\": 16, \"name\": \"imm\", \"type\": 5 }\n"
        "  ],\n"
        "  \"config\": { \"hspace\": 600 }\n"
        "}\n"
        "```\n";
    render(preview, multiDoc, "multi");
    waitForEvents(180);
    const auto mRects = diagramRects();
    if (mRects.size() != 3) qFatal("Expected 3 multi WaveDrom diagrams, got %lld", qlonglong(mRects.size()));
    if (!preview.grab().save("dark-multi.png")) qFatal("Cannot capture dark-multi");
    for (int i = 0; i < 3; ++i) {
        printf("multi-%d %.2f %.2f %.2f %.2f\n", i, mRects[i].x(), mRects[i].y(), mRects[i].width(), mRects[i].height());
    }
    fflush(stdout);

    const auto multi1Path = QDir::current().absoluteFilePath("saved-multi-1.png");
    triggerMenu(mRects[1].center().toPoint(), "保存图片…", multi1Path);
    for (int i = 0; i < 200 && !QFileInfo::exists(multi1Path); ++i) waitForEvents(15);
    const QImage multi1Img(multi1Path);
    if (multi1Img.isNull()) qFatal("Missing saved multi-1 WaveDrom image");
    printf("saved-multi-1 %dx%d\n", multi1Img.width(), multi1Img.height());

    // Wide reg bitfield (809x85) scales down cleanly inside 700px viewport while preserving 2x 1618x170 export.
    const QString wideRegDoc =
        "```wavedrom\n"
        "{\n"
        "  \"reg\": [\n"
        "    { \"bits\": 8, \"name\": \"opcode\", \"type\": 4 },\n"
        "    { \"bits\": 8, \"name\": \"addr\", \"type\": 2 },\n"
        "    { \"bits\": 16, \"name\": \"imm\", \"type\": 5 }\n"
        "  ]\n"
        "}\n"
        "```\n";
    render(preview, wideRegDoc, "wide-reg");
    waitForEvents(180);
    const auto wRects = diagramRects();
    if (wRects.size() != 1) qFatal("Expected 1 wide-reg diagram, got %lld", qlonglong(wRects.size()));
    printf("wide-reg %.2f %.2f %.2f %.2f\n", wRects[0].x(), wRects[0].y(), wRects[0].width(), wRects[0].height());
    const auto widePath = QDir::current().absoluteFilePath("saved-wide-reg.png");
    triggerMenu(wRects[0].center().toPoint(), "保存图片…", widePath);
    for (int i = 0; i < 200 && !QFileInfo::exists(widePath); ++i) waitForEvents(15);
    const QImage wideImg(widePath);
    if (wideImg.isNull()) qFatal("Missing saved wide-reg image");
    printf("saved-wide-reg %dx%d\n", wideImg.width(), wideImg.height());

    // Error layout in dark & light themes + search + recovery.
    const QString badDoc = "```wavedrom\n{\n  signal: [\n}\n```\n";
    render(preview, badDoc, "bad");
    waitForEvents(180);
    if (!diagramRects().isEmpty()) qFatal("Unexpected diagram on WaveDrom error");
    if (!preview.grab().save("error-dark.png")) qFatal("Cannot capture error-dark");

    auto printErrorLayout = [&](const char *phase) {
        if (native) {
            QRectF errorRect;
            for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
                const auto style = block.blockFormat();
                const auto r = reader->document()->documentLayout()->blockBoundingRect(block);
                if (style.hasProperty(RawCodeHeight)) {
                    const QRectF panel(r.x() + style.leftMargin() - 16, r.y() - 16, r.width() + 32, style.doubleProperty(RawCodeHeight));
                    printf("%s PRE %.2f %.2f %.2f %.2f\n", phase, panel.x(), panel.y(), panel.width(), panel.height());
                } else if (!style.boolProperty(CodeLine) && !block.text().isEmpty()) {
                    const QRectF line(r.x(), r.y(), r.width(), block.layout()->lineCount() * style.lineHeight());
                    errorRect = errorRect.isNull() ? line : errorRect.united(line);
                }
            }
            if (!errorRect.isNull())
                printf("%s P %.2f %.2f %.2f %.2f\n", phase, errorRect.x(), errorRect.y(), errorRect.width(), errorRect.height());
        } else {
            const auto items = evaluate(*web, R"JS([...document.querySelectorAll('#content article pre, #content article p.render-error')].map(el => {
                const r = el.getBoundingClientRect();
                return [el.tagName, r.x, r.y, r.width, r.height];
            }))JS").toList();
            for (const auto &entry : items) {
                const auto v = entry.toList();
                printf("%s %s %.2f %.2f %.2f %.2f\n", phase, qPrintable(v[0].toString()), v[1].toDouble(), v[2].toDouble(),
                       v[3].toDouble(), v[4].toDouble());
            }
        }
        fflush(stdout);
    };
    printErrorLayout("err-dark");

    preview.showFind();
    if (web) evaluate(*web, "true");
    if (!countMatches("signal: [").startsWith("1 ")) qFatal("Search missed WaveDrom error source");
    if (!countMatches("图表渲染失败：").startsWith("1 ")) qFatal("Search missed WaveDrom error prefix");
    dialog->close();

    QSettings().setValue("Appearance/mode", "light");
    preview.applyReaderSettings();
    waitForEvents(180);
    if (!preview.grab().save("error-light.png")) qFatal("Cannot capture error-light");
    printErrorLayout("err-light");

    render(preview, basicDoc, "recovered");
    waitForEvents(180);
    if (diagramRects().size() != 1) qFatal("Did not recover from WaveDrom error");

    // Mixed $x$ + wavedrom falls back cleanly to WebEngine.
    if (native) {
        MarkdownPreview mixed;
        mixed.resize(700, 520);
        mixed.show();
        render(mixed, "$x$\n\n```wave\n{\"signal\": [{\"name\": \"clk\", \"wave\": \"p...\"}]}\n```\n", "mixed");
        if (mixed.findChild<ReadingView *>() || !mixed.findChild<QWebEngineView *>()) qFatal("Mixed WaveDrom did not fall back");
        if (evaluate(webView(mixed), "document.querySelectorAll('.diagram svg').length").toInt() != 1) qFatal("Missing mixed WaveDrom svg");
        printf("mixed fallback OK\n");
    }
    return 0;
}

int probeReadingFind(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    saveFixture("search.md", "# 查找 🌱\n\n" + QString("## Heading\n\nTest **word**\n\n").repeated(100) + "```text\n示例 Code\n```\n");
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    auto *workspace = window.findChild<EditorWorkspace *>();
    workspace->openExternalFile(QDir::current().absoluteFilePath("search.md"));
    auto *preview = workspace->findChild<MarkdownPreview *>();
    auto *reader = preview->findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview->findChild<QWebEngineView *>()) == native) qFatal("Wrong backend");
    int last = -1;
    QObject::connect(preview, &MarkdownPreview::rendered, &window, [&](int revision) { last = revision; });
    waitForPreview(*preview, last, 0);
    preview->setFocus();
    waitForEvents(150);
    checkPreviewFind(*preview);
    preview->showFind();
    if (!native) evaluate(webView(*preview), "true");
    auto *dialog = preview->findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    for (const QString &term : {"复制|Copy", "示例 Code"}) {
        query->setEditText(term);
        dialog->findChild<QPushButton *>("findAction1")->click();
        const auto result = dialog->findChild<QLabel *>("findResult")->text();
        if (term == "复制|Copy") {
            if (result != "未找到匹配内容") qFatal("Search included controls: %s", qPrintable(result));
        } else {
            const auto selected = reader ? reader->textCursor().selectedText() : evaluate(webView(*preview), "getSelection().toString()").toString();
            if (selected != term) qFatal("Missing code result");
        }
        printf("%s %s %s\n", qPrintable(backend), qPrintable(term), qPrintable(result));
    }
    waitForEvents(150);
    if (!window.grab().save("find.png")) qFatal("Cannot save search");
    dialog->close();
    auto *tabs = workspace->findChild<QTabBar *>("noteTabs");
    tabs->tabCloseRequested(tabs->currentIndex());
    if (!window.findChild<QTreeWidget *>("findResults")->topLevelItem(0)->isDisabled()) qFatal("Stale results");
    return 0;
}

int probeReadingPosition(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    MarkdownPreview preview;
    preview.resize(900, 500);
    preview.show();
    QImage image(900, 450, QImage::Format_RGB32);
    image.fill(Qt::green);
    if (!image.save("sample.png")) qFatal("Missing image");
    const QString source = "Before\n\n![Figure](sample.png =50%x)\n\n" + QString("中文 **text**\n\n").repeated(60);
    render(preview, source, "position");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native) qFatal("Wrong backend");
    auto *web = native ? nullptr : &webView(preview);
    auto check = [&](const char *phase, int expected) {
        waitForEvents(200);
        int line = -2;
        if (!preview.querySyncLine(false, [&](int value) { line = value; })) qFatal("No sync query");
        for (int i = 0; i < 200 && line == -2; ++i) waitForEvents(5);
        const auto y = native ? reader->verticalScrollBar()->value() : evaluate(*web, "scrollY").toInt();
        const auto height = native ? reader->document()->findBlock(reader->positionForLine(2)).blockFormat().property(FigureRect).toRectF().height()
                                   : evaluate(*web, "document.querySelector('article img').getBoundingClientRect().height").toDouble();
        printf("%s %d %d %.2f\n", phase, line, y, height);
        fflush(stdout);
        if (height < 1 || (expected >= 0 && line != expected)) qFatal("%s line %d expected %d", phase, line, expected);
        return y;
    };
    preview.scrollToLine(44);
    check("wide", 44);
    preview.resize(460, 500);
    check("narrow", 44);
    QSettings().setValue("reader/fontSize", 20);
    preview.applyReaderSettings();
    check("larger", 44);
    preview.scrollToLine(64, true);
    const int centered = check("center", -1);
    preview.resize(900, 500);
    const int wide = check("wide-center", -1);
    if (qAbs(wide - centered - 108) > 1) qFatal("Lost centered anchor");
    preview.scrollToLine(64);
    const int top = check("top", 64);
    if (top - wide != 250) qFatal("Wrong centering");
    if (native) reader->verticalScrollBar()->setValue(top + 11);
    else evaluate(*web, "window.scrollBy(0,11); true");
    const int manual = check("manual", -1);
    render(preview, source + "Changed", "position");
    if (check("edit", -1) != manual) qFatal("Content update changed scroll position");
    render(preview, source, "new-document");
    check("reset", 0);
    return 0;
}

int probeHeadings(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    MarkdownPreview preview;
    preview.resize(700, 420);
    preview.show();
    const auto body = QString("中文 **text**\n\n").repeated(15);
    render(preview, "# Start\n\n" + body + "## Notes\n\n" + body + "# Middle\n\n" + body + "## Notes\n\n" + body + "# End\n\n" + body, "headings");
    auto *reader = preview.findChild<ReadingView *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native) qFatal("Wrong backend");
    auto *web = native ? nullptr : &webView(preview);
    auto check = [&](int expected, const QString &phase) {
        waitForEvents(180);
        int line = -2;
        if (!preview.querySyncLine(false, [&](int value) { line = value; })) qFatal("No sync query");
        for (int i = 0; i < 200 && line == -2; ++i) waitForEvents(5);
        if (line != expected) qFatal("%s line %d expected %d", qPrintable(phase), line, expected);
        const int y = native ? reader->verticalScrollBar()->value() : evaluate(*web, "scrollY").toInt();
        if (!preview.grab().save(phase + ".png")) qFatal("Cannot capture heading");
        printf("%s %d %d\n", qPrintable(phase), line, y);
        fflush(stdout);
    };
    preview.setHeadingFoldingEnabled(true);
    waitForEvents(150);
    preview.showHeadingNavigation();
    auto *list = preview.findChild<QListWidget *>("readerHeadingList");
    auto *query = preview.findChild<QLineEdit *>("readerHeadingFilter");
    if (!list || !query) qFatal("Missing heading dialog");
    for (int i = 0; i < 100 && !list->count(); ++i) waitForEvents(10);
    if (list->count() != 5 || list->item(1)->text() != "  Notes" || list->item(3)->text() != "  Notes")
        qFatal("Wrong heading hierarchy");
    query->setText("notEs");
    if (list->currentRow() != 1 || !list->item(2)->isHidden() || list->item(3)->isHidden()) qFatal("Wrong heading filter");
    list->setCurrentRow(3);
    query->returnPressed();
    check(96, "second");
    preview.scrollToAnchor("notes");
    check(32, "first");
    preview.scrollToAnchor("missing");
    check(32, "missing");
    preview.scrollToLine(0);
    waitForEvents(120);
    if (native) {
        const auto cursor = reader->document()->find("Start");
        const auto point = reader->cursorRect(cursor).center() + QPoint(22, 0);
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent click(type, point, reader->viewport()->mapToGlobal(point), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(reader->viewport(), &click);
        }
    } else {
        evaluate(*web, "document.querySelector('.vx-heading-fold-toggle').click(); true");
    }
    waitForEvents(150);
    if (native ? reader->document()->find("Notes").block().isVisible()
               : evaluate(*web, "document.getElementById('notes').getClientRects().length").toInt() != 0)
        qFatal("Fold did not hide the nested heading");
    check(0, "folded");
    preview.scrollToAnchor("notes-1");
    check(96, "sibling");
    preview.scrollToAnchor("notes");
    check(32, "revealed");
    auto expand = [&](bool expanded) {
        if (native) {
            QTimer::singleShot(30, &preview, [expanded] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu) qFatal("Missing fold menu");
                for (auto *action : menu->actions()) {
                    if (action->text() == (expanded ? "展开所有章节" : "折叠所有章节")) {
                        action->trigger();
                        menu->close();
                        return;
                    }
                }
                qFatal("Missing fold action");
            });
            reader->customContextMenuRequested(QPoint(30, 30));
        } else {
            evaluate(*web, expanded ? "qsnotePreview.expandAll(); true" : "qsnotePreview.expandAll(false); true");
        }
        waitForEvents(150);
    };
    expand(false);
    if (native ? reader->document()->find("中文").block().isVisible()
               : evaluate(*web, "document.querySelector('article p').getClientRects().length").toInt() != 0)
        qFatal("Fold all failed");
    preview.scrollToLine(100);
    check(100, "nested");
    expand(true);
    preview.scrollToLine(32);
    check(32, "expanded");
    preview.setHeadingFoldingEnabled(false);
    preview.scrollToLine(96);
    check(96, "disabled");
    return 0;
}

int probeReadingScroll(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    MarkdownPreview preview;
    preview.resize(900, 500);
    preview.show();
    const QString section = "## Heading\n\n中文 🌱 **text** for test.\n\n";
    render(preview, section.repeated(1500), "scroll");
    auto *reader = preview.findChild<QTextEdit *>();
    if (bool(reader) != native || bool(preview.findChild<QWebEngineView *>()) == native) qFatal("Wrong backend");
    auto *web = native ? nullptr : &webView(preview);
    waitForEvents(150);
    if (auto *view = preview.findChild<ReadingView *>()) {
        for (int line = 0; line < 6000; line += 2) {
            const int position = view->positionForLine(line);
            const auto block = view->document()->findBlock(position);
            if (block.position() != position || view->lineForPosition(position + block.length() - 2) != line
                || block.text() != (line % 4 ? "中文 🌱 text for test." : "Heading"))
                qFatal("Wrong source mapping at %d", line);
        }
    }
    int reverse = -1;
    QObject::connect(&preview, &MarkdownPreview::sourceLineChanged, &preview, [&](int value) { reverse = value; });
    auto query = [&](bool dirty) {
        int result = -2;
        if (!preview.querySyncLine(dirty, [&](int value) { result = value; })) qFatal("No sync line query");
        for (int i = 0; i < 200 && result == -2; ++i) waitForEvents(5);
        if (result == -2) qFatal("Missing sync line");
        return result;
    };
    for (int i = 0; i < 40; ++i) {
        const int target = 137 * (i % 2 ? 40 - i : i);
        reverse = -1;
        preview.scrollToLine(target);
        waitForEvents(100);
        const int line = query(false);
        if (qAbs(line - target) > 1 || reverse != -1 || query(true) != -1) qFatal("Forward mismatch %d at %d, echo %d", line, target, reverse);
        const auto y = native ? reader->verticalScrollBar()->value() : evaluate(*web, "scrollY").toInt();
        if (native) reader->verticalScrollBar()->setValue(y + 120);
        else evaluate(*web, "window.scrollBy(0,120); true");
        for (int j = 0; j < 200 && reverse < 0; ++j) waitForEvents(5);
        if (qAbs(reverse - target - 4) > 1 || query(false) != reverse) qFatal("Reverse mismatch %d at %d", reverse, target);
        printf("%d %d %d %d\n", target, y, line, reverse);
    }
    return 0;
}

int probeReadingWorkspace(const QString &backend) {
    if (backend != "native" && backend != "web") qFatal("Unknown reading backend");
    const bool native = backend == "native";
    qApp->setProperty("nativeReading", native);
    const auto source = readFixture("note/source.md");
    QImage image(640, 96, QImage::Format_RGB32);
    image.fill(QColor("#268754"));
    if (!image.save("note/sample.png")) qFatal("Cannot create image");
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    auto *workspace = window.findChild<EditorWorkspace *>();
    workspace->openExternalFile(QDir::current().absoluteFilePath("note/source.md"));
    auto *preview = workspace->findChild<MarkdownPreview *>();
    int last = -1;
    QObject::connect(preview, &MarkdownPreview::rendered, &window, [&](int revision) {
        if (revision != preview->revision()) qFatal("Obsolete preview");
        last = revision;
    });
    waitForPreview(*preview, last, 0);
    auto *reader = preview->findChild<QTextEdit *>();
    auto *web = preview->findChild<QWebEngineView *>();
    if (bool(reader) != native || bool(web) == native) qFatal("Requested %s, got text=%d web=%d", qPrintable(backend), !!reader, !!web);
    auto *content = native ? static_cast<QWidget *>(reader) : &webView(*preview);
    for (const QString &mode : {"previewMode", "splitMode"}) {
        workspace->findChild<QPushButton *>(mode)->click();
        waitForEvents(250);
        waitForPreview(*preview, last, 1);
        if (!content->isVisible() || content->geometry() != preview->rect() || preview->focusProxy() != content)
            qFatal("Wrong reading layout or focus");
        if (!preview->grab().save(mode + ".png")) qFatal("Cannot capture preview");
        content->setFocus();
        waitForEvents(50);
        QApplication::clipboard()->clear();
        if (reader) {
            if (!reader->isReadOnly() || !reader->toPlainText().contains("结束段落")) qFatal("Missing native content");
            auto cursor = reader->document()->find("中文与 English");
            reader->setTextCursor(cursor);
            reader->copy();
        } else {
            evaluate(*web, R"JS((() => {
                const p = document.querySelector('#content article p');
                getSelection().setBaseAndExtent(p.firstChild, 0, p.querySelector('strong').firstChild, 7);
                return true;
            })())JS");
            web->page()->triggerAction(QWebEnginePage::Copy);
            for (int i = 0; i < 100 && QApplication::clipboard()->text().isEmpty(); ++i) waitForEvents(10);
        }
        if (QApplication::clipboard()->text() != "中文与 English") qFatal("Wrong selection: %s", qPrintable(QApplication::clipboard()->text()));
        if (reader) reader->moveCursor(QTextCursor::Start);
        else evaluate(*web, "getSelection().removeAllRanges(); true");
        printf("%s %s %dx%d revision %d copy OK\n", qPrintable(backend), qPrintable(mode), preview->width(), preview->height(), last);
    }
    workspace->findChild<QPushButton *>("editMode")->click();
    waitForEvents(50);
    if (preview->isVisible() || workspace->findChild<QTextEdit *>("editor")->toPlainText() != source) qFatal("Source changed");
    auto *tabs = workspace->findChild<QTabBar *>("noteTabs");
    tabs->tabCloseRequested(tabs->currentIndex());
    waitForPreview(*preview, last, 2);
    if (reader && !reader->document()->isEmpty()) qFatal("Stale native content");
    if (web) checkEmptyWebPreview(*preview);
    return 0;
}

int captureSnapshots(const QString &name) {
    qApp->setProperty("nativeReading", false);
    QSettings().setValue("Appearance/mode", "light");
    QApplication::setCursorFlashTime(0);
    const auto source = readFixture("source.md");
    int last = -1;
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    auto *workspace = window.findChild<EditorWorkspace *>();
    workspace->openExternalFile(QDir::current().absoluteFilePath("source.md"));
    auto *view = workspace->findChild<MarkdownPreview *>();
    QObject::connect(view, &MarkdownPreview::rendered, &window, [&](int revision) {
        last = revision;
    });
    waitForPreview(*view, last, 0);
    auto &web = webView(*view);
    captureWeb(web, "reading");
    const auto readingSize = view->size();
    saveFixture("reading.html", evaluate(web, "document.querySelector('#content').innerHTML").toString());
    auto *editor = workspace->findChild<QTextEdit *>("editor");
    auto *inplace = workspace->findChild<InplacePreview *>();
    for (const QString &mode : {"edit", "livePreview"}) {
        workspace->findChild<QPushButton *>(mode + "Mode")->click();
        waitForEvents(600);
        for (int i = 0; i < 500 && inplace->isBusy(); ++i) waitForEvents(20);
        if (inplace->isBusy() || !editor->isVisible() || editor->toPlainText() != source)
            qFatal("Incorrect %s content", qPrintable(mode));
        captureEditor(editor, mode);
    }
    const auto editorSize = editor->size();
    workspace->findChild<QPushButton *>("previewMode")->click();
    waitForPreview(*view, last, 1);
    if (name == "outline") {
        evaluate(web, "document.querySelector('#content input').click(); true");
        auto checked = source;
        checked.replace("[ ]", "[x]");
        if (editor->toPlainText() != checked) qFatal("Task changed wrong source line");
        editor->undo();
        if (editor->toPlainText() != source) qFatal("Task undo failed");
    } else if (name == "cards") {
        if (!evaluate(web, "document.querySelector('#content img').click(); !!document.querySelector('dialog.image-viewer[open] img')").toBool())
            qFatal("Image viewer did not open");
        evaluate(web, "document.querySelector('dialog.image-viewer').close(); true");
    } else if (name == "long") {
        view->scrollToLine(280);
        waitForEvents(150);
        if (evaluate(web, "scrollY").toInt() <= 0) qFatal("Long article did not scroll");
    } else if (name == "diagrams") {
        if (!evaluate(web, "!!document.querySelector('#content .diagram svg') && !!document.querySelector('#content pre code.language-cpp')").toBool())
            qFatal("Missing rendered diagram or code");
    } else if (name == "error" && !evaluate(web, "!!document.querySelector('p.render-error')").toBool()) {
        qFatal("Missing preview error");
    }
    window.hide();
    Notebook book;
    book.id = name;
    book.type = "ebook";
    book.name = "export";
    book.path = QDir::currentPath();
    book.config["autoNumberChapters"] = true;
    book.notes.append(Note{"main", {}, "正文", source, false, {}, "source.md"});
    if (name == "book") book.notes.append(Note{"child", "main", "子章", readFixture("child.md"), false, {}, "child.md"});
    QString error;
    const auto html = EbookExporter::exportBook(book, {}, EbookExporter::Format::Html, book.path, &error);
    if (name == "error") {
        if (!html.isEmpty() || !error.contains("Mermaid")) qFatal("Expected strict Mermaid error");
        saveFixture("export-error.txt", error);
    } else {
        if (html.isEmpty()) qFatal("Export failed: %s", qPrintable(error));
        QWebEngineView exported;
        exported.resize(900, 760);
        exported.show();
        QEventLoop loop;
        bool loaded = false;
        QObject::connect(&exported, &QWebEngineView::loadFinished, &loop, [&](bool ok) {
            loaded = ok;
            loop.quit();
        });
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        exported.load(QUrl::fromLocalFile(html));
        loop.exec();
        if (!loaded) qFatal("Cannot open exported HTML");
        captureWeb(exported, "export");
        if (name == "book" && !evaluate(exported, R"JS(
            document.querySelector('a[href="#chapter-2-target"]').click();
            location.hash === '#chapter-2-target' && !!document.querySelector(':target')
        )JS").toBool()) qFatal("Broken chapter link");
    }
    printf("%s blocks %d reading %dx%d editor %dx%d export %s\n", qPrintable(name), editor->document()->blockCount(),
           readingSize.width(), readingSize.height(), editorSize.width(), editorSize.height(), html.isEmpty() ? "strict-error" : "html");
    return 0;
}


int previewTabs(const QString &kind, int count, const QElapsedTimer &startup) {
    PageCounts pages;
    QCoreApplication::instance()->installEventFilter(&pages);
    int last = -1;
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    auto *workspace = window.findChild<EditorWorkspace *>();
    auto *tabs = workspace->findChild<QTabBar *>("noteTabs");
    auto *preview = workspace->findChild<QPushButton *>("previewMode");
    auto *edit = workspace->findChild<QPushButton *>("editMode");
    QCoreApplication::processEvents();
    if (tabs->count() || workspace->activeEditor()) qFatal("Expected empty window");
    printf("pid %lld kind %s tabs %d\n", QCoreApplication::applicationPid(), qPrintable(kind), count);
    QString body = "Plain paragraph.\n";
    QString selector = "p";
    if (kind == "cpp") {
        body = "```cpp\nint value = 42;\n```\n";
        selector = "pre code.language-cpp";
    } else if (kind == "math") {
        body = "$$\nx^2 + y^2 = z^2\n$$\n";
        selector = ".katex";
    }
    QStringList ids;
    QStringList sources;
    int stale = 0;
    for (int i = 0; i < count; ++i) {
        QFile file(QString("tab-%1.md").arg(i));
        const auto source = QString("# Tab %1\n\n").arg(i) + body;
        const auto bytes = source.toUtf8();
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(bytes) != bytes.size())
            qFatal("Cannot create tab %d", i);
        file.close();
        const auto path = QFileInfo(file).canonicalFilePath();
        ids << QUrl::fromLocalFile(path).toString();
        sources << source;
        workspace->openExternalFile(path);
        if (workspace->currentNoteId() != ids.last() || !preview->isChecked()) qFatal("Tab %d did not open in reading mode", i);
        auto *editor = workspace->activeEditor();
        QObject::connect(editor->getPreviewMgr(), &vte::PreviewMgr::previewDataUpdated, editor,
                         [&, editor](vte::PreviewData::Source source, const QVector<QTextBlock> &blocks) {
            if (source == vte::PreviewData::MathBlock && !blocks.isEmpty()
                && (workspace->activeEditor() != editor || !edit->isChecked())) ++stale;
        });
    }
    if (workspace->openDocuments() != ids) qFatal("Wrong open tabs");
    auto *view = workspace->findChild<MarkdownPreview *>();
    qint64 readyMs = startup.elapsed();
    if (count) {
        if (view) last = view->renderedRevision();
        QObject::connect(view, &MarkdownPreview::rendered, &window, [&](int revision) {
            last = revision;
            readyMs = startup.elapsed();
        });
    }
    auto sample = [&](const char *phase) {
        const auto elapsed = startup.elapsed();
        const auto pid = QCoreApplication::applicationPid();
        const auto main = pssKiB(pid);
        auto total = main;
        QSet<qint64> children;
        descendants(pid, children);
        int web = 0;
        int sampled = 0;
        for (auto id : children) {
            const auto memory = pssKiB(id);
            if (memory < 0) continue;
            total += memory;
            ++sampled;
            if (QFileInfo(QString("/proc/%1/exe").arg(id)).symLinkTarget().endsWith("/QtWebEngineProcess")) ++web;
        }
        const auto live = workspace->findChildren<QWebEnginePage *>();
        if (QSet<QWebEnginePage *>(live.begin(), live.end()) != pages.live) qFatal("Page accounting mismatch");
        const int pending = pendingTasks(workspace) + (view && last != view->revision());
        printf("%s ms %lld mainKiB %lld treeKiB %lld children %d web %d visible %d reading %d/%d inplace %d/%d pending %d\n",
               phase, elapsed, main, total, sampled, web, view && view->isVisible(), pages.reading,
               pages.readingDestroyed, pages.inplace, pages.inplaceDestroyed, pending);
        fflush(stdout);
    };
    const auto delay = 2000 - startup.elapsed();
    if (delay > 0) waitForEvents(delay);
    sample("startup");
    if (view) waitForPreview(*view, last, 0);
    const auto idleDelay = readyMs + 5000 - startup.elapsed();
    if (idleDelay > 0) waitForEvents(idleDelay);
    if (view && (last != view->revision() || startup.elapsed() - readyMs < 5000)) qFatal("Preview changed during idle");
    printf("readyMs %lld\n", readyMs);
    sample("idle");
    if (pages.inplace) qFatal("Reading %d %s tabs created %d hidden pages, expected 0", count, qPrintable(kind), pages.inplace);
    if (!count) return 0;
    auto checkEditor = [&](int i) {
        auto *editor = workspace->findChild<QTextEdit *>("editor");
        if (!edit->isChecked() || view->isVisible() || !editor || !editor->isVisible()
            || workspace->currentNoteId() != ids[i] || editor->toPlainText() != sources[i])
            qFatal("Wrong editor for tab %d", i);
    };
    for (int i = count - 1; i >= 0; --i) {
        tabs->setCurrentIndex(i);
        waitForPreview(*view, last, i);
        if (!preview->isChecked() || !view->isVisible() || !view->matchesDocument(sources[i], ids[i]))
            qFatal("Wrong preview for tab %d", i);
        if (auto *reader = view->findChild<ReadingView *>()) {
            const auto heads = reader->headings();
            if (heads.isEmpty() || heads.first().toMap().value("title").toString() != QString("Tab %1").arg(i))
                qFatal("Wrong native reading content for tab %d", i);
        } else {
            auto &web = webView(*view);
            if (evaluate(web, "document.querySelector('#content h1').textContent") != QString("Tab %1").arg(i)
                || !evaluate(web, QString("!!document.querySelector('#content %1')").arg(selector)).toBool())
                qFatal("Wrong WebEngine content for tab %d", i);
        }
        QElapsedTimer editTime;
        editTime.start();
        edit->click();
        QCoreApplication::processEvents();
        if (i == count - 1) printf("firstEditMs %.3f\n", editTime.nsecsElapsed() / 1e6);
        checkEditor(i);
    }
    tabs->setCurrentIndex(count - 1);
    checkEditor(count - 1);
    for (int cycle = 0; cycle < 40; ++cycle) {
        const int i = cycle % count;
        tabs->setCurrentIndex(i);
        checkEditor(i);
        preview->click();
        waitForPreview(*view, last, cycle);
        if (!view->matchesDocument(sources[i], ids[i])) qFatal("Wrong tab in cycle %d", cycle);
        edit->click();
        checkEditor(i);
    }
    waitForEvents(500);
    sample("switched");
    if (pages.inplace - pages.inplaceDestroyed > 1) qFatal("Retained pages for background editors");
    const auto begin = startup.elapsed();
    for (int i = 0; i < 250 && pendingTasks(workspace); ++i) waitForEvents(20);
    if (pendingTasks(workspace)) qFatal("Incomplete editor work after switching");
    printf("drainMs %lld\n", startup.elapsed() - begin);
    // No keystroke should be required to finish the active editor's work.
    auto *document = workspace->activeEditor()->document();
    if (kind == "cpp" && document->findBlockByNumber(3).layout()->formats().size() < 3)
        qFatal("Missing source highlighting after switching");
    if (kind == "math") {
        const auto data = vte::BlockPreviewData::get(document->findBlockByNumber(4));
        if (!data || data->getPreviewData().isEmpty() || data->getPreviewData().first()->source() != vte::PreviewData::MathBlock)
            qFatal("Missing formula after switching");
    }
    for (int i = count - 1; i >= 0; --i) {
        tabs->tabCloseRequested(i);
        if (tabs->count() != i) qFatal("Failed to close tab %d", i);
    }
    waitForPreview(*view, last, count);
    if (workspace->activeEditor() || !view->matchesDocument({}, {})) qFatal("Stale document after closing tabs");
    checkEmptyWebPreview(*view);
    waitForEvents(500);
    sample("closed");
    printf("staleCards %d\n", stale);
    if (stale) qFatal("Published formula for inactive editor");
    if (pages.inplace != pages.inplaceDestroyed || pendingTasks(workspace)) qFatal("Unreleased editor resources");
    printf("read %d edit %d restored %d closed %d\n", count, count, count - 1, count);
    return 0;
}

int previewCycles() {
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    auto *workspace = window.findChild<EditorWorkspace *>();
    auto *tabs = workspace->findChild<QTabBar *>("noteTabs");
    MarkdownPreview *view = nullptr;
    int last = -1;
    int stale = 0;
    for (int cycle = 1; cycle <= 40; ++cycle) {
        QFile file("cycle.md");
        if (!file.open(QIODevice::WriteOnly)) qFatal("Cannot create cycle fixture");
        file.write("# Cycle " + QByteArray::number(cycle) + "\n\n" + QByteArray("## Heading\n\nTest **word**\n\n").repeated(100));
        file.close();
        workspace->openExternalFile(QFileInfo(file).absoluteFilePath());
        auto mode = [&](const char *name) {
            workspace->findChild<QPushButton *>(name)->click();
            waitForEvents(20);
        };
        mode("editMode");
        workspace->findChild<QPushButton *>("splitMode")->click();
        if (!view) {
            view = workspace->findChild<MarkdownPreview *>();
            last = view->renderedRevision();
            QObject::connect(view, &MarkdownPreview::rendered, &window, [&](int revision) {
                if (revision != view->revision()) ++stale;
                else last = revision;
            });
        }
        if (cycle % 5) waitForPreview(*view, last, cycle);
        mode("previewMode");
        if (cycle == 1) {
            checkPreviewMenu(*view);
            checkPreviewFind(*view);
        }
        workspace->setFullScreenPreview(true);
        waitForEvents(20);
        workspace->setFullScreenPreview(false);
        if (cycle % 5) {
            if (auto *reader = view->findChild<ReadingView *>()) {
                const auto heads = reader->headings();
                if (heads.isEmpty() || heads.first().toMap().value("title").toString() != QString("Cycle %1").arg(cycle))
                    qFatal("Wrong native preview content");
            } else if (evaluate(webView(*view), "document.querySelector('#content h1').textContent") != QString("Cycle %1").arg(cycle)) {
                qFatal("Wrong preview content");
            }
        }
        tabs->tabCloseRequested(tabs->currentIndex());
        waitForPreview(*view, last, cycle);
        if (cycle == 1 && !window.findChild<QTreeWidget *>("findResults")->topLevelItem(0)->isDisabled())
            qFatal("Stale results after closing preview");
        if (tabs->count() || !view->matchesDocument({}, {})) qFatal("Stale document after closing");
        checkEmptyWebPreview(*view);
        if (cycle % 10 == 0) {
            view->findChild<PreviewBridge *>()->rendered(last - 1);
            waitForEvents(500);
            const auto pid = QCoreApplication::applicationPid();
            QSet<qint64> children;
            descendants(pid, children);
            const auto pending = pendingTasks(workspace);
            auto *web = view->findChild<QWebEngineView *>();
            printf("cycle %d main %d KiB renderer %d KiB processes %d pending %d stale %d\n", cycle, rssKiB(pid),
                   web ? rssKiB(web->page()->renderProcessPid()) : 0, static_cast<int>(children.size()), pending, stale);
            if (stale) qFatal("Obsolete preview callback");
            if (pending || last != view->revision()) qFatal("Unfinished preview tasks");
        }
    }
    return 0;
}
