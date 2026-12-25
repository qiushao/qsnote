#include "ui/MarkdownPreview.h"
#include "ui/ReadingView.h"
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QTextBlock>
#include <QTextDocumentFragment>

QString readFixture(const QString &fileName);
void waitForEvents(int ms);

static QJsonObject nativeParagraph(const QString &source, int width, bool reflow) {
    ReadingView view;
    view.resize(width, 500);
    view.show();
    view.setSource(source, QDir::currentPath());
    if (!view.grab().save("reading.png")) qFatal("Cannot save native reading");
    QJsonArray resized;
    if (reflow) {
        for (int target : {width == 460 ? 900 : 460, width}) {
            auto selection = view.document()->find("English");
            const int end = selection.position();
            selection.setPosition(selection.block().position());
            selection.setPosition(end, QTextCursor::KeepAnchor);
            view.setTextCursor(selection);
            view.resize(target, view.height());
            waitForEvents(50);
            view.copy();
            resized.append(QApplication::clipboard()->text());
            QApplication::clipboard()->clear();
            view.moveCursor(QTextCursor::Start);
            if (!view.grab().save(QString("resize-%1.png").arg(target))) qFatal("Cannot save native resize");
        }
    }
    auto *bar = view.verticalScrollBar();
    const auto scroll = bar->maximum();
    if (scroll) {
        bar->setValue(scroll);
        if (!view.grab().save("bottom.png")) qFatal("Cannot capture native scroll");
    }
    QJsonArray lines;
    QStringList fonts;
    int missing = 0;
    for (auto block = view.document()->begin(); block.isValid(); block = block.next()) {
        if (block.text().isEmpty()) continue;
        for (int i = 0; i < block.layout()->lineCount(); ++i) {
            const auto line = block.layout()->lineAt(i);
            if (!block.blockFormat().boolProperty(CodeControl)) lines.append(block.text().mid(line.textStart(), line.textLength()).trimmed());
            for (const auto &run : line.glyphRuns()) {
                fonts.append(run.rawFont().familyName());
                missing += run.glyphIndexes().count(0);
            }
        }
    }
    QString codeSelection;
    for (auto block = view.document()->begin(); block.isValid(); block = block.next()) {
        if (!block.blockFormat().boolProperty(CodeLine)) continue;
        QTextCursor selection(block);
        while (block.next().blockFormat().boolProperty(CodeLine)) block = block.next();
        selection.setPosition(block.position() + block.text().size(), QTextCursor::KeepAnchor);
        view.setTextCursor(selection);
        view.copy();
        codeSelection = QApplication::clipboard()->text();
        break;
    }
    fonts.removeDuplicates();
    view.selectAll();
    view.copy();
    return {{"resized", resized}, {"codeSelection", codeSelection}, {"scroll", scroll}, {"lines", lines}, {"fonts", QJsonArray::fromStringList(fonts)}, {"missing", missing}, {"selected", view.textCursor().selection().toPlainText()}};
}

int probeReading(const QString &backend, const QString &theme, int width, const QString &sample) {
    const auto source = readFixture("source.md");
    QSettings settings;
    settings.setValue("Appearance/mode", theme);
    if (sample == "paragraphs") {
        settings.setValue("reader/fontFamily", "Noto Serif CJK SC");
        settings.setValue("reader/fontSize", 18);
        settings.setValue("reader/lineHeight", 1.6);
        settings.setValue("reader/contentWidth", 540);
    }
    if (sample == "images" || sample == "reading-article") {
        QImage image(640, 96, QImage::Format_RGB32);
        image.fill(QColor("#268754"));
        QPainter painter(&image);
        painter.fillRect(320, 0, 320, 96, QColor("#4658bb"));
        painter.end();
        if (!image.save("sample.png")) qFatal("Cannot save local image sample");
    }
    const bool reflow = sample == "reading-article";
    auto result = nativeParagraph(source, width, reflow);
    result["clipboard"] = QApplication::clipboard()->text();
    result["backend"] = backend;
    printf("%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
}
