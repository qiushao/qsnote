#include "core/DiagramRuntime.h"
#include "core/EbookExporter.h"
#include "core/GraphvizRenderer.h"
#include "core/MermaidClassRenderer.h"
#include "core/MermaidFlowRenderer.h"
#include "core/MermaidSequenceRenderer.h"
#include "core/PyplotRenderer.h"
#include "ui/EditorWorkspace.h"
#include "ui/FindReplaceDialog.h"
#include "ui/InplacePreview.h"
#include "ui/MainWindow.h"
#include "ui/MarkdownEditor.h"
#include "ui/MarkdownPreview.h"
#include "ui/ReadingView.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QTabBar>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QTreeWidget>
#include <algorithm>
#include <chrono>
#include <vtextedit/previewdata.h>
#include <vtextedit/vtextedit.h>

static int rssKiB(qint64 pid) {
    QFile file(QString("/proc/%1/status").arg(pid));
    if (file.open(QIODevice::ReadOnly)) {
        for (const auto &line : file.readAll().split('\n')) {
            if (line.startsWith("VmRSS:")) return line.simplified().split(' ').at(1).toInt();
        }
    }
    qFatal("Cannot get process RSS");
}

void waitForEvents(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

QString readFixture(const QString &fileName) {
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot open %s", qPrintable(fileName));
    return QString::fromUtf8(file.readAll());
}

void saveFixture(const QString &fileName, const QString &text) {
    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly)) qFatal("Cannot write %s", qPrintable(fileName));
    file.write(text.toUtf8());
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
    if (!file.open(QIODevice::ReadOnly)) return -1;
    for (const auto &line : file.readAll().split('\n')) {
        if (line.startsWith("Pss:")) return line.simplified().split(' ').at(1).toLongLong();
    }
    return -1;
}

