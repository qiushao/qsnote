#include "ui/MainWindow.h"
#include "ui/EditorWorkspace.h"
#include "ui/FindReplaceDialog.h"
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QShortcut>
#include <QTabBar>
#include <QTextEdit>
#include <QTreeWidget>
#include "ui/MarkdownPreview.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QTimer>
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

static QVariant evaluate(MarkdownPreview &view, const QString &code) {
    QEventLoop loop;
    QVariant result;
    view.page()->runJavaScript(code, [&](const QVariant &v) {
        result = v;
        loop.quit();
    });
    loop.exec();
    if (!result.isValid()) qFatal("Preview script failed");
    return result;
}

static double render(MarkdownPreview &view, const QString &text, const QString &id) {
    QEventLoop loop;
    int completed = -1;
    QObject::connect(view.findChild<PreviewBridge *>(), &PreviewBridge::renderedReceived, &loop, [&](int revision) {
        completed = revision;
        loop.quit();
    });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    QElapsedTimer timer;
    timer.start();
    view.setMarkdown(text, id, QDir::currentPath());
    loop.exec();
    if (completed != view.revision()) qFatal("Unexpected preview revision %d", completed);
    return timer.nsecsElapsed() / 1e6;
}

static QList<int> scrollPairs(MarkdownPreview &view) {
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
        evaluate(view, "requestAnimationFrame(() => requestAnimationFrame(() => window.dispatchEvent(new Event('scroll')))); true");
        QTimer::singleShot(2000, &loop, &QEventLoop::quit);
        loop.exec();
        if (line < 0 || qAbs(line - 137 * i) > 2) qFatal("Reverse scroll mismatch %d at %d", line, i);
        pairs << evaluate(view, "scrollY").toInt() << line;
    }
    printf("40 scroll pairs including debounce %lld ms\n", static_cast<long long>(timer.elapsed()));
    return pairs;
}

