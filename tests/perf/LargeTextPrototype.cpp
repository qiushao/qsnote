#include "ui/PlainTextEditor.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QRandomGenerator>
#include <QTemporaryFile>
#include <QTextBlock>
#include <sys/resource.h>

// ASCII control experiment. The only persistent data per 256 lines is the
// snapshot start offset. Editing tests run within one window, without saving.
int benchmarkWindow(const QString &path, bool paged) {
    QElapsedTimer timer;
    auto sample = [&](const char *name) {
        const auto ns = timer.nsecsElapsed();
        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        printf("%s-%s %.6f %ld\n", paged ? "paged" : "full", name, ns / 1e6, usage.ru_maxrss);
    };
    PlainTextEditor editor(nullptr);
    editor.resize(560, 680);
    editor.show();
    QApplication::processEvents();
    QFile input(path);
    QTemporaryFile snapshot;
    QList<qint64> offsets{0};
    constexpr int lines = 256;
    auto jump = [&](int line) {
        if (paged) {
            const auto page = line / lines;
            const auto offset = offsets.at(page);
            if (!snapshot.seek(offset)) qFatal("Cannot seek snapshot");
            const auto end = offsets.value(page + 1, snapshot.size());
            editor.document()->setPlainText(QString::fromUtf8(snapshot.read(end - offset)));
            line %= lines;
        }
        const auto block = editor.document()->findBlockByNumber(line);
        if (block.length() != 101) qFatal("Invalid jump");
        QTextCursor cursor(block);
        cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::MoveAnchor, 9);
        editor.setTextCursor(cursor);
        editor.centerCursor();
        QApplication::processEvents();
    };
    timer.start();
    if (!input.open(QIODevice::ReadOnly)) qFatal("Cannot read fixture");
    if (paged) {
        if (!snapshot.open()) qFatal("Cannot open snapshot");
        int line = 0;
        while (!input.atEnd()) {
            const auto start = input.pos();
            const auto chunk = input.read(256 * 1024);
            if (snapshot.write(chunk) != chunk.size()) qFatal("Short write");
            qsizetype pos = 0;
            while ((pos = chunk.indexOf('\n', pos)) != -1) {
                ++pos;
                if (++line % lines == 0) offsets.append(start + pos);
            }
        }
        if (line != 1000000) qFatal("Invalid index");
        sample("index");
    } else {
        editor.document()->setPlainText(QString::fromUtf8(input.readAll()));
        sample("document");
    }
    jump(0);
    sample("firstScreen");
    timer.restart();
    editor.insertPlainText("z");
    QApplication::processEvents();
    sample("firstEdit");
    editor.undo();
    QRandomGenerator random(42);
    for (int i = 0; i < 30; ++i) {
        const int line = random.bounded(1000000);
        timer.restart();
        jump(line);
        sample("jump");
    }
    jump(500000);
    for (bool insert : {true, false}) {
        for (int i = 0; i < 30; ++i) {
            QKeyEvent key(QEvent::KeyPress, insert ? Qt::Key_Z : Qt::Key_Backspace, Qt::NoModifier, insert ? "z" : "\b");
            timer.restart();
            QApplication::sendEvent(&editor, &key);
            QApplication::processEvents();
            sample(insert ? "insert" : "backspace");
        }
    }
    return 0;
}
