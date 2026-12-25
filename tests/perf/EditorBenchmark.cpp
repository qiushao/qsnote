#include "ui/EbookReader.h"
#include "core/PyplotRenderer.h"
#include "ui/EditorWorkspace.h"
#include "ui/MainWindow.h"
#include "ui/SourceHighlighter.h"
#include "ui/TodoWorkspace.h"
#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include "ui/FindReplaceDialog.h"
#include "ui/InplacePreview.h"
#include "ui/SearchResultsDock.h"
#include "ui/MarkdownEditor.h"
#include <vtextedit/codeblockhighlighter.h>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/vtextedit.h>
#include <QApplication>
#include <QAbstractTextDocumentLayout>
#include <QElapsedTimer>
#include <QDir>
#include <QUrl>
#include <chrono>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QRandomGenerator>
#include <QSettings>
#include <QSaveFile>
#include "ui/PlainTextEditor.h"
#include "ui/LargeTextEditor.h"
#include <QClipboard>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QWebEnginePage>
#include <QScrollBar>
#include <QWheelEvent>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <cstdio>
#include <sys/resource.h>

// The Python runner groups samples from separate launches and computes percentiles.
static void sample(const char *name, const QElapsedTimer &timer) {
    const auto ns = timer.nsecsElapsed();
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    printf("%s %.6f %ld\n", name, ns / 1e6, usage.ru_maxrss);
}

class PaintWatch : public QObject {
public:
    bool painted = false;

protected:
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Paint) painted = true;
        return false;
    }
};

static void settle(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

static int checkPlantCards() {
    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    int webRequests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&] { ++webRequests; });
    auto capture = [&](const QString &name, bool valid = true) {
        settle(500);
        for (int i = 0; i < 500 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy() || webRequests) qFatal("Unexpected renderer or pending work");
        QImage card;
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !card.isNull()) qFatal("Missing or duplicate PlantUML image");
                card = pixmap->toImage();
                size = image->m_imageSize;
            }
        }
        if (valid && size != card.size() * (double(editor.editorFontPointSize()) / editor.baseEditorFontPointSize()))
            qFatal("Wrong zoom on %s", qPrintable(name));
        if (card.isNull() == valid || (valid && !card.save(name + ".png")) || !editor.grab().save(name + "-view.png"))
            qFatal("Wrong PlantUML card %s", qPrintable(name));
        printf("%s %dx%d logical %dx%d webRequests %d pages %lld\n", qPrintable(name), card.width(), card.height(),
               size.width(), size.height(), webRequests, qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        return card;
    };
    auto include = [](const QByteArray &text) {
        QFile file("body.inc");
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size()) qFatal("Cannot write include");
    };
    const QString body = "Alice -> Bob: Hi";
    editor.setText("```plantuml\n" + body + "\n```\n");
    const auto original = capture("auto");
    editor.setText("```puml\n@startuml\n" + body + "\n@enduml\n```\n");
    if (capture("explicit") != original) qFatal("PlantUML alias mismatch");
    include("Alice -> Bob: Before\n");
    editor.setText("```puml\n!include body.inc\n```\n");
    const auto before = capture("before");
    include("Alice -> Bob: After\n");
    preview->refresh();
    if (capture("after") == before) qFatal("Stale PlantUML include");
    editor.zoom(1);
    if (capture("zoom") == before) qFatal("Stale zoomed diagram");
    editor.zoom(0);
    editor.setText("```plantuml\ninvalid ???\n```\n");
    capture("invalid", false);
    editor.setText("```plantuml\n" + body + "\n```\n");
    if (capture("recovered") != original) qFatal("Missing PlantUML recovery");

    // Only the isolated runner supplies a sleeping substitute for the process tests.
    const auto path = qgetenv("PATH");
    if (!QFile::exists("slow/plantuml")) qFatal("Missing slow test executable");
    qputenv("PATH", QDir::current().absoluteFilePath("slow").toLocal8Bit() + ':' + path);
    editor.setText("```plantuml\nAlice -> Bob: cancel\n```\n");
    QFile pid("process.pid");
    for (int i = 0; !pid.exists() && i < 200; ++i) settle(10);
    if (!pid.open(QIODevice::ReadOnly)) qFatal("No PlantUML process to cancel");
    const auto process = "/proc/" + QString::fromLocal8Bit(pid.readAll().trimmed());
    if (!QFileInfo::exists(process)) qFatal("Missing active process");
    editor.setRenderingActive(false);
    settle(300);
    if (QFileInfo::exists(process) || preview->isBusy()) qFatal("Cancel failed");
    printf("cancelled, pending 0\n");
    editor.setText("```puml\nAlice -> Bob: timeout\n```\n");
    QElapsedTimer clock;
    clock.start();
    editor.setRenderingActive(true);
    settle(600);
    while (preview->isBusy() && clock.elapsed() < 36000) settle(100);
    if (clock.elapsed() < 28000 || preview->isBusy()) qFatal("Unexpected timeout duration");
    printf("timeout %lld ms\n", clock.elapsed());
    capture("timeout", false);
    qputenv("PATH", path);
    editor.setText("```puml\n" + body + "\n```\n");
    if (capture("final") != original) qFatal("Stale result after timeout");
    return 0;
}

static int checkPyplotCards() {
    const auto notebook = QDir::current().absoluteFilePath("notebook");
    const auto subdir = QDir::current().absoluteFilePath("notebook/sub");
    const auto outside = QDir::current().absoluteFilePath("outside");
    const auto interpA = QDir::current().absoluteFilePath("bin/python-a");
    const auto interpB = QDir::current().absoluteFilePath("bin/python-b");
    const auto slowPy = QDir::current().absoluteFilePath("slow/python");
    const auto logA = QDir::current().absoluteFilePath("py-a.log");
    const auto logB = QDir::current().absoluteFilePath("py-b.log");
    auto countCalls = [](const QString &path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return 0;
        return int(f.readAll().split('\n').size()) - 1;
    };
    auto resetLogs = [&] {
        QFile::remove(logA);
        QFile::remove(logB);
    };
    auto writeData = [&](const QByteArray &text) {
        QFile f(subdir + "/data.txt");
        if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size()) qFatal("Cannot write data.txt");
    };
    writeData("1.0\n");

    PyplotEnvironment::instance().setEnabled(false);
    PyplotEnvironment::instance().setInterpreter(interpA);

    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setPyplotContext(notebook, subdir);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    QStringList webRequests;
    QStringList errors;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&](const QString &req) { webRequests.append(req); });
    QObject::connect(&editor, &MarkdownEditor::pyplotError, &editor, [&](const QString &err) { errors.append(err); });

    auto settleCard = [&](const QString &name, bool expectImage, bool expectCodeCard = false) {
        settle(500);
        for (int i = 0; i < 500 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("Pyplot card stayed busy on %s", qPrintable(name));
        QImage card;
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !card.isNull()) qFatal("Missing or duplicate card on %s", qPrintable(name));
                card = pixmap->toImage();
                size = image->m_imageSize;
            }
        }
        if (card.isNull() == (expectImage || expectCodeCard)) qFatal("Wrong card presence on %s", qPrintable(name));
        if (expectImage) {
            if (size != card.size() * (double(editor.editorFontPointSize()) / editor.baseEditorFontPointSize()))
                qFatal("Wrong zoom size on %s", qPrintable(name));
            if (!card.save(name + ".png")) qFatal("Cannot save %s.png", qPrintable(name));
        }
        if (!editor.grab().save(name + "-view.png")) qFatal("Cannot save %s-view.png", qPrintable(name));
        printf("%s %dx%d logical %dx%d webReq %lld pyA %d pyB %d pages %lld\n", qPrintable(name),
               card.width(), card.height(), size.width(), size.height(), qlonglong(webRequests.size()),
               countCalls(logA), countCalls(logB), qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        return card;
    };

    const QString plotCode =
        "import matplotlib.pyplot as plt\n"
        "with open('data.txt', encoding='utf-8') as f:\n"
        "    v = float(f.read().strip())\n"
        "plt.figure(figsize=(2, 1.5))\n"
        "plt.plot([0, 1], [0, v])\n";
    const QString plotDoc = "```pyplot\n" + plotCode + "```\n";

    // 1. Disabled in LivePreview: shows Python code card via WebEngine, 0 Python calls.
    resetLogs();
    webRequests.clear();
    editor.setText(plotDoc);
    settleCard("disabled-live", false, true);
    if (countCalls(logA) != 0 || webRequests.size() != 1 || !webRequests.first().contains("\"codeLanguage\":\"python\""))
        qFatal("Disabled pyplot live card mismatch");

    // 2. Disabled in Edit mode: no card and 0 Python calls.
    resetLogs();
    webRequests.clear();
    editor.setLivePreviewMode(false);
    settleCard("disabled-edit", false, false);
    if (countCalls(logA) != 0 || !webRequests.isEmpty()) qFatal("Disabled pyplot edit card mismatch");

    // 3. Enabled inside notebook: runs PyplotRenderer natively, 0 Web card requests.
    resetLogs();
    webRequests.clear();
    editor.setLivePreviewMode(true);
    PyplotEnvironment::instance().setEnabled(true);
    const auto plot1 = settleCard("enabled", true);
    if (countCalls(logA) != 1 || !webRequests.isEmpty()) qFatal("Enabled pyplot unexpected calls or web requests");

    // 4. Prose edit keeps unchanged pyplot cached: 0 Python calls, 0 Web card requests.
    resetLogs();
    webRequests.clear();
    editor.setText(plotDoc + "\nNote paragraph.\n");
    if (settleCard("cached-edit", true) != plot1 || countCalls(logA) != 0 || !webRequests.isEmpty())
        qFatal("Pyplot cache missed on unrelated edit");

    // 5. Zoom reuses PyplotEnvironment cache: 0 Python calls, logical size scales.
    resetLogs();
    webRequests.clear();
    editor.zoom(1);
    if (settleCard("zoom", true) != plot1 || countCalls(logA) != 0 || !webRequests.isEmpty())
        qFatal("Pyplot zoom did not reuse cache");
    editor.zoom(0);
    settleCard("unzoom", true);

    // 6. Explicit PyplotEnvironment::refresh() after external file edit re-runs Python and updates PNG.
    resetLogs();
    webRequests.clear();
    writeData("5.0\n");
    PyplotEnvironment::instance().refresh();
    const auto plot2 = settleCard("refreshed", true);
    if (plot2 == plot1 || countCalls(logA) != 1 || !webRequests.isEmpty()) qFatal("Stale pyplot after refresh");

    // 7. Interpreter switch runs new interpreter (pyB=1, pyA=0) and updates cache.
    resetLogs();
    webRequests.clear();
    PyplotEnvironment::instance().setInterpreter(interpB);
    const auto plotB = settleCard("interp-b", true);
    if (plotB != plot2 || countCalls(logA) != 0 || countCalls(logB) != 1 || !webRequests.isEmpty())
        qFatal("Interpreter switch failed");

    // 8. Outside notebook directory: rejected with 0 Python calls, shows Python code card in live mode.
    resetLogs();
    webRequests.clear();
    editor.setPyplotContext(notebook, outside);
    settleCard("outside", false, true);
    if (countCalls(logA) != 0 || countCalls(logB) != 0 || webRequests.size() != 1)
        qFatal("Outside notebook pyplot was not blocked");

    // 9. Runtime Python error inside notebook: emits pyplotError once, recovers cleanly.
    resetLogs();
    webRequests.clear();
    errors.clear();
    editor.setPyplotContext(notebook, subdir);
    PyplotEnvironment::instance().setInterpreter(interpA);
    editor.setText("```pyplot\nraise ValueError('boom')\n```\n");
    settleCard("runtime-error", false, false);
    if (countCalls(logA) != 1 || errors.size() != 1 || !errors.first().contains("ValueError: boom") || !webRequests.isEmpty())
        qFatal("Unexpected runtime error state");
    resetLogs();
    editor.setText(plotDoc);
    if (settleCard("recovered", true) != plot2 || countCalls(logA) != 1) qFatal("Recovery failed");

    // 10. Cancel and real 30 s timeout using slow/python.
    PyplotEnvironment::instance().setInterpreter(slowPy);
    QFile::remove("process.pid");
    editor.setText("```pyplot\n# cancel\n```\n");
    QFile pidFile("process.pid");
    for (int i = 0; !pidFile.exists() && i < 300; ++i) settle(10);
    if (!pidFile.open(QIODevice::ReadOnly)) qFatal("No pyplot process to cancel");
    const auto procDir = "/proc/" + QString::fromLocal8Bit(pidFile.readAll().trimmed());
    pidFile.close();
    if (!QFileInfo::exists(procDir)) qFatal("Missing active pyplot process");
    editor.setRenderingActive(false);
    settle(300);
    if (QFileInfo::exists(procDir) || preview->isBusy()) qFatal("Pyplot cancel failed");
    printf("cancelled, pending 0\n");
    fflush(stdout);

    QFile::remove("process.pid");
    errors.clear();
    editor.setText("```pyplot\n# timeout\n```\n");
    QElapsedTimer clock;
    clock.start();
    editor.setRenderingActive(true);
    settle(600);
    while (preview->isBusy() && clock.elapsed() < 36000) settle(100);
    if (clock.elapsed() < 28000 || preview->isBusy() || errors.isEmpty() || !errors.last().contains("超时"))
        qFatal("Unexpected pyplot timeout duration %lld", clock.elapsed());
    printf("timeout %lld ms\n", clock.elapsed());
    fflush(stdout);
    settleCard("timeout", false, false);

    PyplotEnvironment::instance().setInterpreter(interpA);
    resetLogs();
    editor.setText(plotDoc);
    if (settleCard("final", true) != plot2 || countCalls(logA) != 1) qFatal("Stale pyplot after timeout");
    return 0;
}

