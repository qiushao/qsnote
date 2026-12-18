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

static void settle(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

int main(int argc, char **argv) {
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

    auto *workspace = window.findChild<EditorWorkspace *>();
    if (!workspace || argc != 2) qFatal("Run via tests/perf/run.py");
    const auto path = QString::fromLocal8Bit(argv[1]);
    QElapsedTimer timer;
    timer.start();
    workspace->openExternalFile(path);
    app.processEvents();
    printf("open %.3f ms\n", timer.nsecsElapsed() / 1e6);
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
    for (bool insert : {true, false}) {
        timer.restart();
        for (int i = 0; i < 30; ++i) {
            QKeyEvent event(QEvent::KeyPress, insert ? Qt::Key_Z : Qt::Key_Backspace, Qt::NoModifier, insert ? "z" : "\b");
            app.sendEvent(target, &event);
        }
        printf("%s %.3f ms total\n", insert ? "insert" : "backspace", timer.nsecsElapsed() / 1e6);
        if (document->characterCount() != QFile(path).size() + 1 + (insert ? 30 : 0)) qFatal("Unexpected edit size");
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.readAll() != document->toPlainText().toUtf8()) qFatal("Text did not round-trip");
    return 0;
}
