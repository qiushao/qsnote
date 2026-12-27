#include "ui/MarkdownEditor.h"
#include <QScrollBar>
#include <QTextDocumentFragment>
#include <QtTest>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/vtextedit.h>

namespace {
QRect caret(vte::VTextEdit *edit, int position) {
    QTextCursor cursor(edit->document());
    cursor.setPosition(position);
    return edit->cursorRect(cursor);
}

void showEditor(MarkdownEditor &editor) {
    editor.resize(360, 420);
    editor.setViewModes(false, true);
    editor.show();
    editor.getTextEdit()->setFocus();
}
}

class LivePreviewTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(directory_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_.path());
        QSettings settings;
        settings.setValue("editor/fontFamily", "Noto Sans CJK SC");
        settings.setValue("editor/fontSize", 12);
        settings.setValue("editor/zoom", 0);
    }

    static void concealment() {
        MarkdownEditor editor;
        showEditor(editor);
        auto *edit = editor.getTextEdit();
        const QString source = "开始\n\n**中文** [链接](https://example.org/long/long/long/path) 普通尾部文字重复以触发窄窗口换行，换行后还应显示这段中文。\n\n结束";
        editor.setText(source);
        const int start = static_cast<int>(source.indexOf("**"));
        auto *doc = editor.document();
        const auto markerWidth = [=] { return caret(edit, start + 2).x() - caret(edit, start).x(); };
        QTRY_COMPARE(markerWidth(), 0);
        const int revision = doc->revision();
        const auto block = doc->findBlock(start);
        const int lines = block.layout()->lineCount();
        QVERIFY(lines > 1);
        for (int i = 0; i < lines; ++i) {
            const auto line = block.layout()->lineAt(i);
            qInfo() << "wrapped line" << i << "start" << line.textStart() << "length" << line.textLength();
        }
        QTextCursor cursor(doc);
        cursor.setPosition(start + 3);
        edit->setTextCursor(cursor);
        QTRY_VERIFY(markerWidth() > 0);
        cursor.setPosition(start);
        cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
        edit->setTextCursor(cursor);
        QTRY_COMPARE(markerWidth(), 0);
        QCOMPARE(edit->textCursor().selection().toPlainText(), source.mid(start));
        QCOMPARE(block.layout()->lineCount(), lines);
        QCOMPARE(doc->toPlainText(), source);
        QCOMPARE(doc->revision(), revision);
        QVERIFY(!doc->isModified());
        QVERIFY(!doc->isUndoAvailable());
    }

    void taskAndImage() {
        QImage image(48, 36, QImage::Format_RGB32);
        image.fill(QColor("#fa067b"));
        QVERIFY(image.save(directory_.filePath("test.png")));
        MarkdownEditor editor;
        showEditor(editor);
        editor.setBasePath(directory_.path());
        auto *edit = editor.getTextEdit();
        const QString source = "开始\n\n- [ ] 任务\n\n前 ![示例](test.png) 后";
        editor.setText(source);
        const int task = static_cast<int>(source.indexOf('-'));
        const int start = static_cast<int>(source.indexOf('!'));
        const int end = static_cast<int>(source.indexOf(')') + 1);
        const auto width = [=] { return caret(edit, end).x() - caret(edit, start).x(); };
        QTRY_COMPARE(width(), image.width() + 4);
        const auto center = (caret(edit, start).center() + caret(edit, end).center()) / 2;
        QCOMPARE(edit->viewport()->grab().toImage().pixelColor(center), image.pixelColor(0, 0));
        const auto checkbox = (caret(edit, task).center() + caret(edit, task + 5).center()) / 2;
        QTest::mouseClick(edit->viewport(), Qt::LeftButton, Qt::NoModifier, checkbox);
        QCOMPARE(edit->toPlainText(), QString(source).replace("[ ]", "[x]"));
        edit->undo();
        QCOMPARE(edit->toPlainText(), source);
        QTextCursor cursor(editor.document());
        cursor.setPosition(start + 1);
        edit->setTextCursor(cursor);
        QTRY_VERIFY(width() > image.width() + 4);
        edit->moveCursor(QTextCursor::Start);
        QTRY_COMPARE(width(), image.width() + 4);
    }

    static void longDocument() {
        MarkdownEditor editor;
        showEditor(editor);
        const QString source = QString("**中文** [链接](https://example.org/long/path) 普通尾部文字\n\n").repeated(1000);
        QSignalSpy completed(editor.getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted);
        QElapsedTimer timer;
        timer.start();
        editor.setText(source);
        QVERIFY(!completed.isEmpty() || completed.wait(10000));
        auto *edit = editor.getTextEdit();
        auto *doc = editor.document();
        const int middle = doc->findBlockByNumber(1000).position();
        QTRY_COMPARE(caret(edit, middle).x(), caret(edit, middle + 2).x());
        qInfo() << "open through highlight (ms)" << timer.elapsed();
        editor.scrollToSourceLine(1000);
        QCoreApplication::processEvents();
        const int top = editor.topSourceLine();
        const int scroll = edit->verticalScrollBar()->value();
        qInfo() << "top source line" << top << "scroll (px)" << scroll;
        QVERIFY(qAbs(top - 1000) <= 1);
        QTextCursor cursor(doc);
        cursor.setPosition(middle + 3);
        completed.clear();
        timer.restart();
        cursor.insertText("新");
        QVERIFY(!completed.isEmpty() || completed.wait(10000));
        qInfo() << "edit through highlight (ms)" << timer.elapsed();
        QCOMPARE(editor.topSourceLine(), top);
        QCOMPARE(edit->verticalScrollBar()->value(), scroll);
        QCOMPARE(doc->toPlainText(), QString(source).insert(middle + 3, "新"));
    }

private:
    QTemporaryDir directory_;
};

QTEST_MAIN(LivePreviewTest)
#include "livepreview.moc"
