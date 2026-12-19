#include "core/LargeTextBuffer.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRandomGenerator>

static void check(const LargeTextBuffer &buffer, const QString &expected, qsizetype position) {
    if (buffer.size() != expected.size() || buffer.lineCount() != expected.count('\n') + 1 ||
        buffer.text(0, buffer.size()) != expected) qFatal("Text mismatch");
    const auto line = QStringView(expected).first(position).count('\n');
    const auto start = position ? expected.lastIndexOf('\n', position - 1) + 1 : 0;
    if (buffer.lineAt(position) != line || buffer.lineStart(line) != start ||
        buffer.lineStart(buffer.lineCount()) != expected.size()) qFatal("Incorrect line mapping");
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    LargeTextBuffer buffer;
    QString expected = QString(65535, 'a') + "🔍\n" + QString(200000, 'b') + "\nlast";
    if (!buffer.appendInitial(expected)) qFatal("Snapshot failed");
    auto edit = [&](qsizetype pos, qsizetype length, const QString &insert) {
        const auto before = expected;
        expected.replace(pos, length, insert);
        if (!buffer.replace(pos, length, insert)) qFatal("Edit failed");
        check(buffer, expected, pos + insert.size());
        if (buffer.undo() != pos + length) qFatal("Wrong undo position");
        check(buffer, before, pos);
        if (buffer.redo() != pos + insert.size()) qFatal("Wrong redo position");
        check(buffer, expected, pos + insert.size());
    };
    edit(65534, 120000, "中文🔍\n");
    edit(expected.size(), 0, QString("alpha\n").repeated(30000));
    edit(0, expected.size(), "");
    edit(0, 0, "起点\n");
    QRandomGenerator random(17);
    QStringList history{expected};
    const QStringList fragments{"a", "\n", "alpha\n中文\n", "🔍", ""};
    for (int i = 0; i < 1500; ++i) {
        const int pos = random.bounded(static_cast<int>(expected.size()) + 1);
        const int length = random.bounded(qMin(7, static_cast<int>(expected.size()) - pos) + 1);
        const auto insert = fragments.at(random.bounded(static_cast<int>(fragments.size())));
        if (!length && insert.isEmpty()) continue;
        edit(pos, length, insert);
        history.append(expected);
    }
    for (int i = static_cast<int>(history.size()) - 2; i >= 0; --i) {
        if (buffer.undo() < 0) qFatal("Missing undo");
        check(buffer, history.at(i), 0);
    }
    if (!buffer.replace(0, 0, u"x") || buffer.canRedo()) qFatal("Redo not invalidated");
    LargeTextBuffer big;
    const QString chunk(65536, 'w');
    for (int i = 0; i < 1542; ++i) {
        if (!big.appendInitial(chunk)) qFatal("Append failed");
    }
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 1000; ++i) {
        if (!big.replace(50000000 + i, 0, u"x")) qFatal("Insertion failed");
    }
    qInfo("1000 single-unit inserts %.3f ms", timer.nsecsElapsed() / 1e6);
}