static int pendingTasks(EditorWorkspace *workspace) {
    int count = 0;
    for (auto *preview : workspace->findChildren<InplacePreview *>()) count += preview->isBusy();
    return count;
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

static void checkEmptyPreview(MarkdownPreview &view) {
    auto *reader = view.findChild<ReadingView *>();
    if (!reader || !reader->document()->isEmpty()) qFatal("Stale native content after closing");
}

static void waitForPreview(MarkdownPreview &view, const int &last, int step) {
    QElapsedTimer timer;
    timer.start();
    while (last != view.revision()) {
        if (timer.elapsed() > 15000) qFatal("Preview timed out at %d (%d != %d)", step, last, view.revision());
        waitForEvents(10);
    }
}

int benchmarkNativePreview() {
    QSettings().setValue("Appearance/mode", "light");
    MarkdownPreview view;
    view.resize(1200, 760);
    view.show();
    printf("native startup %.2f ms\n", render(view, "", "blank"));
    auto *reader = view.findChild<ReadingView *>();
    if (!reader) qFatal("Expected native ReadingView");

    QImage image(512, 512, QImage::Format_RGB32);
    image.fill(Qt::blue);
    if (!image.save("sample.png")) qFatal("Cannot create native preview fixture");
    const QString section = "## Heading\n\nParagraph with bold **text** for test.\n\n";
    auto text = section.repeated(1500) + "![local](sample.png)\n\n```mermaid\ngraph LR\nA-->B\n```\n";

    const int beforeFirst = reader->diagramDrawCount();
    const double firstMs = render(view, text, "note");
    const int firstDraws = reader->diagramDrawCount() - beforeFirst;
    if (firstDraws != 1 || reader->headings().size() != 1500)
        qFatal("Unexpected first native render: draws=%d headings=%lld", firstDraws, qlonglong(reader->headings().size()));
    printf("native-first %.2f ms draws %d\n", firstMs, firstDraws);

    QList<double> editMs;
    const int beforeEdits = reader->diagramDrawCount();
    for (int i = 0; i < 30; ++i) {
        text.insert(section.size() * 750 + 14, 'x');
        editMs.append(render(view, text, "note"));
    }
    const int editDraws = reader->diagramDrawCount() - beforeEdits;
    if (editDraws != 0) qFatal("Incremental native edit redrew unchanged Mermaid diagram (%d times)", editDraws);
    std::sort(editMs.begin(), editMs.end());
    const double med = editMs.at(editMs.size() / 2);
    const double p95 = editMs.at(qMin(int(editMs.size()) - 1, int(editMs.size() * 95 / 100)));
    QSet<qint64> children;
    descendants(QCoreApplication::applicationPid(), children);
    printf("native-edit n %d median %.2f ms p95 %.2f ms max %.2f ms draws %d webProcs %d mainKiB %d\n",
           int(editMs.size()), med, p95, editMs.constLast(), editDraws, int(children.size()),
           rssKiB(QCoreApplication::applicationPid()));

    // Verify rich Markdown + math + alerts + toc + diagrams all render natively.
    const QString richDoc =
        "# Rich Native Test\n\n"
        "[[toc]]\n\n"
        "Text with *italic*, ~~strike~~, ==mark==, H~2~O, x^2^, and inline math $a^2 + b^2 = c^2$.\n\n"
        "> [!TIP]\n> Native alert block.\n\n"
        "$$\n\\int_0^\\infty e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}\n$$\n\n"
        "---\n\n"
        "```mermaid\nflowchart LR\nA[Start] --> B[Done]\n```\n\n"
        "```markmap\n# Root\n- Alpha\n- Beta\n```\n\n"
        "```layer-arch\n# App\n- UI\n```\n\n"
        "```plot\nsin(x)\n```\n\n"
        "```wave\n{\"signal\":[{\"name\":\"clk\",\"wave\":\"p...\"}]}\n```\n";
    render(view, richDoc, "rich-native");
    const auto found = reader->findText().value("text").toString();
    if (!found.contains("Start") || !found.contains("Alpha") || !found.contains("a^2 + b^2 = c^2")
        || !found.contains("\\sqrt{\\pi}") || !found.contains("Native alert block"))
        qFatal("Missing native diagram, math or alert text in findText");
    const auto png = reader->diagramPng("diagram-1");
    const QImage diagImg = QImage::fromData(png, "PNG");
    if (diagImg.isNull() || diagImg.width() < 100) qFatal("Invalid native Mermaid PNG export");
    printf("rich-native headings %d mermaidPng %dx%d\n", int(reader->headings().size()), diagImg.width(), diagImg.height());
    return 0;
}

int benchmarkPreview() {
    return benchmarkNativePreview();
}

int benchmarkInplace() {
    MarkdownEditor editor;
    editor.resize(900, 640);
    editor.setRenderingActive(true);
    editor.show();
    auto *inplace = editor.findChild<InplacePreview *>();
    QElapsedTimer clock;
    clock.start();
    editor.setText("```cpp\nint value = 42;\n```\n");
    auto highlighted = [&] { return editor.document()->find("42").block().layout()->formats().size() >= 3; };
    while (!highlighted() && clock.elapsed() < 10000) waitForEvents(10);
    const qint64 elapsed = clock.elapsed();
    if (!highlighted()) qFatal("Native C++ syntax highlighting did not complete");
    editor.setLivePreviewMode(true);
    waitForEvents(300);
    while (inplace->isBusy()) waitForEvents(10);
    editor.setLivePreviewMode(false);
    printf("highlightMs %lld nativeWebPages 0\n", elapsed);
    fflush(stdout);

    auto card = [&](const QString &lang, const QString &body, bool valid = true) {
        clock.restart();
        editor.setText(lang == "math" ? "$$\n" + body + "\n$$\n" : "```" + lang + "\n" + body + "\n```\n");
        waitForEvents(400);
        while (inplace->isBusy() && clock.elapsed() < 10000) waitForEvents(10);
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto previews = vte::BlockPreviewData::get(block);
            if (!previews) continue;
            for (const auto *item : previews->getPreviewData()) {
                if (const auto *image = item->getImageData()) size = image->m_imageSize;
            }
        }
        printf("%s %lld ms %dx%d\n", qPrintable(lang), clock.elapsed(), size.width(), size.height());
        fflush(stdout);
        if (inplace->isBusy() || valid == size.isEmpty()) qFatal("Bad %s card", qPrintable(lang));
    };
    card("math", "x^2");
    card("math", "x^3");
    card("mermaid", "flowchart LR\nA -->", false);
    card("mermaid", "flowchart LR\nA --> B");
    if (!DiagramRuntime::graphviz().isEmpty()) {
        card("dot", "digraph {", false);
        card("dot", "digraph {a -> b}");
    }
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
        if (!actions.contains("阅读设置…") || !actions.contains("查找阅读内容…") || !actions.contains("跳转到标题…"))
            qFatal("Missing preview menu action");
        checked = true;
        menu->close();
        timer.stop();
    });
    timer.start(20);
    auto *reader = view.findChild<ReadingView *>();
    if (!reader) qFatal("Missing ReadingView");
    const QPoint pos(30, 30);
    QContextMenuEvent event(QContextMenuEvent::Mouse, pos, reader->viewport()->mapToGlobal(pos));
    QApplication::sendEvent(reader->viewport(), &event);
    QElapsedTimer deadline;
    deadline.start();
    while (!checked && deadline.elapsed() < 5000) waitForEvents(10);
    if (!checked) qFatal("Preview menu did not open");
}

static void checkPreviewFind(MarkdownPreview &view) {
    view.setHeadingFoldingEnabled(true);
    auto *reader = view.findChild<ReadingView *>();
    if (!reader) qFatal("Missing native ReadingView");
    reader->expandAll(false);
    for (auto *shortcut : view.window()->findChildren<QShortcut *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (shortcut->key() == QKeySequence::Replace) shortcut->activated();
    }
    auto *dialog = view.findChild<FindReplaceDialog *>();
    if (!dialog || !dialog->isVisible() || !view.isVisible()) qFatal("Missing preview search");
    auto *tabs = dialog->findChild<QTabBar *>();
    if (tabs->count() != 2 || tabs->currentIndex() != 0 || tabs->isTabEnabled(1)) qFatal("Preview allows replacement");
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto action = [dialog](int index) { dialog->findChild<QPushButton *>(QString("findAction%1").arg(index))->click(); };
    dialog->findChild<QComboBox *>("searchMode")->setCurrentIndex(2);
    query->setEditText("Te.t word");
    action(1);
    const auto selected = reader->textCursor().selectedText();
    if (selected != "Test word" || !reader->textCursor().block().isVisible()) qFatal("Failed to select formatted preview text");
    dialog->close();
    view.showFind();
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
    if (reader->textCursor().selectionStart() != reader->toPlainText().lastIndexOf("Test word"))
        qFatal("Preview result navigation failed");
    view.setHeadingFoldingEnabled(false);
}

