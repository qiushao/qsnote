#include "core/LargeTextBuffer.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTemporaryDir>

static void check(const LargeTextBuffer &buffer, const QString &expected, qsizetype position) {
    if (buffer.size() != expected.size() || buffer.lineCount() != expected.count('\n') + 1 ||
        buffer.text(0, buffer.size()) != expected) qFatal("Text mismatch");
    const auto line = QStringView(expected).first(position).count('\n');
    const auto start = position ? expected.lastIndexOf('\n', position - 1) + 1 : 0;
    if (buffer.lineAt(position) != line || buffer.lineStart(line) != start ||
        buffer.lineStart(buffer.lineCount()) != expected.size()) qFatal("Incorrect line mapping");
}

class FailingDevice : public QIODevice {
public:
    qint64 readData(char *, qint64) override { return -1; }
    qint64 writeData(const char *, qint64) override { return -1; }
};

static void checkFiles() {
    QTemporaryDir dir;
    const auto path = dir.filePath("original.txt");
    QFile file(path);
    auto write = [&](const QByteArray &bytes) {
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) qFatal("Fixture write");
        file.close();
    };
    auto read = [&] {
        if (!file.open(QIODevice::ReadOnly)) qFatal("Fixture read");
        const auto bytes = file.readAll();
        file.close();
        return bytes;
    };
    QString error;
    for (const auto &input : {QByteArray(1048575, 'a') + "\r\n中文\rfoo\nlast",
                              QByteArray(1048575, 'a') + "🔍\nlast", QByteArray("\xef\xbb\xbf") + "abc\r\n\r\nxyz\nend"}) {
        write(input);
        LargeTextBuffer buffer;
        TextEncoding::Format format;
        QString expected;
        TextEncoding::Format reference;
        if (!TextEncoding::decode(input, expected, reference) || !buffer.load(path, format, &error)) qFatal("Load");
        check(buffer, expected, expected.size());
        if (!buffer.save(path, format, &error) || read() != input) qFatal("Byte round trip");
        const auto first = expected.indexOf('\n');
        if (!buffer.replace(first, 1, {}) || !buffer.replace(first, 0, u"\nz\n") ||
            buffer.undo() < 0 || buffer.undo() < 0 || !buffer.save(path, format, &error) || read() != input)
            qFatal("Mixed newline undo");
        for (const auto encoding : {"UTF-16LE", "UTF-16BE", "UTF-8"}) {
            format.name = encoding;
            format.bom = true;
            QByteArray bytes;
            if (!TextEncoding::encode(expected, format, bytes) || !buffer.save(path, format, &error) || read() != bytes)
                qFatal("Conversion failed");
            LargeTextBuffer reload;
            TextEncoding::Format actual;
            if (!reload.load(path, actual, &error) || actual.name != encoding || !actual.bom) qFatal("BOM read");
            check(reload, expected, 0);
        }
        if (!buffer.replace(0, 1, u"编辑🔍")) qFatal("Edit failed");
        FailingDevice failed;
        failed.open(QIODevice::WriteOnly);
        const auto original = read();
        if (buffer.encode(&failed, format, &error) || buffer.save(dir.filePath("no/file"), format, &error) ||
            read() != original || !buffer.canUndo()) qFatal("Write failure lost changes");
        auto legacy = format;
        legacy.name = "GBK";
        legacy.bom = false;
        if (buffer.save(path, legacy, &error) || read() != original) qFatal("Lossy conversion");
        const QByteArray external(original.size(), 'q');
        write(external);
        if (buffer.save(path, format, &error) || read() != external || buffer.text(0, 4) != "编辑🔍") qFatal("External overwrite");
    }
    write(QByteArray(1048576, 'a') + "\xf0\x9f");
    LargeTextBuffer invalid;
    TextEncoding::Format format;
    if (invalid.load(path, format, &error, "UTF-8")) qFatal("Incomplete UTF-8");
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    checkFiles();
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