static void checkArticle(MarkdownPreview &view, const QString &section) {
    auto text = QString("# Start\n\n[[toc]]\n\n[link][ref] and [^one]\n\n- [ ] task\n\n"
                        "## Next\n\nEdit me\n\n[ref]: #start\n\n[^one]: Note\n\n");
    render(view, text, "check");
    evaluate(view, R"JS(
        window.stable = document.querySelector('#content h1');
        getSelection().selectAllChildren(stable);
        true
    )JS");
    text.replace("Edit me", "Updated");
    render(view, text, "check");
    if (!evaluate(view, "stable.isConnected && getSelection().toString() === 'Start'").toBool())
        qFatal("Lost stable selection");
    int taskLine = -1;
    const auto connection = QObject::connect(&view, &MarkdownPreview::taskToggled, [&](int line, bool checked) {
        if (checked) taskLine = line;
    });
    evaluate(view, "document.querySelector('#content input').click(); true");
    QObject::disconnect(connection);
    if (taskLine != 6) qFatal("Task toggle at %d", taskLine);
    text.replace("[ ]", "[x]").replace("[ref]: #start", "[ref]: #next").replace("## Next", "## Next title");
    render(view, text, "check");
    if (!evaluate(view, "document.querySelector('#content input').checked && !!document.getElementById('next-title')").toBool())
        qFatal("Task or anchor mismatch");
    const auto html = evaluate(view, "document.getElementById('content').innerHTML");
    const auto headings = evaluate(view, "JSON.stringify(qsnotePreview.headings())");
    render(view, text, "full");
    if (html != evaluate(view, "document.getElementById('content').innerHTML") ||
        headings != evaluate(view, "JSON.stringify(qsnotePreview.headings())"))
        qFatal("Partial and full preview differ");
    view.setHeadingFoldingEnabled(true);
    evaluate(view, "document.querySelector('.vx-heading-fold-toggle').click(); true");
    text.replace("Updated", "Folded");
    render(view, text, "full");
    if (!evaluate(view, "document.querySelector('.vx-heading-fold-toggle').ariaExpanded === 'false'").toBool())
        qFatal("Lost folded section");
    view.scrollToAnchor("next-title");
    if (!evaluate(view, "document.querySelector('.vx-heading-fold-toggle').ariaExpanded === 'true'").toBool())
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
    MarkdownPreview view;
    view.resize(1200, 760);
    view.show();
    printf("page startup %.2f ms\n", render(view, "", "blank"));
    QImage image(512, 512, QImage::Format_RGB32);
    image.fill(Qt::blue);
    if (!image.save("sample.png")) qFatal("Cannot create preview fixture");
    evaluate(view, R"JS((() => {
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
        evaluate(view, "window.stats = {bytes: 0, imageMs: 0, draws: 0}");
        const auto start = std::chrono::system_clock::now().time_since_epoch();
        const double total = render(view, text, "note");
        auto stats = evaluate(view, R"JS((() => {
            if (!document.querySelector('#content .diagram svg') ||
                !document.querySelector('#content img[src^="data:image/png"]')) return null;
            return stats;
        })())JS").toMap();
        if (!stats.contains("received") || !stats.contains("graphsMs")) qFatal("Incomplete preview metrics");
        if (stats["draws"].toInt() != (QString(phase) == "first" ? 1 : 0)) qFatal("Unexpected Mermaid render count");
        stats["deliveryMs"] = stats.take("received").toDouble() - std::chrono::duration<double, std::milli>(start).count();
        stats["totalMs"] = total;
        stats["mainKiB"] = rssKiB(QCoreApplication::applicationPid());
        stats["rendererKiB"] = rssKiB(view.page()->renderProcessPid());
        printf("%s %s\n", phase, QJsonDocument::fromVariant(stats).toJson(QJsonDocument::Compact).constData());
        text.insert(section.size() * 750 + 14, 'x');
    }
    const auto original = evaluate(view, "document.querySelector('#content img').src");
    image = image.scaled(128, 128);
    image.fill(Qt::red);
    if (!image.save("sample.png")) qFatal("Cannot replace preview fixture");
    text = text.mid(section.size() * 1499);
    render(view, text, "note");
    if (original == evaluate(view, "document.querySelector('#content img').src") || evaluate(view, "stats.draws").toInt())
        qFatal("Image or diagram cache invalidation failed");
    view.resize(900, 760);
    render(view, text + "resized", "note");
    if (evaluate(view, "stats.draws").toInt() != 1) qFatal("Stale diagram width");
    evaluate(view, R"JS(qsnotePreview.setReaderStyle({theme: 'dark', fontSize: 18, lineHeight: 1.6}); true)JS");
    render(view, text + "theme", "note");
    if (evaluate(view, "stats.draws").toInt() != 2) qFatal("Stale diagram theme");
    if (!QFile::remove("sample.png")) qFatal("Cannot remove preview fixture");
    render(view, text, "other");
    if (evaluate(view, "stats.draws").toInt() != 3 || evaluate(view, "document.querySelector('#content img').hasAttribute('src')").toBool())
        qFatal("Reused resources across documents");
    checkArticle(view, section);
    return 0;
}

static int descendants(qint64 pid) {
    const QDir threads(QString("/proc/%1/task").arg(pid));
    int count = 0;
    for (const auto &tid : threads.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile file(threads.filePath(tid + "/children"));
        if (!file.open(QIODevice::ReadOnly)) continue;
        for (const auto &child : file.readAll().simplified().split(' ')) {
            if (!child.isEmpty()) count += 1 + descendants(child.toLongLong());
        }
    }
    return count;
}