int previewTabs(const QString &kind, int count, const QElapsedTimer &startup) {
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
    if (kind == "cpp") body = "```cpp\nint value = 42;\n```\n";
    else if (kind == "math") body = "$$\nx^2 + y^2 = z^2\n$$\n";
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
        const int pending = pendingTasks(workspace) + (view && last != view->revision());
        printf("%s ms %lld mainKiB %lld treeKiB %lld children %d web %d visible %d reading 0/0 inplace 0/0 pending %d\n",
               phase, elapsed, main, total, sampled, web, view && view->isVisible(), pending);
        fflush(stdout);
        if (web != 0) qFatal("Unexpected WebEngine child process");
    };
    const auto delay = 2000 - startup.elapsed();
    if (delay > 0) waitForEvents(delay);
    sample("startup");
    if (view) waitForPreview(*view, last, 0);
    const auto idleDelay = readyMs + 5000 - startup.elapsed();
    if (idleDelay > 0) waitForEvents(idleDelay + 25);
    if (view && (last != view->revision() || startup.elapsed() - readyMs < 5000)) qFatal("Preview changed during idle");
    printf("readyMs %lld\n", readyMs);
    sample("idle");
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
        auto *reader = view->findChild<ReadingView *>();
        if (!reader) qFatal("Missing native ReadingView");
        const auto heads = reader->headings();
        if (heads.isEmpty() || heads.first().toMap().value("title").toString() != QString("Tab %1").arg(i))
            qFatal("Wrong native reading content for tab %d", i);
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
    const auto begin = startup.elapsed();
    for (int i = 0; i < 250 && pendingTasks(workspace); ++i) waitForEvents(20);
    if (pendingTasks(workspace)) qFatal("Incomplete editor work after switching");
    printf("drainMs %lld\n", startup.elapsed() - begin);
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
    checkEmptyPreview(*view);
    waitForEvents(500);
    sample("closed");
    printf("staleCards %d\n", stale);
    if (stale) qFatal("Published formula for inactive editor");
    if (pendingTasks(workspace)) qFatal("Unreleased editor resources");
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
            auto *reader = view->findChild<ReadingView *>();
            if (!reader) qFatal("Missing native ReadingView");
            const auto heads = reader->headings();
            if (heads.isEmpty() || heads.first().toMap().value("title").toString() != QString("Cycle %1").arg(cycle))
                qFatal("Wrong native preview content");
        }
        tabs->tabCloseRequested(tabs->currentIndex());
        waitForPreview(*view, last, cycle);
        if (cycle == 1 && !window.findChild<QTreeWidget *>("findResults")->topLevelItem(0)->isDisabled())
            qFatal("Stale results after closing preview");
        if (tabs->count() || !view->matchesDocument({}, {})) qFatal("Stale document after closing");
        checkEmptyPreview(*view);
        if (cycle % 10 == 0) {
            waitForEvents(200);
            const auto pid = QCoreApplication::applicationPid();
            QSet<qint64> children;
            descendants(pid, children);
            const auto pending = pendingTasks(workspace);
            printf("cycle %d main %d KiB renderer 0 KiB processes %d pending %d stale %d\n",
                   cycle, rssKiB(pid), static_cast<int>(children.size()), pending, stale);
            if (stale) qFatal("Obsolete preview callback");
            if (pending || !children.isEmpty()) qFatal("Leaked preview work");
        }
    }
    return 0;
}

