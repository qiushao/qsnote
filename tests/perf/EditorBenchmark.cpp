#include "core/BookArchive.h"
#include "ui/EditorWorkspace.h"
#include "ui/MainWindow.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QSettings>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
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

int main(int argc, char **argv) {
    QElapsedTimer timer;
    timer.start();
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QCoreApplication::setApplicationName("qsnote-perf");
    QCoreApplication::setOrganizationName("qsnote-test");
    BookArchive::registerScheme();
    QApplication app(argc, argv);
    QSettings().setValue("General/checkUpdatesOnStartup", false);
    MainWindow window;
    window.resize(1200, 760);
    window.show();
    app.processEvents();
    app.processEvents();

    if (argc == 1) {
        sample("window", timer);
        return 0;
    }
    auto *workspace = window.findChild<EditorWorkspace *>();
    if (!workspace || argc != 2) qFatal("Run via tests/perf/run.py");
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
    int middle = document->blockCount() / 2;
    QTextCursor cursor(document->findBlockByNumber(middle + (markdown ? 2 : 0)));
    cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::MoveAnchor, 9);
    if (plain) plain->setTextCursor(cursor);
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
        if (document->characterCount() != QFile(path).size() + 1 + (insert ? 31 : 0)) qFatal("Unexpected edit size");
    }
    settle(600);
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
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.readAll() != document->toPlainText().toUtf8()) qFatal("Text did not round-trip");
    return 0;
}