static int checkGraphvizCards(const QString &mode) {
    const bool native = mode == "native";
    const auto dotLog = QDir::current().absoluteFilePath("dot.log");
    auto countCalls = [&] {
        QFile f(dotLog);
        if (!f.open(QIODevice::ReadOnly)) return 0;
        return int(f.readAll().split('\n').size()) - 1;
    };
    auto resetLog = [&] { QFile::remove(dotLog); };

    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    int webRequests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&] { ++webRequests; });

    auto capture = [&](const QString &name, bool expectCard, bool expectWeb) {
        settle(500);
        for (int i = 0; i < 500 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("Graphviz card stayed busy on %s", qPrintable(name));
        if (expectWeb ? (webRequests != 1) : (webRequests != 0))
            qFatal("Unexpected webRequests=%d (expectWeb=%d) on %s", webRequests, int(expectWeb), qPrintable(name));
        QImage card;
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !card.isNull()) qFatal("Missing or duplicate Graphviz card on %s", qPrintable(name));
                card = pixmap->toImage();
                size = image->m_imageSize;
            }
        }
        if (card.isNull() == expectCard) qFatal("Wrong card presence on %s", qPrintable(name));
        if (expectCard) {
            const qreal dpr = editor.devicePixelRatioF();
            const int expW = qCeil(size.width() * dpr * 2.0);
            const int expH = qCeil(size.height() * dpr * 2.0);
            const int tol = expectWeb ? 4 : 0;
            if (qAbs(card.width() - expW) > tol || qAbs(card.height() - expH) > tol)
                qFatal("Wrong pixel size on %s: got %dx%d expected %dx%d (logical %dx%d dpr %.2f)",
                       qPrintable(name), card.width(), card.height(), expW, expH, size.width(), size.height(), dpr);
            if (!card.save(name + ".png")) qFatal("Cannot save %s.png", qPrintable(name));
        }
        if (!editor.grab().save(name + "-view.png")) qFatal("Cannot save %s-view.png", qPrintable(name));
        const int calls = countCalls();
        printf("%s %dx%d logical %dx%d webReq %d dotCalls %d pages %lld\n", qPrintable(name),
               card.width(), card.height(), size.width(), size.height(), webRequests, calls,
               qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        return std::make_pair(card, size);
    };

    const QList<QPair<QString, QString>> samples = {
        {"dot", "```dot\ndigraph { a -> b [label=\"edge\"]; }\n```\n"},
        {"graphviz", "```graphviz\ndigraph { a -> b; }\n```\n"},
        {"neato", "```neato\ndigraph { a -> b; }\n```\n"},
        {"twopi", "```twopi\ndigraph { a -> b; }\n```\n"},
        {"circo", "```circo\ndigraph { a -> b; }\n```\n"},
        {"fdp", "```fdp\ndigraph { a -> b; }\n```\n"},
        {"osage", "```osage\ndigraph { a -> b; }\n```\n"},
        {"patchwork", "```patchwork\ngraph { a [area=2]; b [area=1]; }\n```\n"},
        {"transparent", "```dot\ndigraph { graph [bgcolor=transparent]; a [shape=diamond, style=filled, fillcolor=\"#eef4ff\"]; a -> b [arrowhead=vee]; }\n```\n"},
        {"chinese", "```dot\ndigraph { node [shape=box]; \"开始\" -> \"结束\" [label=\"流向\"]; }\n```\n"},
        {"html", "```dot\ndigraph { a [shape=none, label=<<table border=\"1\" cellborder=\"1\" cellspacing=\"0\"><tr><td><b>Bold</b></td><td><i>Italic</i></td></tr></table>>]; a -> b; }\n```\n"},
        {"record", "```dot\ndigraph { a [shape=record, label=\"left|{mid1|mid2}|right\"]; a -> b [dir=both]; }\n```\n"},
    };

    QPair<QImage, QSize> dotBaseline;
    for (const auto &[name, doc] : samples) {
        resetLog();
        webRequests = 0;
        editor.setText(doc);
        const auto res = capture(name, true, !native);
        if (native && countCalls() != 1) qFatal("Expected 1 dot call on %s, got %d", qPrintable(name), countCalls());
        if (name == "dot") dotBaseline = res;
    }

    // sfdp: native renders natively; nodot has no Viz.js support and fails gracefully.
    resetLog();
    webRequests = 0;
    editor.setText("```sfdp\ndigraph { a -> b; }\n```\n");
    capture("sfdp", native, false);
    if (native && countCalls() != 1) qFatal("Expected 1 dot call on sfdp");

    if (!native) return 0;

    // Cache hit on unrelated prose edit.
    resetLog();
    webRequests = 0;
    editor.setText(samples.first().second + "\nExtra prose.\n");
    const auto cached = capture("cached-edit", true, false);
    if (cached != dotBaseline || countCalls() != 0) qFatal("Graphviz card missed cache on prose edit");

    // Zoom re-rasterizes vector SVG crisply at larger logical & pixel size; unzoom hits cache.
    resetLog();
    webRequests = 0;
    editor.zoom(2);
    const auto zoomed = capture("zoom", true, false);
    if (zoomed.second.width() <= dotBaseline.second.width() || zoomed.first.width() <= dotBaseline.first.width() || countCalls() != 1)
        qFatal("Graphviz zoom did not re-rasterize");
    resetLog();
    webRequests = 0;
    editor.zoom(0);
    const auto unzoomed = capture("unzoom", true, false);
    if (unzoomed != dotBaseline || countCalls() != 0) qFatal("Graphviz unzoom did not hit cache");

    // Syntax error and recovery.
    resetLog();
    webRequests = 0;
    editor.setText("```dot\ndigraph {\n```\n");
    capture("invalid", false, false);
    if (countCalls() != 1) qFatal("Expected 1 dot call on invalid");
    resetLog();
    webRequests = 0;
    editor.setText(samples.first().second);
    const auto recovered = capture("recovered", true, false);
    if (recovered != dotBaseline || countCalls() != 0) qFatal("Graphviz recovery mismatch");

    // Cancel and real 30 s timeout using slow/dot.
    const auto savedPath = qgetenv("PATH");
    if (!QFile::exists("slow/dot")) qFatal("Missing slow/dot");
    qputenv("PATH", QDir::current().absoluteFilePath("slow").toLocal8Bit() + ':' + savedPath);
    QFile::remove("process.pid");
    webRequests = 0;
    editor.setText("```dot\ndigraph { cancel -> b; }\n```\n");
    QFile pidFile("process.pid");
    for (int i = 0; !pidFile.exists() && i < 300; ++i) settle(10);
    if (!pidFile.open(QIODevice::ReadOnly)) qFatal("No dot process to cancel");
    const auto procDir = "/proc/" + QString::fromLocal8Bit(pidFile.readAll().trimmed());
    pidFile.close();
    if (!QFileInfo::exists(procDir)) qFatal("Missing active dot process");
    editor.setRenderingActive(false);
    settle(300);
    if (QFileInfo::exists(procDir) || preview->isBusy()) qFatal("Graphviz cancel failed");
    printf("cancelled, pending 0\n");
    fflush(stdout);

    QFile::remove("process.pid");
    webRequests = 0;
    editor.setText("```dot\ndigraph { timeout -> b; }\n```\n");
    QElapsedTimer clock;
    clock.start();
    editor.setRenderingActive(true);
    settle(600);
    while (preview->isBusy() && clock.elapsed() < 36000) settle(100);
    if (clock.elapsed() < 28000 || preview->isBusy()) qFatal("Unexpected Graphviz timeout duration %lld", clock.elapsed());
    printf("timeout %lld ms\n", clock.elapsed());
    fflush(stdout);
    capture("timeout", false, false);

    qputenv("PATH", savedPath);
    resetLog();
    webRequests = 0;
    editor.setText("```dot\ndigraph { recovered -> final; }\n```\n");
    capture("final", true, false);
    if (countCalls() != 1) qFatal("Expected 1 dot call after timeout recovery");
    return 0;
}

static int checkLayerArchCards(bool expectWeb) {
    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    int webRequests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&] { ++webRequests; });

    auto capture = [&](const QString &name, bool expectCard, bool expectCached = false) {
        settle(450);
        for (int i = 0; i < 400 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("LayerArch card stayed busy on %s", qPrintable(name));
        const int wantReq = (expectWeb && !expectCached) ? 1 : 0;
        if (webRequests != wantReq) qFatal("Unexpected webRequests=%d (want=%d) on %s", webRequests, wantReq, qPrintable(name));
        QImage card;
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !card.isNull()) qFatal("Missing or duplicate LayerArch card on %s", qPrintable(name));
                card = pixmap->toImage();
                size = image->m_imageSize;
            }
        }
        if (card.isNull() == expectCard) qFatal("Wrong card presence on %s", qPrintable(name));
        if (expectCard) {
            if (!card.save(name + ".png")) qFatal("Cannot save %s.png", qPrintable(name));
        }
        if (!editor.grab().save(name + "-view.png")) qFatal("Cannot save %s-view.png", qPrintable(name));
        printf("%s %dx%d logical %dx%d webReq %d pages %lld\n", qPrintable(name),
               card.width(), card.height(), size.width(), size.height(), webRequests,
               qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        return std::make_pair(card, size);
    };

    const QList<QPair<QString, QString>> samples = {
        {"basic", "```layer-arch\n@theme azure\n# 应用层 @color(mint)\n- Web\n- App\n-->\n# 系统层 @color(gray)\n- Linux\n```\n"},
        {"dark", "```layer-arch\n@theme dark\n@color(purple)\n# 顶层\n- 默认\n- 定制 @color(#1F6FEB)\n- 虚线 @fill(none) @border(dashed)\n```\n"},
        {"span", "```layer-arch\n# 服务层 @color(blue)\n## 核心 @cols(3)\n- 监控 @stack\n  - A\n  - B\n- 业务 @cols(2) @label(hide)\n  - Z1 @color(orange)\n  - Z2 @color(orange)\n  - 集群 @span(2) @cols(2) @border(dashed) @fill(none)\n    - S1\n    - S2\n- 治理 @stack\n  - C\n  - D\n```\n"},
        {"align", "```layer-arch\n@theme light\n# 左对齐 @label(left)\n## 右对齐 @label(right)\n- RTP \\| RTSP | foo\\@bar \\\\ path\n- 无边框 @border(none) @cols(2)\n  - X @color(pink)\n  - Y @color(yellow)\n```\n"},
    };

    QPair<QImage, QSize> basicCard;
    webRequests = 0;
    editor.setText(samples.first().second);
    basicCard = capture("basic", true);

    // Prose edit hits InplacePreview cache.
    webRequests = 0;
    editor.setText(samples.first().second + "\nExtra prose.\n");
    const auto cached = capture("cached-edit", true, true);
    if (cached != basicCard) qFatal("LayerArch cache missed on prose edit");

    // Zoom scales vector resolution cleanly; unzoom restores exact cached card.
    webRequests = 0;
    editor.zoom(2);
    const auto zoomed = capture("zoom", true);
    if (zoomed.first.width() <= basicCard.first.width() || zoomed.first.height() <= basicCard.first.height())
        qFatal("LayerArch zoom did not increase pixel resolution");
    webRequests = 0;
    editor.zoom(0);
    const auto unzoomed = capture("unzoom", true, true);
    if (unzoomed != basicCard) qFatal("LayerArch unzoom mismatch");

    // Resize narrows/widens layout cleanly.
    webRequests = 0;
    editor.resize(600, 620);
    const auto narrow = capture("narrow", true);
    if (narrow.second.width() >= basicCard.second.width()) qFatal("LayerArch did not adapt to narrower editor");
    editor.resize(840, 620);
    settle(200);

    // Syntax error (E006) logs error with code & line number, produces no card, recovers cleanly.
    webRequests = 0;
    editor.setText("```layer-arch\n# Top\n## Row @cols(2)\n- Bad @span(3)\n```\n");
    capture("error-e006", false);

    webRequests = 0;
    editor.setText(samples.first().second);
    const auto recovered = capture("recovered", true, true);
    if (recovered != basicCard) qFatal("LayerArch recovery mismatch");

    for (qsizetype i = 1; i < samples.size(); ++i) {
        webRequests = 0;
        editor.setText(samples.at(i).second);
        capture(samples.at(i).first, true);
    }
    return 0;
}

static int checkPlotCards(bool expectWeb) {
    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    int webRequests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&] { ++webRequests; });

    auto capture = [&](const QString &name, bool expectCard, bool expectCached = false) {
        settle(450);
        for (int i = 0; i < 400 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("Plot card stayed busy on %s", qPrintable(name));
        const int wantReq = (expectWeb && !expectCached) ? 1 : 0;
        if (webRequests != wantReq) qFatal("Unexpected webRequests=%d (want=%d) on %s", webRequests, wantReq, qPrintable(name));
        QImage card;
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !card.isNull()) qFatal("Missing or duplicate Plot card on %s", qPrintable(name));
                card = pixmap->toImage();
                size = image->m_imageSize;
            }
        }
        if (card.isNull() == expectCard) qFatal("Wrong card presence on %s", qPrintable(name));
        if (expectCard) {
            if (!card.save(name + ".png")) qFatal("Cannot save %s.png", qPrintable(name));
        }
        if (!editor.grab().save(name + "-view.png")) qFatal("Cannot save %s-view.png", qPrintable(name));
        printf("%s %dx%d logical %dx%d webReq %d pages %lld\n", qPrintable(name),
               card.width(), card.height(), size.width(), size.height(), webRequests,
               qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        return std::make_pair(card, size);
    };

    const QString basicDoc =
        "```plot\n"
        "title: 三角函数\n"
        "x: -2*pi..2*pi\n"
        "y: -2..2\n"
        "height: 280\n"
        "2sin(x) # 2 sin(x)\n"
        "cos(x)² # cos²(x)\n"
        "```\n";
    const QString asymDoc = "```plot\nx: -4..4\ny: -6..6\n1/x # 反比例\ntan(x) # 正切\n```\n";
    const QString autoYDoc = "```plot\nx: -3..3\ny: auto\n0.2(x+1)(x-1) + 0.5\n```\n";

    webRequests = 0;
    editor.setText(basicDoc);
    const auto basicCard = capture("basic", true);

    webRequests = 0;
    editor.setText(basicDoc + "\nProse line.\n");
    if (capture("cached-edit", true, true) != basicCard) qFatal("Plot cache missed on prose edit");

    webRequests = 0;
    editor.zoom(2);
    const auto zoomed = capture("zoom", true);
    if (zoomed.first.width() <= basicCard.first.width() || zoomed.first.height() <= basicCard.first.height())
        qFatal("Plot zoom did not increase pixel resolution");

    webRequests = 0;
    editor.zoom(0);
    if (capture("unzoom", true, true) != basicCard) qFatal("Plot unzoom mismatch");

    webRequests = 0;
    editor.resize(600, 620);
    const auto narrow = capture("narrow", true);
    if (narrow.second.width() >= basicCard.second.width()) qFatal("Plot did not adapt to narrower editor");
    editor.resize(840, 620);
    settle(200);

    webRequests = 0;
    editor.setText("```plot\nx: 0..x\nsin(x)\n```\n");
    capture("error-range", false);

    webRequests = 0;
    editor.setText(basicDoc);
    if (capture("recovered", true, true) != basicCard) qFatal("Plot recovery mismatch");

    webRequests = 0;
    editor.setText(asymDoc);
    capture("asymptotes", true);

    webRequests = 0;
    editor.setText(autoYDoc);
    capture("auto-y", true);
    return 0;
}

static int checkFunctionPlotCards(bool expectWeb) {
    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    int webRequests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&] { ++webRequests; });

    auto capture = [&](const QString &name, bool expectCard, bool expectCached = false) {
        settle(450);
        for (int i = 0; i < 400 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("FunctionPlot card stayed busy on %s", qPrintable(name));
        const int wantReq = (expectWeb && !expectCached) ? 1 : 0;
        if (webRequests != wantReq) qFatal("Unexpected webRequests=%d (want=%d) on %s", webRequests, wantReq, qPrintable(name));
        QImage card;
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !card.isNull()) qFatal("Missing or duplicate FunctionPlot card on %s", qPrintable(name));
                card = pixmap->toImage();
                size = image->m_imageSize;
            }
        }
        if (card.isNull() == expectCard) qFatal("Wrong card presence on %s", qPrintable(name));
        if (expectCard) {
            if (!card.save(name + ".png")) qFatal("Cannot save %s.png", qPrintable(name));
        }
        if (!editor.grab().save(name + "-view.png")) qFatal("Cannot save %s-view.png", qPrintable(name));
        printf("%s %dx%d logical %dx%d webReq %d pages %lld\n", qPrintable(name),
               card.width(), card.height(), size.width(), size.height(), webRequests,
               qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        return std::make_pair(card, size);
    };

    const QString basicDoc =
        "```function-plot\n"
        "{\n"
        "  // JSON5 + stripped controlled fields\n"
        "  target: '#ignored',\n"
        "  disableZoom: false,\n"
        "  height: 300,\n"
        "  grid: true,\n"
        "  xAxis: { label: 'x', domain: [-6, 6] },\n"
        "  yAxis: { label: 'y', domain: [-2, 2] },\n"
        "  data: [{ fn: 'sin(x)' }, { fn: 'cos(x)' }],\n"
        "},\n"
        "```\n";
    const QString defaultHeightDoc =
        "```function-plot\n"
        "{ grid: true, data: [{ fn: 'cos(x)' }] }\n"
        "```\n";
    const QString implicitDoc =
        "```function-plot\n"
        "{ width: 480, height: 320, grid: true, xAxis: { domain: [-3, 3] }, yAxis: { domain: [-2, 2] }, data: [{ fn: 'x^2 + y^2 - 2.25', fnType: 'implicit' }] }\n"
        "```\n";
    const QString annotationsDoc =
        "```function-plot\n"
        "{ title: 'Area & Tangent', height: 320, grid: true, xAxis: { domain: [-3, 3] }, yAxis: { domain: [-1, 5] }, annotations: [{ x: 1, text: 'x=1' }], data: [{ fn: 'x^2', closed: true, range: [-2, 2], derivative: { fn: '2*x', x0: 1 } }] }\n"
        "```\n";

    webRequests = 0;
    editor.setText(basicDoc);
    const auto basicCard = capture("basic", true);

    webRequests = 0;
    editor.setText(basicDoc + "\nProse line.\n");
    if (capture("cached-edit", true, true) != basicCard) qFatal("FunctionPlot cache missed on prose edit");

    webRequests = 0;
    editor.zoom(2);
    const auto zoomed = capture("zoom", true);
    if (zoomed.first.width() <= basicCard.first.width() || zoomed.first.height() <= basicCard.first.height())
        qFatal("FunctionPlot zoom did not increase pixel resolution");

    webRequests = 0;
    editor.zoom(0);
    if (capture("unzoom", true, true) != basicCard) qFatal("FunctionPlot unzoom mismatch");

    webRequests = 0;
    editor.resize(600, 620);
    const auto narrow = capture("narrow", true);
    if (narrow.second.width() >= basicCard.second.width()) qFatal("FunctionPlot did not adapt to narrower editor");
    editor.resize(840, 620);
    settle(200);

    webRequests = 0;
    editor.setText("```function-plot\n{ data: [{ fn: (s) => s.x }] }\n```\n");
    capture("error-js", false);

    webRequests = 0;
    editor.setText("```function-plot\n{ data: [] }\n```\n");
    capture("error-empty", false);

    webRequests = 0;
    editor.setText(basicDoc);
    if (capture("recovered", true, true) != basicCard) qFatal("FunctionPlot recovery mismatch");

    webRequests = 0;
    editor.setText(implicitDoc);
    capture("implicit", true);

    webRequests = 0;
    editor.setText(annotationsDoc);
    capture("annotations", true);

    webRequests = 0;
    editor.setText(defaultHeightDoc);
    capture("default-height", true);
    return 0;
}