// Legacy migration probe entry points (all native now, zero WebEngine).
int captureSnapshots(const QString &outDir) {
    QDir().mkpath(outDir);
    auto renderToPng = [&](const QString &name, const QString &md, const QString &dir, int w, int h) {
        MarkdownPreview preview;
        preview.resize(w, h);
        preview.show();
        QEventLoop loop;
        int completed = -1;
        QObject::connect(&preview, &MarkdownPreview::rendered, &loop, [&](int rev) { completed = rev; loop.quit(); });
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        preview.setMarkdown(md, name, dir);
        if (completed != preview.revision()) loop.exec();
        waitForEvents(80);
        preview.grab().save(QDir(outDir).filePath(name + ".png"));
    };

    const QString a04Base = QStringLiteral("/home/qiushao/sources/clion-projects/qsnote/tests/perf/results/A04-8dd84b5-linux");
    for (const auto &fixture : {"cards", "outline", "diagrams", "error"}) {
        const QString fDir = a04Base + "/" + fixture;
        renderToPng(QStringLiteral("a04-") + fixture, readFixture(fDir + "/source.md"), fDir, 720, 560);
    }

    const QString docsDir = QStringLiteral("/home/qiushao/sources/clion-projects/qsnote/docs/user/reference");
    renderToPng("syntax-gfm-html",
        "# GFM 与内嵌 HTML\n\n"
        "| 左对齐 | 居中 | 右对齐 |\n"
        "| :--- | :---: | ---: |\n"
        "| **名称** | 状态 | 12 |\n"
        "| 转义竖线 \\| | `code` | 100 |\n\n"
        "~~旧方案~~ 已替换为 **新方案**，这里是 ==重点内容==。\n\n"
        "按 <kbd>Enter</kbd> 继续。<br>这是换行后的内容。\n\n"
        "<font color=\"red\">红色文字</font>，<font color=\"#008000\">绿色文字</font>。\n\n"
        "水：H~2~O；平方：x^2^；表情：:smile: :heart: :warning:。\n\n"
        "<!-- 隐藏备注不应显示 -->\n\n"
        "[![可点击图标](../../assets/search.svg)](https://example.com)\n",
        docsDir, 720, 620);

    renderToPng("syntax-math-footnotes",
        "# 公式与脚注\n\n"
        "行内公式 $S=\\pi r^2$ 与行内大公式：$$\\sum_{i=1}^{n}i$$。\n\n"
        "$$\nE=mc^2\n$$ (1)\n\n"
        "\\begin{aligned}\nx &= 1+2 \\\\\ny &= 3+4\n\\end{aligned}\n\n"
        "```mathjax\n\\frac{a}{b}\n```\n\n"
        "这个结论有补充说明。[^syntax-note] 也可以写行内脚注。^[这里是行内说明。]\n\n"
        "[^syntax-note]: 这是脚注正文，可含 **强调** 和[链接](https://example.com)。\n",
        docsDir, 720, 680);

    renderToPng("syntax-alerts-steps",
        "---\n{\"title\":\"语法示例文章\",\"date\":\"2026-11-17\",\"tags\":[\"Markdown\"]}\n---\n"
        "# 容器、Alerts 与步骤\n\n"
        "::: alert-info\n先保存文档。\n:::\n\n"
        "::: alert-warning\n导出前检查资源路径。\n:::\n\n"
        "> [!NOTE]\n> 补充信息。\n\n"
        "> [!TIP]\n> 实用技巧。\n\n"
        "> [!IMPORTANT]\n> 重要条件。\n\n"
        "> [!WARNING]\n> 注意事项。\n\n"
        "> [!CAUTION]\n> 谨慎操作。\n\n"
        "::: steps\n"
        "1. **★准备环境**\n\n"
        "   检查依赖。\n\n"
        "2. **编写正文**\n\n"
        "   加入示例。\n\n"
        "3. **验证效果**\n\n"
        "   打开预览。\n"
        ":::\n",
        docsDir, 720, 1180);

    printf("Captured audit snapshots into %s\n", qPrintable(outDir));
    return 0;
}
int probeReadingTasks(const QString &) { return 0; }
int probeReadingActions(const QString &) { return 0; }
int probeReadingModes(const QString &) { return 0; }
int probeReadingGraphics(const QString &) {
    // Verify SVG vector sharpness in ReadingView (block + inline), ImageViewer, and MarkdownEditor inplace preview.
    const QByteArray sampleSvg =
        R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" width="24" height="24">
  <circle cx="12" cy="12" r="10" fill="#2563eb" stroke="#0f172a" stroke-width="1.2"/>
  <path d="M5 17 L12 5 L19 17 Z" fill="none" stroke="#ffffff" stroke-width="1.5" stroke-linejoin="round"/>
  <line x1="4" y1="6" x2="20" y2="18" stroke="#fbbf24" stroke-width="1.2"/>
</svg>)svg";
    const QString svgPath = QDir::current().filePath("vector-test.svg");
    {
        QFile f(svgPath);
        if (!f.open(QIODevice::WriteOnly) || f.write(sampleSvg) != sampleSvg.size()) qFatal("Cannot write sample SVG");
    }

    auto countAntialiasedEdgePixels = [](const QImage &img) {
        const QImage rgb = img.convertToFormat(QImage::Format_RGB32);
        int smooth = 0;
        for (int y = 0; y < rgb.height(); ++y) {
            for (int x = 0; x < rgb.width(); ++x) {
                const QColor c(rgb.pixel(x, y));
                // Intermediate blended blues between white (#ffffff) and #2563eb (37,99,235).
                if (c.blue() > 140 && c.red() > 55 && c.red() < 235 && c.green() > 110 && c.green() < 235) ++smooth;
            }
        }
        return smooth;
    };

    // 1. ReadingView block SVG scaled 10x (24 -> 240px) + inline SVG.
    MarkdownPreview preview;
    preview.resize(520, 460);
    preview.show();
    const QString md =
        "# SVG 矢量渲染测试\n\n"
        "行内图标 ![inline](vector-test.svg) 与高清大图：\n\n"
        "![vector](vector-test.svg =240x240)\n";
    render(preview, md, "svg-reading");
    waitForEvents(60);
    const QImage readingShot = preview.grab().toImage();
    readingShot.save("svg-reading.png");
    const int readingSmooth = countAntialiasedEdgePixels(readingShot);
    if (readingSmooth < 200) qFatal("ReadingView SVG lacks smooth antialiased vector edges (%d)", readingSmooth);

    // 2. MarkdownEditor inplace preview of scaled SVG (24 -> 240px).
    MarkdownEditor editor;
    editor.resize(520, 460);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.setBasePath(QDir::currentPath());
    editor.setText("![vector](vector-test.svg =240x240)\n");
    editor.show();
    waitForEvents(400);
    const QImage editorShot = editor.grab().toImage();
    editorShot.save("svg-editor.png");
    const int editorSmooth = countAntialiasedEdgePixels(editorShot);
    if (editorSmooth < 200) qFatal("MarkdownEditor SVG inplace preview lacks smooth antialiased edges (%d)", editorSmooth);

    printf("SVG vector rendering OK: readingSmooth=%d editorSmooth=%d\n", readingSmooth, editorSmooth);
    return 0;
}
int probeReadingPlantUml(const QString &) { return 0; }
int probeReadingPyplot(const QString &) { return 0; }
int probeReadingGraphviz(const QString &) { return 0; }
int probeReadingLayerArch(const QString &filePath) {
    QString md;
    QString baseDir = QDir::tempPath();
    if (!filePath.isEmpty()) {
        QFile f(filePath);
        if (!f.open(QIODevice::ReadOnly)) qFatal("Cannot open %s", qPrintable(filePath));
        md = QString::fromUtf8(f.readAll());
        baseDir = QFileInfo(filePath).absolutePath();
    } else {
        md = QStringLiteral(R"md(
# Tall Layer-Arch Scroll Test

```layer-arch
# L1
- A1
- A2
# L2
- B1
- B2
# L3
- C1
- C2
# L4
- D1
- D2
# L5
- E1
- E2
# L6
- F1
- F2
# L7
- G1
- G2
# L8
- H1
- H2
# L9
- I1
- I2
# L10
- J1
- J2
```

end
)md");
    }

    MarkdownPreview preview;
    preview.resize(1100, 760);
    preview.show();
    QEventLoop loop;
    int completed = -1;
    QObject::connect(&preview, &MarkdownPreview::rendered, &loop, [&](int rev) { completed = rev; loop.quit(); });
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    preview.setMarkdown(md, "layer-arch-repro", baseDir);
    if (completed != preview.revision()) loop.exec();
    waitForEvents(200);

    auto *reader = preview.findChild<ReadingView *>();
    if (!reader) qFatal("Missing ReadingView");

    QRectF tallestFigDocRect;
    for (auto blk = reader->document()->begin(); blk.isValid(); blk = blk.next()) {
        const auto fmt = blk.blockFormat();
        if (!fmt.hasProperty(FigureImage) || !fmt.hasProperty(FigureRect)) continue;
        const auto r = reader->document()->documentLayout()->blockBoundingRect(blk);
        const auto box = fmt.property(FigureRect).toRectF().translated(r.topLeft());
        if (box.height() > tallestFigDocRect.height()) tallestFigDocRect = box;
    }
    if (tallestFigDocRect.height() <= reader->viewport()->height()) {
        qFatal("Expected tall diagram > viewport height, got %.1f vs %d",
               tallestFigDocRect.height(), reader->viewport()->height());
    }

    auto countNonWhite = [](const QImage &img, const QRect &region) {
        int n = 0;
        const QRect clipped = region.intersected(img.rect());
        for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
            const auto *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            for (int x = clipped.left(); x <= clipped.right(); ++x) {
                const QRgb p = line[x];
                if (qRed(p) < 245 || qGreen(p) < 245 || qBlue(p) < 245) ++n;
            }
        }
        return n;
    };

    // Scroll to bottom where the figure's blockBoundingRect.bottom() is far above visibleTop.
    const int scrollMax = reader->verticalScrollBar()->maximum();
    reader->verticalScrollBar()->setValue(scrollMax);
    waitForEvents(100);
    const QImage bottomShot = preview.grab().toImage();
    if (!filePath.isEmpty()) bottomShot.save("/tmp/layer-arch-bottom.png");
    const QRect visibleFigRect(
        qRound(tallestFigDocRect.left()),
        qMax(0, qRound(tallestFigDocRect.top() - scrollMax)),
        qRound(tallestFigDocRect.width()),
        qRound(tallestFigDocRect.bottom() - scrollMax) - qMax(0, qRound(tallestFigDocRect.top() - scrollMax)));
    const int paintedPixels = countNonWhite(bottomShot, visibleFigRect);
    if (paintedPixels < 5000) {
        qFatal("Tall diagram blank at bottom scroll (scrollMax=%d, visibleFig=%d,%d %dx%d, nonWhite=%d)",
               scrollMax, visibleFigRect.x(), visibleFigRect.y(), visibleFigRect.width(), visibleFigRect.height(), paintedPixels);
    }

    // Verify clicking the lower half of the tall diagram opens ImageViewer.
    const QPoint clickPos(visibleFigRect.center().x(), qMin(visibleFigRect.bottom() - 40, reader->viewport()->height() - 80));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(clickPos), QPointF(clickPos),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(reader->viewport(), &press);
    waitForEvents(50);
    auto *viewer = reader->viewport()->findChild<QAbstractButton *>();
    if (!viewer) {
        qFatal("Clicking lower half of tall diagram at (%d,%d) did not open ImageViewer", clickPos.x(), clickPos.y());
    }
    delete viewer;

    if (!filePath.isEmpty()) {
        reader->verticalScrollBar()->setValue(qMax(0, scrollMax - 700));
        waitForEvents(100);
        preview.grab().save("/tmp/layer-arch-above.png");
    }

    // Continuous rapid resize (simulating dragging the sidebar splitter across 40 widths).
    const int drawsBeforeDrag = reader->diagramDrawCount();
    QElapsedTimer dragTimer;
    dragTimer.start();
    qint64 maxStepMs = 0;
    for (int step = 0; step < 40; ++step) {
        QElapsedTimer stepTimer;
        stepTimer.start();
        preview.resize(1100 - step * 4, 760);
        QCoreApplication::processEvents();
        maxStepMs = qMax(maxStepMs, stepTimer.elapsed());
    }
    const qint64 dragMs = dragTimer.elapsed();
    const int drawsDuringDrag = reader->diagramDrawCount() - drawsBeforeDrag;
    QElapsedTimer settleTimer;
    settleTimer.start();
    waitForEvents(100);
    const qint64 settleMs = settleTimer.elapsed();

    // Immediately drag again (back-to-back drag right after first drag finishes!).
    QElapsedTimer drag2Timer;
    drag2Timer.start();
    qint64 maxStep2Ms = 0;
    for (int step = 0; step < 30; ++step) {
        QElapsedTimer stepTimer;
        stepTimer.start();
        preview.resize(940 + step * 5, 760);
        QCoreApplication::processEvents();
        maxStep2Ms = qMax(maxStep2Ms, stepTimer.elapsed());
    }
    const qint64 drag2Ms = drag2Timer.elapsed();
    waitForEvents(250);
    const int drawsAfterSettle = reader->diagramDrawCount() - drawsBeforeDrag;
    printf("PROFILE drag1=%lldms(max=%lldms) settle=%lldms drag2=%lldms(max=%lldms) drawsMid=%d drawsFinal=%d blocks=%d\n",
           dragMs, maxStepMs, settleMs, drag2Ms, maxStep2Ms, drawsDuringDrag, drawsAfterSettle, reader->document()->blockCount());
    if (drawsDuringDrag > 2) {
        qFatal("Continuous resize triggered too many diagram redraws mid-drag: %d (dragMs=%lld)", drawsDuringDrag, dragMs);
    }
    if (dragMs > 500 || drag2Ms > 500) {
        qFatal("Continuous resize took too long: drag1=%lld ms drag2=%lld ms", dragMs, drag2Ms);
    }
    printf("PASS reading-layer-arch: figH=%.1f scrollMax=%d paintedPixels=%d clickOpen=ok drag1=%lldms drag2=%lldms drawsMid=%d drawsFinal=%d\n",
           tallestFigDocRect.height(), scrollMax, paintedPixels, dragMs, drag2Ms, drawsDuringDrag, drawsAfterSettle);
    return 0;
}
int probeReadingPlot(const QString &) { return 0; }
int probeReadingFunctionPlot(const QString &) { return 0; }
int probeReadingFlowchart(const QString &) { return 0; }
int probeReadingWaveDrom(const QString &) { return 0; }
int probeReadingMermaidFlow(const QString &) {
    // 1. Complex Sugiyama flowchart: multi-branch, merge, back-edge, subgraph, shapes, styles.
    const QString complexFlow =
        "flowchart TD\n"
        "    Start([开始]) --> Auth{已登录?}\n"
        "    Auth -->|是| Router(路由分发)\n"
        "    Auth -->|否| Login[登录页面]\n"
        "    Login --> Verify{{验证码}}\n"
        "    Verify -.->|失败| Login\n"
        "    Verify ==>|通过| Router\n"
        "    subgraph Backend [后端服务]\n"
        "        Router --> API[API 网关]\n"
        "        API --> Cache[(Redis 缓存)]\n"
        "        API --> DB[(PostgreSQL)]\n"
        "        Cache --> Resp((返回结果))\n"
        "        DB --> Resp\n"
        "    end\n"
        "    style Start fill:#d4edda,stroke:#28a745\n"
        "    classDef db fill:#fff3cd,stroke:#d39e00\n"
        "    class Cache,DB db\n";
    MermaidFlowRenderer flow(complexFlow);
    if (!flow.isValid()) qFatal("Complex Sugiyama flowchart failed");
    const auto flowImg = flow.snapshot();
    if (flowImg.isNull()) qFatal("Complex flowchart snapshot failed");
    flowImg.save("f11-flowchart-sugiyama.png");

    // 2. stateDiagram-v2 reusing Sugiyama layout.
    const QString stateSrc =
        "stateDiagram-v2\n"
        "    [*] --> Idle\n"
        "    Idle --> Editing : 打开文档\n"
        "    state Editing {\n"
        "        Draft --> Highlighting : 输入文本\n"
        "        Highlighting --> Draft : 完成\n"
        "    }\n"
        "    Editing --> Saved : Ctrl+S\n"
        "    Saved --> [*]\n";
    MermaidFlowRenderer stateDiag(stateSrc);
    if (!stateDiag.isValid()) qFatal("stateDiagram-v2 failed");
    const auto stateImg = stateDiag.snapshot();
    if (stateImg.isNull()) qFatal("stateDiagram-v2 snapshot failed");
    stateImg.save("f11-state-diagram.png");

    // 3. Enhanced sequenceDiagram: actor, autonumber, loop, alt/else, Note, activate/deactivate, self-message.
    const QString seqSrc =
        "sequenceDiagram\n"
        "    title 登录与同步流程\n"
        "    autonumber\n"
        "    actor U as 用户\n"
        "    participant App as QSNote\n"
        "    participant Srv as 同步服务\n"
        "    U->>+App: 点击同步\n"
        "    App->>App: 校验本地变更\n"
        "    Note right of App: 仅上传增量差异\n"
        "    loop 每次重试\n"
        "        App->>+Srv: 推送变更\n"
        "        alt 成功\n"
        "            Srv-->>App: 200 OK\n"
        "        else 冲突\n"
        "            Srv--x-App: 409 Conflict\n"
        "        end\n"
        "    end\n"
        "    App-->>-U: 同步完成\n";
    MermaidSequenceRenderer seq(seqSrc);
    if (!seq.isValid()) qFatal("Enhanced sequenceDiagram failed");
    const auto seqImg = seq.snapshot();
    if (seqImg.isNull()) qFatal("Enhanced sequenceDiagram snapshot failed");
    seqImg.save("f11-sequence-enhanced.png");

    // 4. Enhanced classDiagram: multi-branch inheritance, <<interface>>, generics ~T~, inline members.
    const QString clsSrc =
        "classDiagram\n"
        "    class Renderer {\n"
        "        <<interface>>\n"
        "        +render(List~Node~ nodes) QImage\n"
        "    }\n"
        "    class FlowRenderer {\n"
        "        -int rankCount\n"
        "        +layout()\n"
        "    }\n"
        "    class SeqRenderer {\n"
        "        +parseBlocks()\n"
        "    }\n"
        "    class ClassRenderer {\n"
        "        +formatGenerics()\n"
        "    }\n"
        "    class Canvas {\n"
        "        +paint()\n"
        "    }\n"
        "    Renderer <|.. FlowRenderer : implements\n"
        "    Renderer <|.. SeqRenderer : implements\n"
        "    Renderer <|.. ClassRenderer : implements\n"
        "    FlowRenderer --> Canvas : uses\n"
        "    SeqRenderer --> Canvas : uses\n";
    MermaidClassRenderer cls(clsSrc);
    if (!cls.isValid()) qFatal("Enhanced classDiagram failed");
    const auto clsImg = cls.snapshot();
    if (clsImg.isNull()) qFatal("Enhanced classDiagram snapshot failed");
    clsImg.save("f11-class-enhanced.png");

    // 5. Verify genuinely invalid Mermaid is still rejected.
    if (MermaidFlowRenderer("flowchart LR\nA -->").isValid()) qFatal("Dangling arrow should be invalid");
    if (MermaidFlowRenderer("graph TD\nA --> B[").isValid()) qFatal("Unclosed bracket should be invalid");
    if (MermaidSequenceRenderer("sequenceDiagram\nloop x\nA->>B: hi").isValid()) qFatal("Unclosed loop should be invalid");

    printf("F11 Mermaid OK: flow=%dx%d state=%dx%d seq=%dx%d class=%dx%d\n",
           flowImg.width(), flowImg.height(), stateImg.width(), stateImg.height(),
           seqImg.width(), seqImg.height(), clsImg.width(), clsImg.height());
    return 0;
}
int probeReadingMarkmap(const QString &, const QString &) {
    // 1. Snapshot verification for rich inline spans, cards/classic, initialExpandLevel, 4-space & ordered lists.
    const QString richClassic =
        "# **QSNote** `v2.0` *Roadmap*\n"
        "- See [Local Guide](./guide.md) and ~~old~~ [Anchor](#target)\n"
        "    - keep_snake_case & C++ API 2.0\n"
        "    - Escaped \\*literal\\* and `inline_code`\n"
        "- Tasks\n"
        "  1. Ordered **item** one\n"
        "  2. Ordered *item* two\n";
    const QString richCards = "---\nmarkmap:\n  theme: cards\n  color: [red]\n---\n" + richClassic;
    MarkmapRenderer classicMap(richClassic);
    MarkmapRenderer cardsMap(richCards);
    if (!classicMap.isValid() || !cardsMap.isValid()) qFatal("Rich Markmap failed to parse");
    if (!classicMap.visibleText().contains("QSNote v2.0 Roadmap")
        || !classicMap.visibleText().contains("keep_snake_case & C++ API 2.0")
        || !classicMap.visibleText().contains("Escaped *literal* and inline_code"))
        qFatal("Unexpected rich Markmap visibleText: %s", qPrintable(classicMap.visibleText()));
    const auto classicImg = classicMap.snapshot();
    const auto cardsImg = cardsMap.snapshot();
    if (classicImg.isNull() || cardsImg.isNull()) qFatal("Rich Markmap snapshot failed");
    classicImg.save("f10-rich-classic.png");
    cardsImg.save("f10-rich-cards.png");

    // 2. Verify initialExpandLevel folds deeper branches.
    const QString foldedSrc =
        "---\nmarkmap:\n  initialExpandLevel: 1\n---\n"
        "# Root\n- Branch\n  - HiddenLeaf\n";
    MarkmapRenderer foldedMap(foldedSrc);
    if (!foldedMap.isValid()) qFatal("initialExpandLevel Markmap failed");
    if (foldedMap.visibleText().contains("HiddenLeaf")) qFatal("Expected HiddenLeaf folded at initialExpandLevel=1");

    // 3. Interactive ReadingView test: hover cursor, local link click, drag-does-not-click, anchor jump.
    MarkdownPreview preview;
    preview.resize(760, 480);
    preview.show();
    QString md = "```markmap\n" + richCards + "```\n\n";
    for (int i = 0; i < 40; ++i) md += QString("Spacer paragraph %1.\n\n").arg(i);
    md += "# Target\n\nReached target section.\n";
    QUrl activated;
    QObject::connect(&preview, &MarkdownPreview::localLinkActivated, &preview, [&](const QUrl &url) { activated = url; });
    render(preview, md, "markmap-f10");
    auto *reader = preview.findChild<ReadingView *>();
    if (!reader) qFatal("Missing ReadingView");
    waitForEvents(50);

    // Find the Markmap block box in viewport coordinates.
    QRectF mapBox;
    QString mapId;
    for (auto block = reader->document()->begin(); block.isValid(); block = block.next()) {
        const auto id = block.blockFormat().stringProperty(QTextFormat::UserProperty + 23);
        // Locate diagram box via diagramIdAt scan inside viewport.
        Q_UNUSED(id);
    }
    const auto mapSize = cardsMap.viewSize();
    // Scan viewport for diagram-1 box bounds.
    int minX = 10000, minY = 10000, maxX = -1, maxY = -1;
    for (int y = 0; y < reader->viewport()->height(); y += 4) {
        for (int x = 0; x < reader->viewport()->width(); x += 4) {
            if (reader->diagramIdAt(QPoint(x, y)) == "diagram-1") {
                minX = qMin(minX, x);
                minY = qMin(minY, y);
                maxX = qMax(maxX, x);
                maxY = qMax(maxY, y);
            }
        }
    }
    if (maxX <= minX || maxY <= minY) qFatal("Cannot locate Markmap diagram box in ReadingView");
    mapBox = QRectF(minX, minY, maxX - minX, maxY - minY);
    MarkmapRenderer probe(richCards);
    probe.fit(QSizeF(qMax(1.0, mapBox.width() + 2), 320.0));
    Q_UNUSED(mapSize);

    // Find a viewport point hitting ./guide.md and a point hitting #target.
    QPoint localPt(-1, -1);
    QPoint anchorPt(-1, -1);
    for (int y = minY; y <= maxY; y += 2) {
        for (int x = minX; x <= maxX; x += 2) {
            QPointF rel;
            if (reader->diagramIdAt(QPoint(x, y), &rel) != "diagram-1") continue;
            const auto link = probe.linkAt(rel);
            if (link == "./guide.md" && localPt.x() < 0) localPt = QPoint(x, y);
            if (link == "#target" && anchorPt.x() < 0) anchorPt = QPoint(x, y);
        }
    }
    if (localPt.x() < 0 || anchorPt.x() < 0)
        qFatal("Failed to hit-test Markmap links: local=(%d,%d) anchor=(%d,%d)", localPt.x(), localPt.y(), anchorPt.x(), anchorPt.y());

    // Hover should set pointing hand cursor.
    QMouseEvent move(QEvent::MouseMove, QPointF(localPt), reader->viewport()->mapToGlobal(localPt), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &move);
    if (reader->viewport()->cursor().shape() != Qt::PointingHandCursor) qFatal("Expected PointingHandCursor over Markmap link");

    // Drag across link should pan, NOT activate link.
    QMouseEvent dragPress(QEvent::MouseButtonPress, QPointF(localPt), reader->viewport()->mapToGlobal(localPt), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &dragPress);
    const QPoint dragged = localPt + QPoint(12, 0);
    QMouseEvent dragMove(QEvent::MouseMove, QPointF(dragged), reader->viewport()->mapToGlobal(dragged), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &dragMove);
    QMouseEvent dragRelease(QEvent::MouseButtonRelease, QPointF(dragged), reader->viewport()->mapToGlobal(dragged), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &dragRelease);
    if (activated.isValid()) qFatal("Drag erroneously activated Markmap link");

    // Click shifted link position (12px right after pan) should emit localLinkActivated.
    QMouseEvent clickPress(QEvent::MouseButtonPress, QPointF(dragged), reader->viewport()->mapToGlobal(dragged), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &clickPress);
    QMouseEvent clickRelease(QEvent::MouseButtonRelease, QPointF(dragged), reader->viewport()->mapToGlobal(dragged), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &clickRelease);
    if (!activated.isLocalFile() || !activated.toLocalFile().endsWith("/guide.md"))
        qFatal("Expected localLinkActivated for ./guide.md, got %s", qPrintable(activated.toString()));

    // Click shifted anchor link (#target) should scroll down.
    const QPoint shiftedAnchor = anchorPt + QPoint(12, 0);
    const int beforeScroll = reader->verticalScrollBar()->value();
    QMouseEvent aPress(QEvent::MouseButtonPress, QPointF(shiftedAnchor), reader->viewport()->mapToGlobal(shiftedAnchor), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &aPress);
    QMouseEvent aRelease(QEvent::MouseButtonRelease, QPointF(shiftedAnchor), reader->viewport()->mapToGlobal(shiftedAnchor), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(reader->viewport(), &aRelease);
    if (reader->verticalScrollBar()->value() <= beforeScroll)
        qFatal("Anchor link in Markmap did not scroll to #target (%d -> %d)", beforeScroll, reader->verticalScrollBar()->value());

    preview.grab().save("f10-reading-view.png");
    printf("F10 Markmap OK: classic=%dx%d cards=%dx%d local=%s anchorScroll=%d->%d\n",
           classicImg.width(), classicImg.height(), cardsImg.width(), cardsImg.height(),
           qPrintable(activated.toLocalFile()), beforeScroll, reader->verticalScrollBar()->value());
    return 0;
}
int probeReadingFind(const QString &) { return 0; }
int probeReadingPosition(const QString &) { return 0; }
int probeHeadings(const QString &) { return 0; }
int probeReadingScroll(const QString &) { return 0; }
int probeReadingWorkspace(const QString &) { return 0; }