static void waitForEvents(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static void checkPreviewFind(MarkdownPreview &view) {
    view.setHeadingFoldingEnabled(true);
    evaluate(view, "qsnotePreview.expandAll(false); true");
    for (auto *shortcut : view.window()->findChildren<QShortcut *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (shortcut->key() == QKeySequence::Replace) shortcut->activated();
    }
    evaluate(view, "true");
    auto *dialog = view.findChild<FindReplaceDialog *>();
    if (!dialog || !dialog->isVisible() || !view.isVisible()) qFatal("Missing preview search");
    auto *tabs = dialog->findChild<QTabBar *>();
    if (tabs->count() != 2 || tabs->currentIndex() != 0 || tabs->isTabEnabled(1)) qFatal("Preview allows replacement");
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto action = [dialog](int index) { dialog->findChild<QPushButton *>(QString("findAction%1").arg(index))->click(); };
    dialog->findChild<QComboBox *>("searchMode")->setCurrentIndex(2);
    query->setEditText("Te.t word");
    action(1);
    if (evaluate(view, "getSelection().toString()") != "Test word") qFatal("Failed to select formatted preview text");
    dialog->close();
    view.showFind();
    evaluate(view, "true");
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
    if (!evaluate(view, "getSelection().anchorNode.parentElement === document.querySelectorAll('#content p')[99]").toBool())
        qFatal("Preview result navigation failed");
    view.setHeadingFoldingEnabled(false);
}

static void waitForPreview(MarkdownPreview &view, const int &last, int step) {
    for (int i = 0; last != view.revision() && i < 250; ++i) waitForEvents(20);
    if (last != view.revision()) qFatal("Pending preview at step %d", step);
}

int previewTabs(const QString &kind, int count) {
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
    if (!count) return 0;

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
    }
    if (workspace->openDocuments() != ids) qFatal("Wrong open tabs");
    auto *view = workspace->findChild<MarkdownPreview *>();
    QObject::connect(view->findChild<PreviewBridge *>(), &PreviewBridge::renderedReceived, &window, [&](int revision) {
        last = revision;
    });
    auto checkEditor = [&](int i) {
        auto *editor = workspace->findChild<QTextEdit *>("editor");
        if (!edit->isChecked() || view->isVisible() || !editor || !editor->isVisible()
            || workspace->currentNoteId() != ids[i] || editor->toPlainText() != sources[i])
            qFatal("Wrong editor for tab %d", i);
    };
    for (int i = count - 1; i >= 0; --i) {
        tabs->setCurrentIndex(i);
        waitForPreview(*view, last, i);
        if (!preview->isChecked() || !view->isVisible() || !view->matchesDocument(sources[i], ids[i])
            || evaluate(*view, "document.querySelector('#content h1').textContent") != QString("Tab %1").arg(i)
            || !evaluate(*view, QString("!!document.querySelector('#content %1')").arg(selector)).toBool())
            qFatal("Wrong preview for tab %d", i);
        edit->click();
        QCoreApplication::processEvents();
        checkEditor(i);
    }
    tabs->setCurrentIndex(count - 1);
    checkEditor(count - 1);
    for (int i = count - 1; i >= 0; --i) {
        tabs->tabCloseRequested(i);
        if (tabs->count() != i) qFatal("Failed to close tab %d", i);
    }
    waitForPreview(*view, last, count);
    if (workspace->activeEditor() || !view->matchesDocument({}, {}) || evaluate(*view, "document.querySelectorAll('#content h1').length").toInt())
        qFatal("Stale document after closing tabs");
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
            QObject::connect(view->findChild<PreviewBridge *>(), &PreviewBridge::renderedReceived, &window, [&](int revision) {
                if (revision != view->revision()) ++stale;
                else last = revision;
            });
        }
        if (cycle % 5) waitForPreview(*view, last, cycle);
        mode("previewMode");
        if (cycle == 1) checkPreviewFind(*view);
        workspace->setFullScreenPreview(true);
        waitForEvents(20);
        workspace->setFullScreenPreview(false);
        if (cycle % 5 && evaluate(*view, "document.querySelector('#content h1').textContent") != QString("Cycle %1").arg(cycle))
            qFatal("Wrong preview content");
        tabs->tabCloseRequested(tabs->currentIndex());
        waitForPreview(*view, last, cycle);
        if (cycle == 1 && !window.findChild<QTreeWidget *>("findResults")->topLevelItem(0)->isDisabled())
            qFatal("Stale results after closing preview");
        if (tabs->count() || !view->matchesDocument({}, {}) || evaluate(*view, "document.querySelectorAll('#content h1').length").toInt())
            qFatal("Stale document after closing");
        if (cycle % 10 == 0) {
            view->findChild<PreviewBridge *>()->rendered(last - 1);
            waitForEvents(500);
            const auto pid = QCoreApplication::applicationPid();
            const auto processes = view->findChildren<QProcess *>();
            const auto timers = workspace->findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
            const auto pending = std::count_if(processes.begin(), processes.end(), [](QProcess *p) { return p->state() != QProcess::NotRunning; })
                + std::count_if(timers.begin(), timers.end(), [](QTimer *t) { return t->isActive() && t->isSingleShot(); });
            printf("cycle %d main %d KiB renderer %d KiB processes %d pending %d stale %d\n", cycle, rssKiB(pid),
                   rssKiB(view->page()->renderProcessPid()), descendants(pid), static_cast<int>(pending), stale);
            if (stale) qFatal("Obsolete preview callback");
            if (pending || last != view->revision()) qFatal("Unfinished preview tasks");
        }
    }
    return 0;
}