static int checkFlowchartCards(bool expectWeb) {
    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    int webRequests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&] { ++webRequests; });

    auto capture = [&](const QString &name, bool expectCard, bool expectCached = false) {
        settle(450);
        for (int i = 0; i < 400 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("Flowchart card stayed busy on %s", qPrintable(name));
        const int wantReq = (expectWeb && !expectCached) ? 1 : 0;
        if (webRequests != wantReq) qFatal("Unexpected webRequests=%d (want=%d) on %s", webRequests, wantReq, qPrintable(name));
        QImage card;
        QSize size;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !card.isNull()) qFatal("Missing or duplicate Flowchart card on %s", qPrintable(name));
                card = pixmap->toImage();
                size = image->m_imageSize;
            }
        }
        if (card.isNull() == expectCard) qFatal("Wrong card presence on %s", qPrintable(name));
        if (expectCard) {
            if (!card.save(name + ".png")) qFatal("Cannot save %s.png", qPrintable(name));
        }
        if (!editor.grab().save(name + "-view.png")) qFatal("Cannot save %s-view.png", qPrintable(name));
        printf("%s %dx%d logical %dx%d webReq %d pages %lld\n", qPrintable(name),
               card.width(), card.height(), size.width(), size.height(), webRequests,
               qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        return std::make_pair(card, size);
    };

    const QString basicDoc =
        "```flow\n"
        "st=>start: Start\n"
        "write=>operation: Write\n"
        "check=>condition: Ready?\n"
        "finish=>end: Publish\n"
        "st->write->check\n"
        "check(yes)->finish\n"
        "check(no)->write\n"
        "```\n";
    const QString dirDoc =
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
    const QString parDoc =
        "```flowchart\n"
        "st=>start: Start\n"
        "par=>parallel: Fork Work\n"
        "p1=>operation: Path 1\n"
        "p2=>operation: Path 2\n"
        "p3=>operation: Path 3\n"
        "e=>end: Join\n"
        "st->par\n"
        "par(path1, bottom)->p1->e\n"
        "par(path2, right)->p2->e\n"
        "par(path3, top)->p3->e\n"
        "st@>par({\"stroke\":\"Red\"})\n"
        "```\n";
    const QString chineseDoc =
        "```flow\n"
        "st=>start: 开始流程\n"
        "op=>operation: 第一行说明\n第二行补充\n"
        "e=>end: 完成\n"
        "st->op->e\n"
        "```\n";

    webRequests = 0;
    editor.setText(basicDoc);
    const auto basicCard = capture("basic", true);

    webRequests = 0;
    editor.setText(basicDoc + "\nProse line.\n");
    if (capture("cached-edit", true, true) != basicCard) qFatal("Flowchart cache missed on prose edit");

    webRequests = 0;
    editor.zoom(2);
    const auto zoomed = capture("zoom", true);
    if (zoomed.first.width() <= basicCard.first.width() || zoomed.first.height() <= basicCard.first.height())
        qFatal("Flowchart zoom did not increase pixel resolution");

    webRequests = 0;
    editor.zoom(0);
    if (capture("unzoom", true, true) != basicCard) qFatal("Flowchart unzoom mismatch");

    webRequests = 0;
    editor.setText("```flowchart\nst=>unknown: Bad\ne=>end: End\nst->e\n```\n");
    capture("error-type", false);

    webRequests = 0;
    editor.setText(basicDoc);
    if (capture("recovered", true, true) != basicCard) qFatal("Flowchart recovery mismatch");

    webRequests = 0;
    editor.setText(dirDoc);
    capture("directions", true);

    webRequests = 0;
    editor.setText(parDoc);
    capture("parallel", true);

    webRequests = 0;
    editor.setText(chineseDoc);
    capture("chinese", true);
    return 0;
}

static int checkDiagramCards(bool expectWeb, const QString &mode) {
    MarkdownEditor editor;
    editor.resize(840, 620);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    int webRequests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, &editor, [&] { ++webRequests; });

    auto capture = [&](const QString &name, int expectCount, bool expectCached = false, int fallback = 0) {
        settle(450);
        for (int i = 0; i < 400 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("Diagram card stayed busy on %s", qPrintable(name));
        const int wantReq = (expectWeb && !expectCached) ? qMax(1, expectCount) : fallback;
        if (webRequests != wantReq) qFatal("Unexpected webRequests=%d (want=%d) on %s", webRequests, wantReq, qPrintable(name));
        QList<std::pair<QImage, QSize>> cards;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto *item : data->getPreviewData()) {
                const auto *image = item->getImageData();
                if (!image) continue;
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap) qFatal("Missing diagram pixmap on %s", qPrintable(name));
                cards.append({pixmap->toImage(), image->m_imageSize});
            }
        }
        if (cards.size() != expectCount) qFatal("Wrong card count=%lld (want=%d) on %s", qlonglong(cards.size()), expectCount, qPrintable(name));
        for (qsizetype idx = 0; idx < cards.size(); ++idx) {
            const auto suffix = expectCount > 1 ? QStringLiteral("-%1").arg(idx) : QString();
            if (!cards.at(idx).first.save(name + suffix + ".png")) qFatal("Cannot save %s%s.png", qPrintable(name), qPrintable(suffix));
        }
        if (!editor.grab().save(name + "-view.png")) qFatal("Cannot save %s-view.png", qPrintable(name));
        if (cards.size() == 1) {
            printf("%s %dx%d logical %dx%d webReq %d pages %lld\n", qPrintable(name),
                   cards.first().first.width(), cards.first().first.height(),
                   cards.first().second.width(), cards.first().second.height(), webRequests,
                   qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        } else if (cards.size() > 1) {
            for (qsizetype idx = 0; idx < cards.size(); ++idx) {
                printf("%s-%lld %dx%d logical %dx%d webReq %d pages %lld\n", qPrintable(name), qlonglong(idx),
                       cards.at(idx).first.width(), cards.at(idx).first.height(),
                       cards.at(idx).second.width(), cards.at(idx).second.height(), webRequests,
                       qlonglong(preview->findChildren<QWebEnginePage *>().size()));
            }
        } else {
            printf("%s 0x0 logical 0x0 webReq %d pages %lld\n", qPrintable(name), webRequests,
                   qlonglong(preview->findChildren<QWebEnginePage *>().size()));
        }
        fflush(stdout);
        return cards.isEmpty() ? std::make_pair(QImage{}, QSize{}) : cards.first();
    };

    auto checkZoom = [&](const QString &project) {
        editor.setText(project);
        const auto card = capture("project", 1);
        webRequests = 0;
        editor.setText(project + "\nProse.\n");
        if (capture("cached-edit", 1, true) != card) qFatal("Diagram prose edit changed image");
        editor.zoom(2);
        if (capture("zoom", 1).first.width() <= card.first.width()) qFatal("Diagram did not zoom");
        webRequests = 0;
        editor.zoom(0);
        if (capture("unzoom", 1, true) != card) qFatal("Diagram unzoom changed image");
        return card;
    };

    if (mode == "mermaid-xychart-cards") {
        const QString project = "```mermaid\nxychart\n    title \"每周完成篇数\"\n    x-axis [\"第一周\", \"第二周\", \"第三周\"]\n    y-axis \"篇数\" 0 --> 10\n    bar [2, 5, 8]\n    line [3, 6, 9]\n```\n";
        editor.setText(project);
        const auto card = capture("project", 1);
        webRequests = 0;
        editor.setText(project + "\nProse.\n");
        if (capture("cached-edit", 1, true) != card) qFatal("Diagram prose edit changed image");
        editor.zoom(2);
        if (capture("zoom", 1).first.width() <= card.first.width()) qFatal("Diagram did not zoom");
        webRequests = 0;
        editor.zoom(0);
        // At high DPI, two 700x500 cards (regular + zoomed) exceed the 16 MiB history cache.
        if (capture("unzoom", 1, !expectWeb || editor.devicePixelRatioF() <= 1.0) != card) qFatal("Diagram unzoom changed image");
        webRequests = 0;
        editor.setText("```mermaid\nxychart horizontal\n    title \"Score\"\n    x-axis [\"A\", \"B\", \"C\"]\n    y-axis 0 --> 100\n    bar [40, 75, 90]\n```\n\n```mermaid\n%%{init: {'xyChart': {'width': 500}}}%%\nxychart\n    bar [1, 2, 3]\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-pie-cards") {
        checkZoom("```mermaid\npie title 时间分配\n    \"研发\" : 6\n    \"文档\" : 3\n    \"发布\" : 1\n```\n");
        editor.setText("```mermaid\npie showData\n    title Budget\n    \"Ops\" : 65\n    \"R&D\" : 35\n```\n\n```mermaid\n%%{init: {'pie': {'textPosition': 0.5}}}%%\npie\n    \"A\" : 1\n    \"B\" : 1\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-gantt-cards") {
        checkZoom("```mermaid\ngantt\n    title 迭代计划\n    dateFormat YYYY-MM-DD\n    section 开发\n    核心功能 :a, 2026-12-01, 3d\n    文档整理 :b, after a, 2d\n```\n");
        editor.setText("```mermaid\ngantt\n    title Sprint\n    dateFormat YYYY-MM-DD\n    section Core\n    Design :done, d1, 2026-12-01, 2d\n    Build :active, b1, after d1, 3d\n    section QA\n    Test :crit, t1, after b1, 2d\n```\n\n```mermaid\ngantt\n    dateFormat YYYY-MM-DD\n    excludes weekends\n    Task A :a, 2026-12-01, 5d\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-class-cards") {
        checkZoom("```mermaid\nclassDiagram\n    Notebook \"1\" --> \"many\" Note\n    class Note {\n        +String title\n        +save()\n    }\n```\n");
        editor.setText("```mermaid\nclassDiagram\n    class Animal {\n        +int age\n        +isMammal()\n    }\n    class Duck {\n        +swim()\n    }\n    Animal <|-- Duck\n```\n\n```mermaid\nclassDiagram\n    class Shape {\n        <<interface>>\n        +draw()\n    }\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-sequence-cards") {
        checkZoom("```mermaid\nsequenceDiagram\n    participant U as 用户\n    participant N as QSNote\n    U->>N: 修改正文\n    N-->>U: 实时更新预览\n```\n");
        editor.setText("```mermaid\nsequenceDiagram\n    Alice->>Bob: Request\n    Bob->>Charlie: Query\n    Charlie-->>Bob: Rows\n    Bob-->>Alice: Response\n```\n\n```mermaid\nsequenceDiagram\n    loop Every minute\n        A->>B: Ping\n    end\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-labels-cards") {
        checkZoom("```mermaid\nflowchart LR\n    A[\"<b> Bold </b> and <i> Italic </i>\"] --> B[\"<strong> Strong </strong> <em> Em </em>\"]\n```\n");
        editor.setText("```mermaid\nflowchart TD\nA[\"<b>加粗</b>\"] --> B[\"<i>斜体</i>\"]\n```\n\n```mermaid\nflowchart LR\nA[\"<u>Under</u>\"] --> B[End]\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-wrapped-cards") {
        checkZoom("```mermaid\nflowchart LR\nA[Long sample label for node] --> B[End]\n```\n");
        editor.setText("```mermaid\nflowchart TD\nA[这是一个用于测试自动换行的中文长节点标签] --> B[结束]\n```\n\n```mermaid\nflowchart TD\nA{Long sample decision label?} -->|yes| B[Go]\nA -->|no| C[Stop]\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-retry-cards") {
        checkZoom("```mermaid\nflowchart TD\nA[编写文档] --> B{示例通过？}\nB -->|是| C[发布]\nB -->|否| A\n```\n");
        editor.setText("```mermaid\ngraph BT\nX[Write]-->Y{OK?}\nY-->|yes|Z[Post]\nY-->|no|X\n```\n\n```mermaid\ngraph TD\nA-->B{OK}\nB-->|yes|C\nB-->A\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-decision-cards") {
        checkZoom("```mermaid\nflowchart TD\nA{Ready} -->|yes| B[Go]\nA -->|no| C[Stop]\n```\n");
        editor.setText("```mermaid\nflowchart TD\nA{继续？} -->|是| B[发布]\nA -->|否| C[修改]\n```\n\n```mermaid\ngraph TD\nA{OK} -->|yes| B\nA --> C\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-cycle-cards") {
        checkZoom("```mermaid\ngraph LR\nA-->B-->A\n```\n");
        editor.setText("```mermaid\nflowchart TD\nA[开始]-->B[结束]\nB-->A\n```\n\n```mermaid\ngraph TD\nA-->B-->C-->A\n```\n");
        capture("mixed", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-fork-cards") {
        checkZoom("```mermaid\nflowchart LR\nA[Start] --> B[Build]\nA --> C[Test]\n```\n");
        editor.setText("```mermaid\ngraph BT\nA[选项]-->B[甲]\nA-->C[乙]\nA-->D[丙]\n```\n");
        capture("three", 1);
        webRequests = 0;
        editor.setText("```mermaid\ngraph TD\nA-->B\nA-->C\n```\n\n```mermaid\ngraph TD\nA-->B\nA-->C\nB-->D\nC-->D\n```\n");
        capture("mixed", 2);
        webRequests = 0;
        editor.setText("```mermaid\ngraph LR\nA-->B\nA-->C\nB-->D\nC-->D\n```\n\n```mermaid\ngraph LR\nA-->B\nA-->C\nB-->D\nC-->E\n```\n");
        capture("different", 2, false, 1);
        return 0;
    }

    if (mode == "mermaid-flow-cards") {
        const QString project = "```mermaid\nflowchart TD\n A[开始] --> B[编写文档] --> C[发布]\n```\n";
        checkZoom(project);
        editor.setText("```mermaid\ngraph LR\nA-->B\n```\n\n```mermaid\nflowchart TD\nA-->B{Ready}\n```\n");
        capture("mixed", 2, false, 1);
        webRequests = 0;
        editor.setText("```mermaid\nflowchart LR\nA -->\n```\n");
        capture("error", 0, false, 1);
        webRequests = 0;
        editor.setText("```mermaid\nflowchart LR\nA[Start] --> B[End]\n```\n");
        capture("recovered", 1);
        return 0;
    }

    if (mode == "markmap-cards" || mode == "markmap-rich-cards" || mode == "markmap-theme-cards") {
        const QString basic = "```markmap\n# Root\n- Branch\n```\n";
        const QString project = "```markmap\n# 项目计划\n\n## 需求\n- 用户调研\n  - 访谈\n  - 问卷\n\n## 开发\n- 编码\n- 测试\n```\n";
        if (mode == "markmap-rich-cards") {
            auto styled = project;
            styled.replace("需求", "**需求**").replace("访谈", "*访谈*").replace("测试", "**测试**");
            checkZoom(styled);
            editor.setText("```markmap\n# **Root**\n- [link](https://example.org)\n```\n");
            capture("link", 1);
            return 0;
        }
        if (mode == "markmap-theme-cards") {
            auto themed = project;
            themed.replace("# 项目计划", "---\nmarkmap:\n  theme: cards\n---\n# 项目计划");
            checkZoom(themed);
            return 0;
        }
        const auto original = checkZoom(project);
        editor.setText(basic + "\n```markmap\n# **Root**\n- Branch\n```\n");
        capture("mixed", 2);
        webRequests = 0;
        editor.setText("```markmap\n# Text **with** formatting\n- Branch\n```\n");
        capture("inline", 1, false, 1);
        webRequests = 0;
        editor.setText("```markmap\n# Root\n- Branch\n  - Leaf\n```\n");
        capture("edited", 1);
        if (!expectWeb) {
            editor.setText("```mermaid\nmindmap\n    root((项目计划))\n        需求\n            用户调研\n                访谈\n                问卷\n        开发\n            编码\n            测试\n```\n");
            if (capture("mindmap", 1) != original) qFatal("Mermaid mindmap card differs from Markmap");
        }
        return 0;
    }

    const QString basicDoc =
        "```wave\n"
        "{\n"
        "  \"signal\": [\n"
        "    { \"name\": \"clk\", \"wave\": \"p.......\" },\n"
        "    { \"name\": \"valid\", \"wave\": \"0.1..0..\" },\n"
        "    { \"name\": \"data\", \"wave\": \"x.==.x..\", \"data\": [\"A\", \"B\"] }\n"
        "  ]\n"
        "}\n"
        "```\n";
    const QString groupsDoc =
        "```wavedrom\n"
        "{\n"
        "  \"signal\": [\n"
        "    { \"name\": \"clk\", \"wave\": \"p.....\" },\n"
        "    [\"Bus\",\n"
        "      [\"Ctrl\",\n"
        "        { \"name\": \"req\", \"wave\": \"01..0.\" },\n"
        "        { \"name\": \"ack\", \"wave\": \"0.1..0\" }\n"
        "      ],\n"
        "      {},\n"
        "      { \"name\": \"addr\", \"wave\": \"x.3.4x\", \"data\": \"0x10 0x20\" }\n"
        "    ]\n"
        "  ],\n"
        "  \"head\": { \"text\": \"Timing Overview\", \"tick\": 0 },\n"
        "  \"foot\": { \"text\": \"Cycle Index\", \"tock\": 1 },\n"
        "  \"config\": { \"hscale\": 2 }\n"
        "}\n"
        "```\n";
    const QString edgesDoc =
        "```wave\n"
        "{\n"
        "  \"signal\": [\n"
        "    { \"name\": \"<b>CLK</b>\", \"wave\": \"p......\", \"node\": \".a...b.\" },\n"
        "    { \"name\": \"<o>RST</o>\", \"wave\": \"10.....\", \"node\": \".c.....\" },\n"
        "    { \"name\": \"D<sub>0</sub>\", \"wave\": \"x.3..4x\", \"data\": [\"<i>in</i>\", \"out\"], \"node\": \"..d..e.\" }\n"
        "  ],\n"
        "  \"edge\": [\"a->d t_su\", \"c~>d reset\", \"d-|->e hold\", \"a<->b T\"]\n"
        "}\n"
        "```\n";
    const QString regDoc =
        "```wavedrom\n"
        "{\n"
        "  \"reg\": [\n"
        "    { \"bits\": 8, \"name\": \"opcode\", \"type\": 4 },\n"
        "    { \"bits\": 8, \"name\": \"addr\", \"type\": 2 },\n"
        "    { \"bits\": 16, \"name\": \"imm\", \"type\": 5 }\n"
        "  ]\n"
        "}\n"
        "```\n";
    const QString multiDoc =
        "```wave\n"
        "{\"signal\": [{\"name\": \"clk1\", \"wave\": \"P....\"}, {\"name\": \"d1\", \"wave\": \"x=3.x\", \"data\": [\"X\", \"Y\"]}]}\n"
        "```\n\nBetween.\n\n"
        "```wavedrom\n"
        "{\"signal\": [{\"name\": \"clk2\", \"wave\": \"n.|..\"}, {\"name\": \"bus2\", \"wave\": \"4.5..\", \"data\": [\"P\", \"Q\"]}], \"head\": {\"tick\": 10}}\n"
        "```\n";

    webRequests = 0;
    editor.setText(basicDoc);
    const auto basicCard = capture("basic", 1);

    webRequests = 0;
    editor.setText(basicDoc + "\nProse line.\n");
    if (capture("cached-edit", 1, true) != basicCard) qFatal("WaveDrom cache missed on prose edit");

    webRequests = 0;
    editor.zoom(2);
    const auto zoomed = capture("zoom", 1);
    if (zoomed.first.width() <= basicCard.first.width() || zoomed.first.height() <= basicCard.first.height())
        qFatal("WaveDrom zoom did not increase pixel resolution");

    webRequests = 0;
    editor.zoom(0);
    if (capture("unzoom", 1, true) != basicCard) qFatal("WaveDrom unzoom mismatch");

    webRequests = 0;
    editor.setText("```wavedrom\n{ signal: [ }\n```\n");
    capture("error-json", 0);

    webRequests = 0;
    editor.setText(basicDoc);
    if (capture("recovered", 1, true) != basicCard) qFatal("WaveDrom recovery mismatch");

    webRequests = 0;
    editor.setText(groupsDoc);
    capture("groups", 1);

    webRequests = 0;
    editor.setText(edgesDoc);
    capture("edges", 1);

    webRequests = 0;
    editor.setText(regDoc);
    capture("reg", 1);

    webRequests = 0;
    editor.setText(multiDoc);
    capture("multi", 2);
    return 0;
}

static int checkCardCache() {
    QSettings settings;
    settings.setValue("Appearance/mode", "light");
    MarkdownEditor editor;
    editor.resize(720, 460);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *preview = editor.findChild<InplacePreview *>();
    auto sample = [&](const char *phase) {
        settle(450);
        for (int i = 0; i < 250 && preview->isBusy(); ++i) settle(20);
        const auto data = vte::BlockPreviewData::get(editor.document()->findBlockByNumber(2));
        if (!data || data->getPreviewData().size() != 1 || preview->isBusy()) qFatal("Missing %s card", phase);
        const auto *image = data->getPreviewData().first()->getImageData();
        const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
        if (!pixmap) qFatal("Evicted active card");
        const auto ratio = editor.devicePixelRatioF() * 2;
        const auto fill = pixmap->toImage().pixelColor(qRound(7 * ratio), qRound(15 * ratio));
        const auto expected = settings.value("Appearance/mode") == "dark" ? QColor("#262b36") : QColor("#f1f3f6");
        if (fill != expected || pixmap->size() != image->m_imageSize * ratio) qFatal("Incorrect density or theme");
        printf("%s dpi %d scale %.2f size %dx%d id %s pixels %lld historyKiB %lld activeBytes %lld\n", phase,
               editor.logicalDpiY(), editor.devicePixelRatioF(), pixmap->width(), pixmap->height(),
               qPrintable(image->m_imageName), pixmap->cacheKey(), static_cast<qint64>(preview->historyKiB()), preview->activeBytes());
        fflush(stdout);
        return std::make_pair(image->m_imageName, pixmap->cacheKey());
    };
    const QString source = "---\n{\"title\":\"示例\"}\n---\n# Heading\n";
    editor.setText(source);
    const auto initial = sample("initial");
    editor.resize(550, 460);
    if (sample("width").first == initial.first) qFatal("Wrong width identity");
    editor.resize(720, 460);
    if (sample("restore") != initial) qFatal("Did not reuse historical metadata image");
    QSet<QString> keys{initial.first};
    editor.zoom(2);
    keys.insert(sample("zoom").first);
    settings.setValue("editor/fontFamily", "DejaVu Sans");
    editor.reloadSettings();
    keys.insert(sample("font").first);
    settings.setValue("Appearance/mode", "dark");
    editor.reloadSettings();
    keys.insert(sample("dark").first);
    settings.setValue("Appearance/mode", "warm");
    editor.reloadSettings();
    keys.insert(sample("warm").first);
    if (keys.size() != 5) qFatal("Reused a card across styles");
    QString many = source;
    for (int i = 0; i < 18; ++i) many += QString("\n```txt\nsample %1\n```\n").arg(i);
    editor.setText(many);
    const auto first = sample("overflow");
    if (preview->activeBytes() <= 16 * 1024 * 1024 || preview->historyKiB() > 16384 || !preview->historyKiB())
        qFatal("Did not exercise cache eviction");
    editor.setText(many + "\nmore");
    if (sample("retained") != first || preview->findChild<QWebEnginePage *>()) qFatal("Lost active metadata");
    return 0;
}

static int checkArticleCards(const QString &theme, bool web) {
    QSettings().setValue("Appearance/mode", theme);
    QApplication::setCursorFlashTime(0);
    MarkdownEditor editor;
    editor.resize(720, 600);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *edit = editor.getTextEdit();
    auto *preview = editor.findChild<InplacePreview *>();
    int requests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, [&] { ++requests; });
    auto capture = [&](const QString &name, const QString &source, bool fallback = false) {
        requests = 0;
        editor.setText(source);
        edit->moveCursor(QTextCursor::End);
        settle(400);
        for (int i = 0; i < 300 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy() || edit->toPlainText() != source) qFatal("Unstable card source");
        const auto pages = editor.findChildren<QWebEnginePage *>().size();
        int cards = 0;
        for (auto block = editor.document()->firstBlock(); block.isValid(); block = block.next()) {
            const auto data = vte::BlockPreviewData::get(block);
            if (!data) continue;
            for (const auto &entry : data->getPreviewData()) {
                const auto *image = entry->getImageData();
                const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
                if (!pixmap || !pixmap->save(name + QString::number(cards) + ".png")) qFatal("Missing card");
                printf("%s block %d size %dx%d requests %d pages %lld\n", qPrintable(name), block.blockNumber(),
                       image->m_imageSize.width(), image->m_imageSize.height(), requests, static_cast<qint64>(pages));
                fflush(stdout);
                ++cards;
            }
        }
        if (cards != (name == "session" ? 3 : 1) || !edit->grab().save(name + "-view.png"))
            qFatal("Unexpected cards: %s %d", qPrintable(name), cards);
        if ((web || fallback) != bool(pages) || (!web && !fallback && requests))
            qFatal("Wrong card renderer: %s", qPrintable(name));
    };
    const QString toc = "[[toc]]\n\n# Notes\n\n## **标题**\n\n# Notes\n\nEnd";
    const QString alert = "::: alert-info\n检查依赖。\n:::\n\n";
    const QString steps = "::: steps\n1. **★准备环境**\n\n   检查依赖。\n\n2. **下一步**\n\n   打开预览。\n:::\n\n";
    capture("toc", toc);
    capture("changed", QString(toc).replace("标题", "Changed"));
    capture("alert", alert + "End");
    capture("github", "> [!WARNING]\n> 检查 **嵌套 *样式***。\n\nEnd");
    capture("steps", steps + "End");
    capture("tight", "::: steps\n1. First\n2. Second\n:::\n\nEnd");
    capture("session", alert + steps + toc);
    capture("glyph", "[[toc]]\n\n# 中文笔记 🌱\n\n## Notes\n\n## Notes\n\nEnd", true);
    capture("fallback", "::: alert-note\n[" + QString(151, 'a') + "](https://qt.io)\n:::\n\nEnd", true);
    return 0;
}

static int checkCodeCards(const QString &theme) {
    QSettings().setValue("Appearance/mode", theme);
    QApplication::setCursorFlashTime(0);
    MarkdownEditor editor;
    editor.resize(720, 600);
    editor.setLivePreviewMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *edit = editor.getTextEdit();
    auto *preview = editor.findChild<InplacePreview *>();
    int requests = 0;
    QObject::connect(preview, &InplacePreview::renderRequested, [&] { ++requests; });
    auto wait = [&] {
        settle(400);
        for (int i = 0; i < 250 && preview->isBusy(); ++i) settle(20);
        if (preview->isBusy()) qFatal("Code card did not finish");
    };
    auto check = [&](const QString &name, const QString &code) {
        const auto source = "Top\n\n" + code + "\n\nEnd";
        requests = 0;
        editor.setText(source);
        edit->moveCursor(QTextCursor::End);
        wait();
        const auto start = editor.document()->findBlockByNumber(2);
        const auto &ranges = editor.getHighlighter()->getLivePreviewData().m_blockRanges;
        if (ranges.size() != 1 || ranges.first().m_startBlock != 2) qFatal("Unexpected code range");
        const int endLine = ranges.first().m_endBlock;
        qInfo("%s range 2..%d", qPrintable(name), endLine);
        const auto end = editor.document()->findBlockByNumber(endLine);
        const auto data = vte::BlockPreviewData::get(end);
        auto collapsed = [&] { return editor.document()->documentLayout()->blockBoundingRect(start).height() == 0; };
        if (!data || data->getPreviewData().size() != 1 || !collapsed()) qFatal("%s missing card", qPrintable(name));
        const auto *image = data->getPreviewData().first()->getImageData();
        const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
        const bool fallback = name == "long" || name == "cpp";
        if (requests != int(fallback) || bool(editor.findChild<QWebEnginePage *>()) != fallback)
            qFatal("Wrong code renderer: %s", qPrintable(name));
        if (!pixmap || !pixmap->save(name + ".png") || !edit->grab().save(name + "-view.png")) qFatal("Cannot capture code");
        printf("%s size %dx%d requests %d pages %lld\n", qPrintable(name), image->m_imageSize.width(), image->m_imageSize.height(),
               requests, static_cast<qint64>(editor.findChildren<QWebEnginePage *>().size()));
        fflush(stdout);
        for (int i = editor.document()->blockCount() - 1; i > endLine; --i) {
            QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
            QCoreApplication::sendEvent(edit, &up);
        }
        settle(100);
        const int line = edit->textCursor().blockNumber();
        if (collapsed() || line < 2 || line > endLine) qFatal("%s Up did not enter code: %d", qPrintable(name), line);
        auto cursor = QTextCursor(name.startsWith("indent") ? start : start.next());
        cursor.movePosition(QTextCursor::EndOfBlock);
        edit->setTextCursor(cursor);
        edit->insertPlainText("x");
        if (edit->toPlainText().size() != source.size() + 1) qFatal("Missing source edit");
        edit->moveCursor(QTextCursor::End);
        wait();
        if (!collapsed()) qFatal("Leaving code failed");
        edit->undo();
        edit->moveCursor(QTextCursor::End);
        wait();
        if (edit->toPlainText() != source || !collapsed()) qFatal("Undo lost code or card");
    };
    check("indent", "    sample 123\n\n    next\tline");
    check("fence", "```\nsample 123\n\nnext\tline\n```");
    check("label", "```text\nblank\n\nlast\n```");
    check("long", "```txt\n" + QString(250, 'x') + "\n```");
    check("cpp", "```cpp\nint x = 1; /* start\n   end */ return x;\n```");
    return 0;
}

static int checkMetadata() {
    QApplication::setCursorFlashTime(0);
    const QString source = "---\n{\"title\":\"示例\"}\n---\n# Heading\n\nBody";
    for (const QString &mode : {"light", "dark", "warm"}) {
        QSettings().setValue("Appearance/mode", mode);
        MarkdownEditor editor;
        editor.resize(720, 380);
        editor.setLivePreviewMode(true);
        editor.setRenderingActive(true);
        editor.show();
        editor.setText(source);
        auto *edit = editor.getTextEdit();
        auto *preview = editor.findChild<InplacePreview *>();
        edit->moveCursor(QTextCursor::End);
        settle(500);
        for (int i = 0; i < 250 && preview->isBusy(); ++i) settle(20);
        const auto block = editor.document()->findBlockByNumber(2);
        const auto data = vte::BlockPreviewData::get(block);
        if (!data || data->getPreviewData().size() != 1 || preview->isBusy()) qFatal("No metadata card");
        const auto *image = data->getPreviewData().first()->getImageData();
        const auto *pixmap = editor.findImageFromDocumentResourceMgr(image->m_imageName);
        if (!pixmap || !pixmap->save(mode + "-card.png")) qFatal("Cannot capture metadata");
        const auto firstHeight = [&] {
            return editor.document()->documentLayout()->blockBoundingRect(editor.document()->begin()).height();
        };
        if (firstHeight() || !edit->grab().save(mode + "-collapsed.png")) qFatal("Metadata did not collapse");
        const auto size = image->m_imageSize;
        const QPoint point(45, size.height() / 2 + 10);
        QMouseEvent press(QEvent::MouseButtonPress, point, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(edit->viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, point, point, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(edit->viewport(), &release);
        settle(150);
        if (firstHeight() <= 0 || edit->textCursor().blockNumber() != 2 || edit->toPlainText() != source
            || !edit->grab().save(mode + "-expanded.png")) qFatal("Click did not restore metadata source");
        edit->moveCursor(QTextCursor::End);
        settle(150);
        if (firstHeight() || edit->toPlainText() != source) qFatal("Leaving metadata changed source or lost card");
        if (editor.findChild<QWebEnginePage *>()) qFatal("Metadata created a web page");
        printf("%s size %dx%d font %s pages %lld click/restore ok\n", qPrintable(mode), size.width(), size.height(),
               qPrintable(edit->font().toString()), static_cast<qint64>(editor.findChildren<QWebEnginePage *>().size()));
    }
    return 0;
}

static int checkHighlightTransition(bool native) {
    qApp->setProperty("benchmarkKSyntax", native);
    MarkdownEditor editor;
    editor.resize(840, 660);
    editor.setRenderingActive(true);
    editor.show();
    auto *inplace = editor.findChild<InplacePreview *>();
    if (native) {
        // Reload the other configuration, then let a math card initialize the WebChannel.
        qApp->setProperty("benchmarkKSyntax", false);
        editor.reloadSettings();
        bool requested = false;
        QObject::connect(inplace, &InplacePreview::renderRequested, [&] { requested = true; });
        editor.setText("$$\nx^2\n$$\n");
        for (int i = 0; i < 250 && (!requested || inplace->isBusy()); ++i) settle(20);
        if (!requested || inplace->isBusy()) qFatal("Missing math card with KSyntax");
        inplace->highlighted(0, 1, "obsolete");
        printf("ignored web result after native editor reload\n");
    } else {
        QString source;
        for (const auto *lang : {"plain", "plaintext", "text", "txt"})
            source += QString("```%1\nint value = 42; // 文字 <&>\n```\n\n").arg(lang);
        editor.setText(source);
        settle(500);
        if (editor.getHighlighter()->getCodeBlocks().size() != 4 || inplace->findChild<QWebEnginePage *>())
            qFatal("Plain fences created a page or failed to parse");
        auto *edit = editor.getTextEdit();
        edit->moveCursor(QTextCursor::End);
        edit->insertPlainText("```cpp\nint value = 43;\n```\n");
        auto highlighted = [&] { return editor.document()->find("43").block().layout()->formats().size() >= 3; };
        for (int i = 0; i < 250 && !highlighted(); ++i) settle(20);
        if (!highlighted() || !inplace->findChild<QWebEnginePage *>()) qFatal("Missing Prism fallback");
        edit->undo();
        if (edit->toPlainText() != source) qFatal("Fallback lost undo");
        printf("four plain fences: 0 pages, mixed C++: Prism, undo retained\n");
    }
    return 0;
}

static int benchmarkHighlight(bool native, const QString &theme) {
    QApplication::setCursorFlashTime(0);
    QSettings().setValue("Appearance/mode", theme);
    qApp->setProperty("benchmarkKSyntax", native);
    MarkdownEditor editor;
    editor.resize(840, 660);
    editor.setSplitMode(true);
    editor.setRenderingActive(true);
    editor.show();
    auto *edit = editor.getTextEdit();
    auto *backend = editor.findChild<vte::CodeBlockHighlighter *>();
    if (!backend || QByteArray(backend->metaObject()->className()).contains("KSyntax") != native)
        qFatal("Unexpected code highlighter");
    QJsonObject data{{"backend", backend->metaObject()->className()}};
    quint64 stamp = 0;
    QObject::connect(backend, &vte::CodeBlockHighlighter::codeBlockHighlightCompleted,
                     [&](const auto &result) { stamp = result.m_timeStamp; });
    auto load = [&](const QString &source) {
        const auto previous = stamp;
        editor.setText(source);
        for (int i = 0; i < 500 && stamp == previous; ++i) settle(10);
        if (stamp == previous) qFatal("Missing highlight result");
        settle(200);
    };
    QJsonObject cases;
    for (const auto &path : QDir().entryList({"*.md"}, QDir::Files)) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) qFatal("Missing fixture");
        const auto source = QString::fromUtf8(file.readAll());
        load(source);
        if (edit->toPlainText() != source) qFatal("Changed source");
        QJsonArray lines;
        for (auto block = editor.document()->begin(); block.isValid(); block = block.next()) {
            QJsonArray spans;
            for (const auto &range : block.layout()->formats()) {
                const auto &format = range.format;
                spans.append(QJsonArray{range.start, range.length, format.foreground().color().name(),
                                        format.fontWeight(), format.fontItalic(), format.fontUnderline()});
            }
            lines.append(spans);
        }
        cases.insert(path, lines);
        if (!edit->grab().save(path + ".png")) qFatal("Cannot save editor screenshot");
    }
    data.insert("formats", cases);
    load("```cpp\n" + QString("int value = 42; // comment\n").repeated(1000) + "```\n");
    auto cursor = QTextCursor(editor.document()->findBlockByNumber(500));
    cursor.movePosition(QTextCursor::EndOfBlock);
    edit->setTextCursor(cursor);
    edit->ensureCursorVisible();
    settle(100);
    PaintWatch watch;
    edit->viewport()->installEventFilter(&watch);
    QJsonArray timings;
    for (int i = 0; i < 30; ++i) {
        watch.painted = false;
        const auto previous = stamp;
        QElapsedTimer timer;
        timer.start();
        edit->insertPlainText("a");
        while (!watch.painted && timer.elapsed() < 5000) QCoreApplication::processEvents();
        const double paint = timer.nsecsElapsed() / 1e6;
        while (stamp == previous && timer.elapsed() < 5000) settle(1);
        if (!watch.painted || stamp == previous) qFatal("Lost long fence edit");
        timings.append(QJsonArray{paint, timer.nsecsElapsed() / 1e6});
    }
    data.insert("timings", timings);
    qApp->setProperty("benchmarkKSyntax", !native);
    editor.reloadSettings();
    if (backend != editor.findChild<vte::CodeBlockHighlighter *>()) qFatal("Highlighter changed on reload");
    const auto pages = editor.findChildren<QWebEnginePage *>().size();
    if (pages != (native ? 0 : 1)) qFatal("Unexpected page count");
    data.insert("pages", pages);
    printf("%s\n", QJsonDocument(data).toJson(QJsonDocument::Compact).constData());
    return 0;
}

static void checkWindow() {
    auto model = std::make_shared<LargeTextBuffer>();
    const auto line = QString("a string of sample text with enough words to display a test and foo bar abcdefghijklmnopqrstu0123456\n");
    const auto chunk = line.repeated(1000);
    for (int i = 0; i < 1000; ++i) {
        if (!model->appendInitial(chunk)) qFatal("Snapshot failed");
    }
    LargeTextEditor editor(model, nullptr);
    editor.resize(560, 680);
    editor.show();
    settle(50);
    auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}, const QString &text = {}) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers, text);
        QCoreApplication::sendEvent(&editor, &event);
    };
    auto *scroll = editor.findChild<QScrollBar *>("documentScroll");
    scroll->setValue(500000);
    settle(30);
    auto lineAtTop = [&] { return editor.firstLine() + editor.cursorForPosition({0, 0}).blockNumber(); };
    if (lineAtTop() != 500000) qFatal("Wrong top line %lld", static_cast<long long>(lineAtTop()));
    const int middle = 500000 * 101 + 9;
    editor.selectRange(middle, middle);
    settle(50);
    if (editor.textCursor().block().layout()->lineCount() < 2) qFatal("Missing wrapping");
    PaintWatch watch;
    editor.viewport()->installEventFilter(&watch);
    QElapsedTimer timer;
    for (bool insert : {true, false}) {
        for (int i = 0; i < 30; ++i) {
            watch.painted = false;
            timer.restart();
            key(insert ? Qt::Key_Z : Qt::Key_Backspace, {}, insert ? "z" : "\b");
            while (!watch.painted && timer.elapsed() < 5000) QCoreApplication::processEvents();
            if (!watch.painted) qFatal("No paint after key");
            sample(insert ? "insertPaint" : "backspacePaint", timer);
        }
    }
    if (model->size() != 101000000 || model->text(middle - 9, 101) != line) qFatal("Key mismatch");
    QInputMethodEvent preedit("shu", {});
    QCoreApplication::sendEvent(&editor, &preedit);
    if (model->size() != 101000000) qFatal("Unexpected preedit write");
    QInputMethodEvent input;
    input.setCommitString("输入🔍");
    QCoreApplication::sendEvent(&editor, &input);
    if (model->text(middle, 4) != "输入🔍") qFatal("IME commit failed");
    key(Qt::Key_Z, Qt::ControlModifier);
    if (model->size() != 101000000) qFatal("Undo failed");
    key(Qt::Key_End, Qt::ControlModifier);
    if (editor.position() != model->size()) qFatal("End failed");
    key(Qt::Key_Home, Qt::ControlModifier);
    if (editor.position()) qFatal("Home failed");
    editor.selectRange(100, 100000);
    key(Qt::Key_C, Qt::ControlModifier);
    if (QApplication::clipboard()->text() != model->text(100, 99900)) qFatal("Cross-window copy failed");
    key(Qt::Key_X, {}, "x");
    settle(30);
    if (model->size() != 101000000 - 99900 + 1 || model->text(100, 1) != "x")
        qFatal("Selection replacement failed: %lld", static_cast<long long>(model->size()));
    key(Qt::Key_Z, Qt::ControlModifier);
    if (model->size() != 101000000) qFatal("Selection undo failed");
    key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    if (model->size() != 101000000 - 99900 + 1) qFatal("Selection redo failed");
    key(Qt::Key_Z, Qt::ControlModifier);
    editor.selectRange(middle, middle);
    const auto start = editor.cursorRect().center();
    QMouseEvent press(QEvent::MouseButtonPress, start, start, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(editor.viewport(), &press);
    const auto end = start + QPoint(25, 35);
    QMouseEvent move(QEvent::MouseMove, end, end, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(editor.viewport(), &move);
    QMouseEvent release(QEvent::MouseButtonRelease, end, end, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(editor.viewport(), &release);
    if (editor.anchor() != middle || editor.position() <= middle) qFatal("Drag selection failed");
    const auto prior = editor.fontInfo().pointSizeF();
    QWheelEvent zoom(start, start, {}, {0, 120}, Qt::NoButton, Qt::ControlModifier, Qt::ScrollUpdate, false);
    QCoreApplication::sendEvent(editor.viewport(), &zoom);
    settle(40);
    if (editor.fontInfo().pointSizeF() <= prior || editor.anchor() != middle) qFatal("Zoom lost cursor");
    scroll->setValue(999900);
    settle(30);
    if (lineAtTop() != 999900) qFatal("Jump near EOF failed");
    for (int i = 0; i < 400; ++i) {
        QWheelEvent wheel(start, start, {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
        QCoreApplication::sendEvent(editor.viewport(), &wheel);
        QCoreApplication::processEvents();
    }
    if (lineAtTop() >= 999600 || editor.anchor() != middle) qFatal("Wheel stopped at window edge");
    key(Qt::Key_A, Qt::ControlModifier);
    key(Qt::Key_Delete);
    settle(20);
    if (model->size() || editor.position()) qFatal("Delete all failed");
    key(Qt::Key_Z, Qt::ControlModifier);
    if (model->size() != 101000000 || editor.position() != model->size()) qFatal("Undo after delete all");
}

static void profileLayout(const QString &path) {
    PlainTextEditor editor(nullptr);
    editor.resize(900, 680);
    editor.show();
    settle(50);
    QElapsedTimer timer;
    timer.start();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read profile input");
    auto bytes = file.readAll();
    file.close();
    sample("read", timer);
    timer.restart();
    TextEncoding::Format format;
    QString text;
    if (!TextEncoding::decode(bytes, text, format)) qFatal("Decode failed");
    sample("decode", timer);
    bytes.clear();
    timer.restart();
    editor.document()->setPlainText(text);
    sample("document", timer);
    timer.restart();
    QCoreApplication::processEvents();
    sample("initialPaint", timer);
    text.clear();
    PaintWatch watch;
    editor.viewport()->installEventFilter(&watch);
    for (int extra : {0, 4096}) {
        QTextCursor cursor(editor.document()->findBlockByNumber(500000));
        cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::MoveAnchor, 9);
        cursor.insertText(QString(extra, 'z'));
        editor.setTextCursor(cursor);
        for (int width : {560, 1600}) {
            timer.restart();
            editor.resize(width, 680);
            sample(width == 560 ? "resizeNarrow" : "resizeWide", timer);
            editor.centerCursor();
            settle(50);
            const auto block = editor.textCursor().block();
            qInfo("viewport %d chars %d lines %d", editor.viewport()->width(), block.length() - 1, block.layout()->lineCount());
            for (bool insert : {true, false}) {
                const auto name = QByteArray::number(extra + 100) + "-" + QByteArray::number(width) + (insert ? "-insert" : "-backspace");
                for (int i = 0; i < 30; ++i) {
                    watch.painted = false;
                    QKeyEvent event(QEvent::KeyPress, insert ? Qt::Key_Z : Qt::Key_Backspace, Qt::NoModifier, insert ? "z" : "\b");
                    timer.restart();
                    QCoreApplication::sendEvent(&editor, &event);
                    const auto key = timer.nsecsElapsed();
                    while (!watch.painted && timer.elapsed() < 5000) QCoreApplication::processEvents();
                    if (!watch.painted) qFatal("Missing viewport paint");
                    const auto paint = timer.nsecsElapsed();
                    sample(name.constData(), timer);
                    printf("%s-key %.6f 0\n%s-paint %.6f 0\n", name.constData(), key / 1e6, name.constData(), (paint - key) / 1e6);
                }
            }
        }
    }
    timer.restart();
    text = editor.toPlainText();
    sample("snapshot", timer);
    timer.restart();
    if (!TextEncoding::encode(text, format, bytes)) qFatal("Encode failed");
    sample("encode", timer);
    timer.restart();
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) qFatal("Save failed");
    sample("commit", timer);
    if (bytes.size() != 101000000 + 4096) qFatal("Lost text");
}

static void checkResume(EditorWorkspace *workspace, const QString &other) {
    auto *editor = workspace->activeEditor();
    auto *edit = editor->getTextEdit();
    auto *inplace = editor->findChild<InplacePreview *>();
    const auto id = workspace->currentNoteId();
    QObject observer;
    QStringList requests;
    bool published = false;
    QObject::connect(inplace, &InplacePreview::renderRequested, &observer, [&](const QString &request) {
        requests.append(request);
    });
    QObject::connect(editor->getPreviewMgr(), &vte::PreviewMgr::previewDataUpdated, &observer,
                     [&](vte::PreviewData::Source source, const QVector<QTextBlock> &blocks) {
        if (source == vte::PreviewData::MathBlock && !blocks.isEmpty()) published = true;
    });
    auto mode = [&](const char *name) { workspace->findChild<QPushButton *>(name)->click(); };
    mode("previewMode");
    editor->setText(QString("paragraph\n\n").repeated(50) + "```cpp\nint value = 42;\n```\n\n$$\nx^2\n$$\n");
    settle(400);
    mode("splitMode");
    const auto selection = editor->document()->find("value");
    edit->setTextCursor(selection);
    edit->verticalScrollBar()->setValue(edit->verticalScrollBar()->maximum());
    auto colored = [&] { return selection.block().layout()->formats().size() >= 3; };
    for (int i = 0; i < 250 && !colored(); ++i) settle(20);
    if (!colored() || !requests.isEmpty()) qFatal("Expected code highlighting only in split mode");
    mode("editMode");
    settle(600);
    for (int i = 0; i < 250 && inplace->isBusy(); ++i) settle(20);
    if (!published || requests.isEmpty()) qFatal("Missing formula after split");
    settle(350);
    edit->verticalScrollBar()->setValue(edit->verticalScrollBar()->maximum() / 2);
    settle(100);
    const auto line = editor->topSourceLine();
    QPointer<QWebEnginePage> oldPage = inplace->findChild<QWebEnginePage *>();
    if (!oldPage) qFatal("Missing page for initial formula");
    const auto old = QJsonDocument::fromJson(requests.last().toUtf8()).object();
    workspace->openExternalFile(other);
    requests.clear();
    published = false;
    editor->document()->find("x^2").insertText("x^3");
    settle(350);
    editor->document()->find("x^3").insertText("x^4");
    settle(350);
    if (inplace->isBusy() || !requests.isEmpty() || published) qFatal("Rendered background formula");
    if (oldPage) qFatal("Background tab retained its page");
    QObject::connect(inplace, &InplacePreview::renderRequested, &observer, [&] {
        if (requests.size() == 1) inplace->rendered(old["generation"].toInt(), old["index"].toInt(), {}, 0, 0, "obsolete");
    });
    workspace->openNote(id);
    for (int i = 0; i < 250 && (!published || inplace->isBusy()); ++i) settle(20);
    if (!published || inplace->isBusy() || requests.size() != 1 || !requests.first().contains("x^4"))
        qFatal("Expected only latest formula after resume");
    if (edit->textCursor().selectedText() != "value" || line <= 0 || editor->topSourceLine() != line)
        qFatal("Lost selection or top line on resume (%d -> %d)", line, editor->topSourceLine());
    edit->undo();
    if (!editor->getText().contains("x^3")) qFatal("Lost undo history on resume");
    qInfo("Resumed split highlighting, latest formula, selection, line %d and undo", line);

    edit->redo();
    workspace->refresh(true);
    workspace->refresh(false);
    settle(500);
    if (!editor->getText().contains("x^4") || requests.size() != 1 || inplace->isBusy())
        qFatal("Did not reuse unchanged formula");
    workspace->refresh(true);
    QSettings().setValue("Appearance/mode", "dark");
    workspace->reloadSettings();
    settle(300);
    if (inplace->isBusy() || inplace->findChild<QWebEnginePage *>()) qFatal("Suspended editor rendered after theme change");
    published = false;
    requests.clear();
    workspace->refresh(false);
    for (int i = 0; i < 250 && (!published || inplace->isBusy()); ++i) settle(20);
    if (!published || inplace->isBusy() || requests.size() != 1 || !requests.first().contains("x^4")
        || !QJsonDocument::fromJson(requests.first().toUtf8()).object()["dark"].toBool())
        qFatal("Missing dark formula after resuming workspace");
    editor->document()->find("x^4").insertText("x^5");
    workspace->refresh(true);
    QPointer<InplacePreview> guard = inplace;
    workspace->removeDocuments({id});
    settle(300);
    if (guard || requests.size() != 1) qFatal("Suspended tab survived closing or rendered stale request");
    qInfo("Released page, rejected stale callbacks, restored dark theme and closed suspended editor");
}

static void replay(EditorWorkspace *workspace, QTextDocument *document, const QString &path) {
    QTextCursor cursor(document);
    if (path.endsWith(".txt")) {
        cursor.insertText("lead\n");
        document->undo();
        document->redo();
        if (!workspace->saveExternalFilesAndSync()) qFatal("Failed to save text");
        return;
    }

    QRandomGenerator random(42);
    QString expected = document->toPlainText();
    const QStringList fragments{"a", "文字", "\n", "## title\n", "**x**", ""};
    for (int i = 0; i < 300; ++i) {
        const auto before = expected;
        const int start = random.bounded(static_cast<int>(expected.size()) + 1);
        const int count = random.bounded(qMin(5, static_cast<int>(expected.size()) - start) + 1);
        auto text = fragments.at(random.bounded(static_cast<int>(fragments.size())));
        if (expected.mid(start, count) == text) text += "x";
        cursor.setPosition(start);
        cursor.setPosition(start + count, QTextCursor::KeepAnchor);
        cursor.beginEditBlock();
        cursor.insertText(text);
        cursor.endEditBlock();
        expected.replace(start, count, text);
        if (document->toPlainText() != expected) qFatal("Edit mismatch at %d", i);
        document->undo();
        if (document->toPlainText() != before) qFatal("Undo mismatch at %d", i);
        document->redo();
        if (document->toPlainText() != expected) qFatal("Redo mismatch at %d", i);
    }
    QFile file(path);
    if (!workspace->saveExternalFilesAndSync() || !file.open(QIODevice::ReadOnly) || file.readAll() != expected.toUtf8()) {
        qFatal("Saved Markdown differs from reference");
    }

    const auto id = workspace->currentNoteId();
    auto *highlighter = workspace->activeEditor()->getHighlighter();
    QString heading;
    const auto connection = QObject::connect(highlighter, &vte::MarkdownHighlighter::headingsUpdated,
                                              [&](const QVector<vte::md::HeadingInfo> &headings) {
        heading = headings.isEmpty() ? QString() : headings.first().m_title;
    });
    for (int i = 0; i < 6; ++i) {
        cursor.select(QTextCursor::Document);
        cursor.insertText(QString("# Revision %1\n").arg(i));
        highlighter->updateHighlight();
        highlighter->updateHighlight();
    }
    const auto other = path + ".md";
    if (!QFile::copy(path, other)) qFatal("Cannot create second document");
    workspace->openExternalFile(other);
    const auto otherId = workspace->currentNoteId();
    workspace->openNote(id, true);
    workspace->removeDocuments({otherId});
    for (int i = 0; i < 100 && heading != "Revision 5"; ++i) settle(20);
    QObject::disconnect(connection);
    if (heading != "Revision 5") qFatal("Outdated heading after switching editors");

    auto *editor = workspace->activeEditor();
    const auto source = editor->getText();
    const auto position = editor->getTextEdit()->textCursor().position();
    editor->zoom(1);
    settle(100);
    editor->zoom(-1);
    settle(100);
    if (editor->getText() != source || editor->getTextEdit()->textCursor().position() != position) {
        qFatal("Zoom moved the cursor or changed the source");
    }

    QImage image(12, 12, QImage::Format_RGB32);
    image.fill(Qt::green);
    if (!image.save(path + ".png")) qFatal("Cannot write preview fixture");
    const auto sampleText = QString("# Heading\n\n[link](local.md) $x^2$\n\n![picture](%1.png)\n\n"
                                    "| a | b |\n|---|---|\n| 1 | 2 |\n\n").arg(QFileInfo(path).fileName());
    editor->setText(sampleText);
    settle(500);
    int publications = 0;
    const auto counter = QObject::connect(highlighter, &vte::MarkdownHighlighter::previewElementsUpdated,
                                           [&] { ++publications; });
    auto *edit = editor->getTextEdit();
    edit->moveCursor(QTextCursor::End);
    edit->insertPlainText("tail");
    for (bool live : {true, false}) {
        editor->setLivePreviewMode(live);
        settle(750);
        if (editor->getText() != sampleText + "tail" || !document->isUndoAvailable()) {
            qFatal("Mode switch modified Markdown or lost undo history");
        }
    }
    QObject::disconnect(counter);
    if (!publications) qFatal("Preview was not refreshed");
    qInfo("Preview publications %d", publications);
    edit->undo();
    if (editor->getText() != sampleText) qFatal("Undo after preview switch failed");
    checkResume(workspace, other);
}

static void checkSource(EditorWorkspace *workspace, QTextDocument *document, const QString &path) {
    auto *highlighter = document->findChild<SourceHighlighter *>();
    auto *outline = workspace->outlinePanel()->findChild<QTreeWidget *>("outline");
    if (!highlighter || !highlighter->providesOutline(path) || !outline) qFatal("Source editor is not using a shared tree");
    QTextCursor cursor = document->find("sample");
    cursor.insertText("updated");
    QTextDocument reference(document->toPlainText());
    SourceHighlighter fresh(&reference, path, false);
    for (int i = 0; i < 100; ++i) {
        if (highlighter->outline().supported && fresh.outline().supported && outline->topLevelItemCount() &&
            outline->topLevelItem(0)->text(0) == "updated") break;
        settle(20);
    }
    const auto &symbols = highlighter->outline().symbols;
    const auto full = SourceOutline::parse(path, reference.toPlainText());
    if (symbols.isEmpty() || symbols.first().name != "updated" || symbols.first().line != 1 ||
        symbols.size() != full.symbols.size() || !outline->topLevelItemCount() ||
        outline->topLevelItem(0)->text(0) != "updated") qFatal("Incorrect source outline");
    for (int i = 0; i < symbols.size(); ++i) {
        const auto &a = symbols.at(i);
        const auto &b = full.symbols.at(i);
        if (a.name != b.name || a.kind != b.kind || a.line != b.line || a.parent != b.parent) qFatal("Outline mismatch");
    }
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        const auto other = reference.findBlockByNumber(block.blockNumber());
        if (block.layout()->formats() != other.layout()->formats()) qFatal("Highlight mismatch in %s", qPrintable(path));
    }

    const auto id = workspace->currentNoteId();
    const auto other = path + ".cpp";
    QFile large(other);
    if (!large.open(QIODevice::WriteOnly)) qFatal("Cannot create pending source document");
    large.write(QByteArray("int waiting() { return 1; }\n").repeated(5000));
    large.close();
    workspace->openExternalFile(other);
    const auto otherId = workspace->currentNoteId();
    settle(110);
    workspace->openNote(id);
    workspace->removeDocuments({otherId});
    highlighter->setDark(true);
    highlighter->setDark(false);
    highlighter->setDark(true);
    cursor.movePosition(QTextCursor::Start);
    cursor.insertText("\n");
    QTextDocument darkReference(document->toPlainText());
    SourceHighlighter dark(&darkReference, path, true);
    for (int i = 0; i < 100 && (!highlighter->outline().supported || !dark.outline().supported); ++i) settle(20);
    if (highlighter->outline().symbols.isEmpty() || highlighter->outline().symbols.first().line != 2) qFatal("Stale source version");
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        const auto otherBlock = darkReference.findBlockByNumber(block.blockNumber());
        if (block.layout()->formats() != otherBlock.layout()->formats()) qFatal("Stale theme in %s", qPrintable(path));
    }
}

static void checkTodos() {
    NotebookStore store;
    QString error;
    auto &book = store.notebooks.emplaceBack();
    QElapsedTimer timer;
    timer.start();
    if (!NotebookStore::readNotebook("todo", book, &error)) qFatal("Todo load: %s", qPrintable(error));
    sample("load", timer);
    TodoWorkspace workspace(store);
    workspace.resize(1000, 640);
    workspace.setNotebook(book.id, true);
    auto *list = workspace.findChild<QTreeWidget *>("todoList");
    auto *sort = workspace.findChild<QComboBox *>("todoSort");
    auto *priority = workspace.findChild<QComboBox *>("todoPriority");
    auto firstId = [&] { return list->topLevelItem(0)->data(0, Qt::UserRole).toInt(); };
    workspace.show();
    for (int mode = 0; mode < 3; ++mode) {
        timer.restart();
        sort->setCurrentIndex(mode);
        if (mode == 1) sample("firstCreated", timer);
        for (int i = 0; i < 4; ++i) {
            timer.restart();
            workspace.refresh();
            sample(mode == 0 ? "priority" : mode == 1 ? "created" : "due", timer);
            if (list->topLevelItemCount() != 20 || firstId() != (mode == 0 ? 2 : mode == 1 ? 299 : 1))
                qFatal("Unexpected todo order");
            if (mode == 1 && list->topLevelItem(1)->data(0, Qt::UserRole).toInt() != 599) qFatal("Unstable date sort");
        }
    }
    workspace.setSearch("task 9999");
    timer.restart();
    workspace.refresh();
    sample("filter", timer);
    if (list->topLevelItemCount() != 1 || firstId() != 9999) qFatal("Todo filter failed");
    workspace.setSearch({});
    sort->setCurrentIndex(1);
    workspace.refresh();
    list->setCurrentItem(list->topLevelItem(0));
    int created = 0;
    QObject::connect(list->model(), &QAbstractItemModel::rowsInserted, [&](const QModelIndex &, int start, int end) {
        created += end - start + 1;
    });
    QObject::connect(&workspace, &TodoWorkspace::saveRequested, [&] {
        QElapsedTimer save;
        save.start();
        if (!store.save(&error)) qFatal("Todo save: %s", qPrintable(error));
        sample("persist", save);
        timer.restart();
    });
    priority->setCurrentIndex(0);
    sample("priorityRefresh", timer);
    qInfo("Todo rows inserted after priority update: %d", created);
    if (created || firstId() != 299) qFatal("Unexpected row change");
    Notebook restored;
    if (!NotebookStore::readNotebook("todo", restored, &error) || restored.notes.size() != 10000 ||
        restored.notes[299].metadata["priority"].toInt() != 0 || restored.notes[299].content != "description")
        qFatal("Todo persistence failed");
    sort->setCurrentIndex(0);
    const auto date = QDateTime(QDate(2022, 1, 1), QTime(12, 0));
    for (int i = 0; i < book.notes.size(); ++i) {
        book.notes[i].metadata["created"] = date.addSecs(i).toString(Qt::ISODate);
    }
    book.notes.last().metadata["created"] = "invalid";
    book.id = "unique";
    workspace.setNotebook(book.id, true);
    workspace.refresh();
    timer.restart();
    sort->setCurrentIndex(1);
    sample("uniqueFirst", timer);
    timer.restart();
    workspace.refresh();
    sample("uniqueRepeat", timer);
    if (firstId() != 9998) qFatal("Invalid or stale creation timestamp");
    sort->setCurrentIndex(0);
    list->setCurrentItem(list->topLevelItem(0));
    const auto id = list->currentItem()->data(0, Qt::UserRole);
    QObject::disconnect(&workspace, &TodoWorkspace::saveRequested, nullptr, nullptr);
    priority->setCurrentIndex(0);
    const auto rank = std::count_if(book.notes.cbegin(), book.notes.cend(), [&](const Note &note) {
        return note.metadata["priority"].toInt() > 0 || note.id.toInt() < id.toInt();
    });
    if (list->currentItem()->data(0, Qt::UserRole) != id || list->indexOfTopLevelItem(list->currentItem()) != rank % 20)
        qFatal("Priority sort lost selected item");
}

static void checkFind() {
    QMainWindow host;
    SearchResultsDock dock(&host);
    QPlainTextEdit editor(&host);
    host.setCentralWidget(&editor);
    host.show();
    editor.setPlainText(QString("foo bar\n").repeated(100000));
    editor.show();
    FindReplaceDialog::openFor(&editor, true);
    auto *dialog = editor.findChild<FindReplaceDialog *>();
    auto *query = dialog->findChild<QComboBox *>("findText");
    auto *status = dialog->findChild<QLabel *>("findResult");
    auto action = [&](int i) { dialog->findChild<QPushButton *>(QString("findAction%1").arg(i))->click(); };
    query->setEditText("foo");
    QElapsedTimer elapsed;
    elapsed.start();
    action(1);
    sample("first", elapsed);
    if (editor.textCursor().selectionStart() || !status->text().contains("100000")) qFatal("Wrong initial match");
    for (int i = 0; i < 30; ++i) {
        elapsed.restart();
        action(1);
        sample("next", elapsed);
    }
    elapsed.restart();
    query->setEditText("bar");
    sample("invalidate", elapsed);
    elapsed.restart();
    action(2);
    sample("count", elapsed);
    if (!status->text().contains("100000")) qFatal("Wrong count");
    elapsed.restart();
    action(3);
    sample("results", elapsed);
    auto *tree = dock.findChild<QTreeWidget *>("findResults");
    if (!tree || tree->topLevelItem(0)->childCount() != 100000) qFatal("Missing search rows");
    auto *last = tree->topLevelItem(0)->child(99999);
    if (!last->text(0).contains("100000") || last->toolTip(0) != "bar" || last->data(0, Qt::UserRole).toInt() != 799996)
        qFatal("Invalid result row");
    editor.setPlainText("foo FOO foo\nx foo\n");
    if (!last->isDisabled()) qFatal("Old results still active");
    query->setEditText("foo");
    action(0);
    if (editor.textCursor().selectionStart() != 14) qFatal("Backward wrap failed");
    dialog->findChild<QCheckBox *>("matchCase")->setChecked(true);
    dialog->findChild<QComboBox *>("searchMode")->setCurrentIndex(2);
    query->setEditText("(?=foo)");
    editor.moveCursor(QTextCursor::Start);
    action(1);
    action(1);
    if (editor.textCursor().position() != 8) qFatal("Empty match did not advance");
    action(0);
    if (editor.textCursor().position()) qFatal("Backward empty match failed");
    query->setEditText("(fo)o");
    dialog->findChild<QComboBox *>("replaceText")->setEditText("$1x");
    action(5);
    if (editor.toPlainText() != "fox FOO fox\nx fox\n") qFatal("Capture substitution failed");
    action(2);
    if (!status->text().contains('0')) qFatal("Stale count after replace");
    editor.undo();
    action(2);
    if (!status->text().contains('3')) qFatal("Stale count after undo");
    dialog->findChild<QComboBox *>("searchMode")->setCurrentIndex(0);
    query->setEditText("foo");
    dialog->findChild<QComboBox *>("replaceText")->setEditText("bar");
    action(5);
    if (editor.toPlainText() != "bar FOO bar\nx bar\n") qFatal("Literal replacement failed");
    editor.setPlainText("中文🔍 abc 中文🔍");
    query->setEditText("中文🔍");
    action(2);
    if (!status->text().contains('2')) qFatal("Unicode search failed");

    auto buffer = std::make_shared<LargeTextBuffer>();
    const QString prefix = QString("012345678\n").repeated(6553) + "1234";
    const auto original = prefix + "foobar\n" + prefix + "foobar";
    if (!buffer->appendInitial(original)) qFatal("Search fixture");
    LargeTextEditor large(buffer, &host);
    large.show();
    FindReplaceDialog::openFor(&large, true);
    dialog = large.findChild<FindReplaceDialog *>();
    query = dialog->findChild<QComboBox *>("findText");
    query->setEditText("foobar");
    action(1);
    if (large.anchor() != 65534 || large.position() != 65540) qFatal("Cross-span literal");
    action(1);
    if (large.position() != original.size()) qFatal("Next window");
    action(3);
    auto *largeTree = qobject_cast<QTreeWidget *>(dock.findChild<QTabWidget *>()->currentWidget());
    if (!largeTree || largeTree->topLevelItem(0)->childCount() != 2) qFatal("Large result count");
    auto *row = largeTree->topLevelItem(0)->child(0);
    large.selectRange(0, 0);
    if (row->isDisabled() || !row->text(0).contains("6554")) qFatal("Scrolled result lost");
    dialog->findChild<QComboBox *>("searchMode")->setCurrentIndex(2);
    query->setEditText("(foo)bar");
    dialog->findChild<QComboBox *>("replaceText")->setEditText("$1x");
    action(5);
    if (!row->isDisabled() || buffer->text(0, buffer->size()) != QString(original).replace("foobar", "foox"))
        qFatal("Large replace all");
    QKeyEvent undo(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier);
    QCoreApplication::sendEvent(&large, &undo);
    if (buffer->text(0, buffer->size()) != original) qFatal("Large replace undo");
    large.selectRange(100, 100000);
    FindReplaceDialog::openFor(&large, true);
    dialog->findChild<QCheckBox *>("inSelection")->setChecked(true);
    dialog->findChild<QComboBox *>("searchMode")->setCurrentIndex(0);
    query->setEditText("foobar");
    action(5);
    if (buffer->text(0, buffer->size()) != QString(original).replace(65534, 6, "$1x")) qFatal("Scoped replacement");
}

static void checkSearch(MainWindow &window, EditorWorkspace *workspace, bool cancel) {
    auto *tree = window.findChild<QTreeWidget *>("noteTree");
    auto *search = window.findChild<QLineEdit *>("search");
    workspace->activeEditor()->getTextEdit()->insertPlainText("needle ");
    QElapsedTimer elapsed;
    bool found = false;
    QElapsedTimer delivery;
    const auto connection = QObject::connect(tree->model(), &QAbstractItemModel::rowsInserted, [&](const QModelIndex &parent) {
        if (found || parent.isValid()) return;
        found = true;
        if (cancel) {
            delivery.start();
            QTimer::singleShot(0, search, [&] {
                search->setText("needle");
                sample("cancel", delivery);
            });
        } else sample("firstRow", elapsed);
    });
    elapsed.start();
    search->setText("hello");
    if (!cancel) {
        while (tree->topLevelItemCount() != 4000 && elapsed.elapsed() < 10000) settle(2);
        sample("allRows", elapsed);
        QObject::disconnect(connection);
        if (!found || tree->topLevelItemCount() != 4000) qFatal("Missing notebook matches");
        return;
    }
    settle(1100);
    QObject::disconnect(connection);
    if (tree->topLevelItemCount() != 1 || tree->topLevelItem(0)->data(0, Qt::UserRole) != workspace->currentNoteId())
        qFatal("Cancelled search or unsaved match incorrect");
}

static void checkDirectory(MainWindow &window, EditorWorkspace *workspace) {
    auto *tree = window.findChild<QTreeWidget *>("noteTree");
    auto *editor = workspace->activeEditor();
    if (!editor || !tree) qFatal("No restored editor");
    int rebuilds = 0;
    const auto connection = QObject::connect(tree->model(), &QAbstractItemModel::modelReset, [&] { ++rebuilds; });
    auto *edit = editor->getTextEdit();
    const auto path = QUrl(workspace->currentNoteId()).toLocalFile();
    auto write = [&](const QByteArray &data) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) qFatal("Cannot update file");
    };
    auto read = [&] {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read file");
        return file.readAll();
    };
    auto waitForWatcher = [&](const char *operation) {
        QTimer heartbeat;
        QElapsedTimer clock;
        qint64 longest = 0;
        clock.start();
        QObject::connect(&heartbeat, &QTimer::timeout, [&] {
            longest = qMax(longest, clock.nsecsElapsed());
            clock.restart();
        });
        heartbeat.start(5);
        settle(650);
        qInfo("watch %s resets %d", operation, rebuilds);
        printf("%s %.6f 0\n", operation, longest / 1e6);
        rebuilds = 0;
    };
    edit->insertPlainText("autosaved");
    auto timers = window.findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
    const auto it = std::find_if(timers.begin(), timers.end(), [](QTimer *timer) {
        return timer->isActive() && timer->isSingleShot() && timer->interval() == 5000;
    });
    if (it == timers.end()) qFatal("No pending autosave");
    (*it)->stop();
    QElapsedTimer save;
    save.start();
    QMetaObject::invokeMethod(*it, "timeout");
    sample("autosave", save);
    if (!read().contains("autosaved")) qFatal("Autosave failed");
    waitForWatcher("afterSave");
    write("external");
    waitForWatcher("external");
    if (editor->getText() != "external") qFatal("Missed external update");
    NotebookStore store;
    QString error;
    if (!store.load(&error)) qFatal("Cannot load scan reference");
    auto &book = *store.notebook("sample");
    book.fileOrder = {{"d1/n9.md", 0}, {"d2/n8.md", 0}, {"d1/n7.md", 1}};
    if (!NotebookStore::scanDirectory(book, &error)) qFatal("Cannot order notebook");
    auto reference = book;
    edit->insertPlainText("unsaved");
    const auto unsaved = editor->getText();
    for (int i = 1; i <= 20; ++i) {
        if (!QFile::rename(QString("book/d0/n%1.md").arg(i), QString("book/d1/moved%1.md").arg(i))) qFatal("Move failed");
    }
    if (!QFile::rename(path, path + ".moved")) qFatal("Rename failed");
    waitForWatcher("move");
    if (workspace->activeEditor() != editor || editor->getText() != unsaved ||
        tree->findItems("moved1.md", Qt::MatchExactly | Qt::MatchRecursive).size() != 1 ||
        tree->findItems("n0.md.moved", Qt::MatchExactly | Qt::MatchRecursive).size() != 1)
        qFatal("Move lost documents or edits");
    const QDir root(book.path);
    if (!NotebookStore::scanDirectory(book, &error, false, {root.filePath("d0"), root.filePath("d1")}) ||
        !NotebookStore::scanDirectory(reference, &error) || book.notes.size() != reference.notes.size() ||
        book.fileOrder != reference.fileOrder || book.loadedDirectories != reference.loadedDirectories)
        qFatal("Partial scan metadata differs");
    for (int i = 0; i < book.notes.size(); ++i) {
        const auto &a = book.notes.at(i);
        const auto &b = reference.notes.at(i);
        if (a.id != b.id || a.path != b.path || a.parentId != b.parentId || a.metadata != b.metadata)
            qFatal("Scan order differs at %d", i);
    }
    book.type = reference.type = "ebook";
    book.config["autoNumberChapters"] = reference.config["autoNumberChapters"] = true;
    if (NotebookStore::chapterTitles(book) != NotebookStore::chapterTitles(reference)) qFatal("Chapter order differs");
    QObject::disconnect(connection);
}

static void prepareSession() {
    NotebookStore store;
    auto &todo = store.notebooks.emplaceBack();
    todo.type = "todo";
    todo.id = "todo";
    todo.name = "Todos";
    todo.path = QDir::current().absoluteFilePath("todo");
    auto &book = store.notebooks.emplaceBack();
    book.type = "normal";
    book.id = "sample";
    book.name = "Sample";
    book.path = QDir::current().absoluteFilePath("book");
    QString error;
    if (!NotebookStore::scanDirectory(book, &error) || book.notes.size() != 4100 || !store.save(&error))
        qFatal("Cannot prepare notebook: %s", qPrintable(error));
    QStringList ids;
    for (int i = 0; i < 8; ++i) ids << QUrl::fromLocalFile(book.path + QString("/d%1/n0.md").arg(i)).toString();
    QSettings settings;
    settings.setValue("session/notebookId", book.id);
    settings.setValue("session/openNotes", ids);
    settings.setValue("session/noteId", ids.first());
}

int benchmarkPreview();
int benchmarkNativePreview();
int benchmarkInplace();
int riskProbe();
int probeSitePreview();
int probeBookArchive();
int probeBookDisplay();
int probeMermaid();
int probeIconPreview(const QString &mode);
int probePdfLayout();
int captureSnapshots(const QString &name);
int previewCycles();
int previewTabs(const QString &kind, int count, const QElapsedTimer &startup);
int probeArticleCache();
int probeReadingTasks(const QString &backend);
int probeReadingActions(const QString &backend);
int probeReadingModes(const QString &backend);
int probeReadingGraphics(const QString &backend);
int probeReadingPlantUml(const QString &backend);
int probeReadingPyplot(const QString &backend);
int probeReadingGraphviz(const QString &backend);
int probeReadingLayerArch(const QString &backend);
int probeReadingPlot(const QString &backend);
int probeReadingFunctionPlot(const QString &backend);
int probeReadingFlowchart(const QString &backend);
int probeReadingWaveDrom(const QString &backend);
int probeReadingMermaidFlow(const QString &backend);
int probeReadingMarkmap(const QString &backend, const QString &variant);
int probeReadingFind(const QString &backend);
int probeReadingPosition(const QString &backend);
int probeHeadings(const QString &backend);
int probeReadingScroll(const QString &backend);
int probeReadingWorkspace(const QString &backend);
int probeReading(const QString &backend, const QString &theme, int width, const QString &sample);
int probeArticles(bool filters, bool forceWeb);
int probePyplotExport(bool forceWeb);
int benchmarkExport(const QString &format);
int probePdfReader();
int benchmarkReader(const QString &format);
int benchmarkWindow(const QString &path, bool paged);

int main(int argc, char **argv) {
    QElapsedTimer timer;
    timer.start();
    const auto launchNs = std::chrono::steady_clock::now().time_since_epoch();
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QCoreApplication::setApplicationName("qsnote-perf");
    QCoreApplication::setOrganizationName("qsnote-test");
    EbookReader::registerBookScheme();
    if (argc > 1 && (QString::fromLocal8Bit(argv[1]) == "reading-graphics"
                     || QString::fromLocal8Bit(argv[1]) == "reading-plantuml"
                     || QString::fromLocal8Bit(argv[1]) == "reading-pyplot"
                     || QString::fromLocal8Bit(argv[1]) == "reading-graphviz"
                     || QString::fromLocal8Bit(argv[1]) == "reading-layer-arch"
                     || QString::fromLocal8Bit(argv[1]) == "reading-plot"
                     || QString::fromLocal8Bit(argv[1]) == "reading-function-plot"
                     || QString::fromLocal8Bit(argv[1]) == "reading-flowchart"
                     || QString::fromLocal8Bit(argv[1]) == "reading-wavedrom"
                     || QString::fromLocal8Bit(argv[1]) == "reading-mermaid-flow"
                     || QString::fromLocal8Bit(argv[1]) == "reading-markmap"))
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QSettings().setValue("General/checkUpdatesOnStartup", false);
    const auto mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    if (mode == "pdf-reader") return probePdfReader();
    if (mode == "pdf" || mode == "chm" || mode == "epub-reader") return benchmarkReader(mode.section('-', 0, 0));
    if (mode == "reading-tasks" && argc == 3) return probeReadingTasks(argv[2]);
    if (mode == "reading-actions" && argc == 3) return probeReadingActions(argv[2]);
    if (mode == "reading-modes" && argc == 3) return probeReadingModes(argv[2]);
    if (mode == "reading-graphics" && argc == 3) return probeReadingGraphics(argv[2]);
    if (mode == "reading-plantuml" && argc == 3) return probeReadingPlantUml(argv[2]);
    if (mode == "reading-pyplot" && argc == 3) return probeReadingPyplot(argv[2]);
    if (mode == "reading-graphviz" && argc == 3) return probeReadingGraphviz(argv[2]);
    if (mode == "reading-layer-arch" && argc == 3) return probeReadingLayerArch(argv[2]);
    if (mode == "reading-plot" && argc == 3) return probeReadingPlot(argv[2]);
    if (mode == "reading-function-plot" && argc == 3) return probeReadingFunctionPlot(argv[2]);
    if (mode == "reading-flowchart" && argc == 3) return probeReadingFlowchart(argv[2]);
    if (mode == "reading-mermaid-flow" && argc == 3) return probeReadingMermaidFlow(argv[2]);
    if (mode == "reading-markmap" && argc >= 3) return probeReadingMarkmap(argv[2], app.arguments().value(3));
    if (mode == "reading-wavedrom" && argc == 3) return probeReadingWaveDrom(argv[2]);
    if (mode == "reading-find" && argc == 3) return probeReadingFind(argv[2]);
    if (mode == "reading-position" && argc == 3) return probeReadingPosition(argv[2]);
    if (mode == "reading-headings" && argc == 3) return probeHeadings(argv[2]);
    if (mode == "reading-scroll" && argc == 3) return probeReadingScroll(argv[2]);
    if (mode == "reading-workspace" && argc == 3) return probeReadingWorkspace(argv[2]);
    if (mode == "reading" && argc == 6) return probeReading(argv[2], argv[3], QString::fromLatin1(argv[4]).toInt(), argv[5]);
    if (mode == "article-cache") return probeArticleCache();
    if (mode == "article-probe") return probeArticles(false, true);
    if (mode == "article-filter" || mode == "article-filter-web") return probeArticles(true, mode == "article-filter-web");
    if (mode == "pyplot-export" || mode == "pyplot-export-web") return probePyplotExport(mode == "pyplot-export-web");
    if (mode == "chm-export") return benchmarkExport("chm");
    if (mode == "site" || mode == "html" || mode == "epub") return benchmarkExport(mode);
    if (argc == 3 && QString::fromLocal8Bit(argv[2]).startsWith("prototype"))
        return benchmarkWindow(mode, QString::fromLocal8Bit(argv[2]) == "prototype-paged");
    if (argc == 3 && QString::fromLocal8Bit(argv[2]) == "layout") {
        profileLayout(mode);
        return 0;
    }
    if (mode == "windowed") {
        checkWindow();
        return 0;
    }
    if (mode == "todo") {
        checkTodos();
        return 0;
    }
    if (mode == "snapshots" && argc == 3) return captureSnapshots(QString::fromLocal8Bit(argv[2]));
    if (mode == "plant-cards") return checkPlantCards();
    if (mode == "pyplot-cards") return checkPyplotCards();
    if (mode == "graphviz-cards" && argc == 3) return checkGraphvizCards(QString::fromLocal8Bit(argv[2]));
    if (mode == "layer-arch-cards") return checkLayerArchCards(argc == 3 && QString::fromLocal8Bit(argv[2]) == "web");
    if (mode == "plot-cards") return checkPlotCards(argc == 3 && QString::fromLocal8Bit(argv[2]) == "web");
    if (mode == "function-plot-cards") return checkFunctionPlotCards(argc == 3 && QString::fromLocal8Bit(argv[2]) == "web");
    if (mode == "flowchart-cards") return checkFlowchartCards(argc == 3 && QString::fromLocal8Bit(argv[2]) == "web");
    if (mode == "wavedrom-cards" || mode == "markmap-cards" || mode == "markmap-rich-cards" || mode == "markmap-theme-cards" || mode == "mermaid-flow-cards" || mode == "mermaid-fork-cards" || mode == "mermaid-cycle-cards"
        || mode == "mermaid-decision-cards" || mode == "mermaid-retry-cards" || mode == "mermaid-wrapped-cards"
        || mode == "mermaid-labels-cards" || mode == "mermaid-sequence-cards" || mode == "mermaid-class-cards" || mode == "mermaid-gantt-cards" || mode == "mermaid-pie-cards" || mode == "mermaid-xychart-cards")
        return checkDiagramCards(argc == 3 && QString::fromLocal8Bit(argv[2]) == "web", mode);
    if (mode == "card-cache") return checkCardCache();
    if (mode == "article-cards" && argc == 4) return checkArticleCards(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]) == "web");
    if (mode == "code-cards" && argc == 3) return checkCodeCards(QString::fromLocal8Bit(argv[2]));
    if (mode == "metadata") return checkMetadata();
    if (mode == "highlight-transition" && argc == 3) return checkHighlightTransition(QString::fromLocal8Bit(argv[2]) == "native");
    if (mode == "highlight" && argc == 4) return benchmarkHighlight(QString::fromLocal8Bit(argv[2]) == "native", QString::fromLocal8Bit(argv[3]));
    if (mode == "book-display") return probeBookDisplay();
    if (mode == "book-archive") return probeBookArchive();
    if (mode == "site-preview") return probeSitePreview();
    if (mode == "risk") return riskProbe();
    if (mode == "mermaid-baseline") return probeMermaid();
    if (mode == "icon-preview") return probeIconPreview(argc >= 3 ? QString::fromLocal8Bit(argv[2]) : QString());
    if (mode == "pdf-layout") return probePdfLayout();
    if (mode == "inplace") return benchmarkInplace();
    if (mode == "preview") return benchmarkPreview();
    if (mode == "preview-native") return benchmarkNativePreview();
    if (mode == "cycles") return previewCycles();
    if (mode == "tabs" && argc == 4) return previewTabs(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]).toInt(), timer);
    if (mode == "prepareBig") {
        NotebookStore store;
        auto &book = store.notebooks.emplaceBack();
        book.type = "normal";
        book.id = "sample";
        book.name = "Sample";
        book.path = QDir::current().absoluteFilePath("book");
        QString error;
        if (!NotebookStore::scanDirectory(book, &error) || !store.save(&error)) qFatal("Prepare notebook");
        QSettings().setValue("session/notebookId", book.id);
        return 0;
    }
    if (mode == "prepare") {
        prepareSession();
        return 0;
    }
    const bool startup = argc == 1 || mode == "session";
    if (startup) {
        sample("app", timer);
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(launchNs).count()
            - qgetenv("QSNOTE_LAUNCH_NS").toLongLong();
        printf("launch %.6f 0\n", elapsed / 1e6);
    }
    QElapsedTimer phase;
    phase.start();
    MainWindow window;
    if (startup) sample("construct", phase);
    window.resize(1200, 760);
    window.show();
    phase.restart();
    app.processEvents();
    app.processEvents();

    if (startup) {
        sample("window", timer);
        sample("events", phase);
        if (mode == "session") {
            auto *workspace = window.findChild<EditorWorkspace *>();
            const auto ids = workspace->openDocuments();
            if (ids.size() != 8 || ids.first() != workspace->currentNoteId()) qFatal("Session not restored");
            phase.restart();
            for (int i = 1; i < 8; ++i) {
                workspace->openNote(ids.at(i));
                app.processEvents();
                if (!workspace->activeEditor() || workspace->currentNoteId() != ids.at(i)) qFatal("Failed to activate tab");
                if (i == 1) sample("firstSwitch", phase);
            }
            sample("activateRemaining", phase);
            sample("allActive", timer);
            auto *picker = window.findChild<QComboBox *>("notebooks");
            if (window.findChild<TodoWorkspace *>()) qFatal("Unexpected task panel at startup");
            for (int i = 0; i < 2; ++i) {
                picker->setCurrentIndex(picker->findData("todo"));
                app.processEvents();
                auto *todo = window.findChild<TodoWorkspace *>();
                if (!todo || !todo->isVisible() || !todo->categoryPanel()->isVisible() || !todo->detailsPanel()->isVisible())
                    qFatal("Missing task panel");
                picker->setCurrentIndex(picker->findData("sample"));
                app.processEvents();
                if (todo->isVisible() || !workspace->isVisible() || workspace->currentNoteId() != ids.last())
                    qFatal("Switching back lost the session");
            }
        }
        return 0;
    }
    auto *workspace = window.findChild<EditorWorkspace *>();
    if (mode == "find" || mode == "search" || mode == "cancel") {
        if (mode == "find") checkFind();
        else checkSearch(window, workspace, mode == "cancel");
        return 0;
    }
    if (mode == "directory") {
        checkDirectory(window, workspace);
        return 0;
    }
    if (!workspace || (argc != 2 && argc != 3)) qFatal("Run via tests/perf/run.py");
    const auto path = QString::fromLocal8Bit(argv[1]);
    timer.restart();
    workspace->openExternalFile(path);
    app.processEvents();
    sample("open", timer);
    settle(600);
    workspace->openNote(workspace->currentNoteId(), true);
    auto *plain = window.findChild<QPlainTextEdit *>("plainTextEditor");
    auto *markdown = window.findChild<QTextEdit *>("editor");
    if (!plain && !markdown) qFatal("Editor missing");
    auto *document = plain ? plain->document() : markdown->document();
    if (argc == 3 && QString::fromLocal8Bit(argv[2]) == "sources") {
        checkSource(workspace, document, path);
        return 0;
    }
    if (argc == 3 && QString::fromLocal8Bit(argv[2]) == "replay") {
        replay(workspace, document, path);
        return 0;
    }
    auto *large = qobject_cast<LargeTextEditor *>(plain);
    if (QFile(path).size() > 100000000 && !large) qFatal("Missing windowed editor");
    int middle = document->blockCount() / 2;
    QTextCursor cursor(document->findBlockByNumber(middle + (markdown ? 2 : 0)));
    cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::MoveAnchor, 9);
    if (large) {
        const auto pos = large->buffer().lineStart(large->buffer().lineCount() / 2) + 9;
        large->selectRange(pos, pos);
    } else if (plain) plain->setTextCursor(cursor);
    else markdown->setTextCursor(cursor);
    settle(800);

    QWidget *target = plain ? static_cast<QWidget *>(plain) : markdown;
    auto sendKey = [&](bool insert) {
        QKeyEvent event(QEvent::KeyPress, insert ? Qt::Key_Z : Qt::Key_Backspace, Qt::NoModifier, insert ? "z" : "\b");
        app.sendEvent(target, &event);
    };
    for (bool insert : {true, false}) {
        for (int i = 0; i <= 30; ++i) {
            timer.restart();
            sendKey(insert);
            if (!i) sample(insert ? "firstInsert" : "firstBackspace", timer);
            else sample(insert ? "insert" : "backspace", timer);
        }
        if ((large ? large->buffer().size() : document->characterCount() - 1) != QFile(path).size() + (insert ? 31 : 0)) qFatal("Unexpected edit size");
    }
    settle(600);
    if (path.endsWith(".cpp")) {
        auto *highlighter = document->findChild<SourceHighlighter *>();
        if (!highlighter) qFatal("Missing C++ highlighter");
        for (int i = 0; i < 2; ++i) {
            QEventLoop loop;
            const auto connection = QObject::connect(highlighter, &SourceHighlighter::outlineReady, &loop, &QEventLoop::quit);
            QTimer::singleShot(10000, &loop, &QEventLoop::quit);
            timer.restart();
            sendKey(i == 0);
            loop.exec();
            QObject::disconnect(connection);
            if (!highlighter->outline().supported) qFatal("Timed out waiting for highlighting");
            sample(i == 0 ? "highlightReady" : "restoreReady", timer);
        }
    }
    PaintWatch watch;
    auto *viewport = plain ? plain->viewport() : markdown->viewport();
    viewport->installEventFilter(&watch);
    for (bool insert : {true, false}) {
        for (int i = 0; i < 30; ++i) {
            watch.painted = false;
            timer.restart();
            sendKey(insert);
            while (!watch.painted && timer.elapsed() < 5000) app.processEvents();
            if (!watch.painted) qFatal("No paint after edit");
            sample(insert ? "insertPaint" : "backspacePaint", timer);
        }
    }
    if (large) {
        auto *scroll = large->findChild<QScrollBar *>("documentScroll");
        for (int i = 0; i < 20; ++i) {
            const auto line = (i * 7919LL % 97 + 1) * large->buffer().lineCount() / 100;
            timer.restart();
            scroll->setValue(static_cast<int>(line));
            app.processEvents();
            sample("scroll", timer);
            if (large->firstLine() + large->cursorForPosition({0, 0}).blockNumber() != line) qFatal("Random jump");
        }
        large->selectRange(large->position(), large->position());
        const auto id = workspace->currentNoteId();
        const auto position = large->position();
        const auto marker = QStringLiteral("pending-marker");
        large->insertPlainText(marker);
        if (large->buffer().text(position, marker.size()) != marker) qFatal("Marker missing");
        if (path.contains("/book/")) {
            auto *search = window.findChild<QLineEdit *>("search");
            search->setText(marker);
            settle(450);
            auto *tree = window.findChild<QTreeWidget *>("noteTree");
            if (tree->topLevelItemCount() != 1 || tree->topLevelItem(0)->data(0, Qt::UserRole) != id ||
                !tree->topLevelItem(0)->toolTip(0).contains(marker)) qFatal("Unsaved notebook search");
            search->clear();
        }
        const auto other = QDir::current().filePath("small.txt");
        QFile small(other);
        if (!small.open(QIODevice::WriteOnly) || small.write("other") != 5) qFatal("Sibling tab");
        small.close();
        workspace->openExternalFile(other);
        timer.restart();
        workspace->openNote(id);
        app.processEvents();
        sample("switch", timer);
        if (!large->isVisible() || large->position() != position + marker.size()) qFatal("Cursor lost");
        const auto timers = window.findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
        const auto it = std::find_if(timers.begin(), timers.end(), [](QTimer *timer) {
            return timer->isActive() && timer->isSingleShot() && timer->interval() == 5000;
        });
        if (it == timers.end()) qFatal("No pending save");
        timer.restart();
        QMetaObject::invokeMethod(*it, "timeout");
        sample("save", timer);
        QFile saved(path);
        if (!saved.open(QIODevice::ReadOnly) || saved.size() != large->buffer().size()) qFatal("Saved file size");
        for (qsizetype pos = 0; pos < saved.size();) {
            const auto bytes = saved.read(1024 * 1024);
            if (bytes.isEmpty() || bytes != large->buffer().text(pos, bytes.size()).toUtf8()) qFatal("Saved bytes");
            pos += bytes.size();
        }
        saved.close();
        auto *tabs = workspace->findChild<QTabBar *>("noteTabs");
        QPointer<LargeTextEditor> held(large);
        timer.restart();
        emit tabs->tabCloseRequested(tabs->currentIndex());
        sample("close", timer);
        if (held) qFatal("Editor retained after close");
        timer.restart();
        workspace->restoreSession({id}, id);
        app.processEvents();
        sample("restore", timer);
        large = workspace->findChild<LargeTextEditor *>();
        if (!large || !large->isVisible() || large->buffer().text(position, marker.size()) != marker)
            qFatal("Restored text mismatch");
        return 0;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.readAll() != document->toPlainText().toUtf8()) qFatal("Text did not round-trip");
    return 0;
}
