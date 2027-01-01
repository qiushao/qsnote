#include "ui/MarkdownEditor.h"
#include "ui/ReadingView.h"
#include "ui/Theme.h"
#include "core/EbookExporter.h"
#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QPainter>
#include <QPixmap>
#include <QScrollBar>
#include <QSettings>
#include <QTextDocumentFragment>
#include <QTextTable>
#include <QTextTableCell>
#include <QtTest>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/previewdata.h>
#include <vtextedit/textblockdata.h>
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

    static void singleParagraph() {
        const int fontId = QFontDatabase::addApplicationFont(QStringLiteral(":/vtextedit/editor/data/conceal/blank.ttf"));
        QVERIFY(fontId >= 0);
        const auto cleanup = qScopeGuard([fontId] { QFontDatabase::removeApplicationFont(fontId); });
        const QString tail = " 普通尾部文字重复以触发窄窗口换行，换行后还应显示这段中文。";
        const QString source = "**中文** [链接](https://example.org/long/long/long/path)" + tail;
        const QString visible = "中文 链接" + tail;
        const int removed = static_cast<int>(source.size() - visible.size());
        const int suffix = static_cast<int>(source.size() - tail.size());

        MarkdownEditor editor;
        editor.resize(360, 420);
        editor.show();
        auto *edit = editor.getTextEdit();
        edit->setFocus();
        QSignalSpy highlighted(editor.getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted);
        editor.setText(source);
        QVERIFY(!highlighted.isEmpty() || highlighted.wait());
        auto *doc = editor.document();
        const auto block = doc->firstBlock();
        auto *bound = block.layout();
        const int revision = doc->revision();
        const auto original = bound->formats();
        const auto rawWidth = caret(edit, 2).x() - caret(edit, 0).x();
        QVERIFY(rawWidth > 0);

        // Isolate the geometry from syntax highlighting. Apply only outside layout callbacks.
        QTextCharFormat blank;
        blank.setFontFamilies(QFontDatabase::applicationFontFamilies(fontId));
        blank.setFontStyleStrategy(QFont::NoFontMerging);
        bound->setFormats({{0, 2, blank}, {4, 2, blank}, {7, 1, blank}, {10, suffix - 10, blank}});
        doc->markContentsDirty(0, block.length());
        QTextLayout reference(visible, doc->defaultFont(), doc->documentLayout()->paintDevice());
        reference.setTextOption(bound->textOption());
        reference.beginLayout();
        while (true) {
            auto line = reference.createLine();
            if (!line.isValid()) break;
            line.setLineWidth(bound->lineAt(0).width());
        }
        reference.endLayout();
        QVERIFY(reference.lineCount() > 1);
        QCOMPARE(bound->lineCount(), reference.lineCount());
        for (int i = 0; i < reference.lineCount(); ++i) {
            const auto line = bound->lineAt(i);
            const auto expected = reference.lineAt(i);
            QCOMPARE(line.naturalTextWidth(), expected.naturalTextWidth());
            QCOMPARE(line.textStart(), expected.textStart() + (i ? removed : 0));
        }
        const auto first = bound->lineAt(0);
        QCOMPARE(first.cursorToX(0), first.cursorToX(2));
        QCOMPARE(first.cursorToX(4), first.cursorToX(6));
        QCOMPARE(first.cursorToX(7), first.cursorToX(8));
        QCOMPARE(first.cursorToX(10), first.cursorToX(suffix));
        for (int pos = suffix; pos <= source.size(); ++pos) {
            const auto line = bound->lineForTextPosition(pos);
            const auto expected = reference.lineForTextPosition(pos - removed);
            QCOMPARE(line.cursorToX(pos) - line.x(), expected.cursorToX(pos - removed));
        }

        const int target = suffix + 2;
        const auto point = caret(edit, target).center();
        QTest::mouseClick(edit->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(edit->textCursor().position(), target);
        QTest::keyClick(edit, Qt::Key_Right);
        QCOMPARE(edit->textCursor().position(), target + 1);
        QTest::keyClick(edit, Qt::Key_Left);
        QCOMPARE(edit->textCursor().position(), target);
        QTest::keyClick(edit, Qt::Key_Down, Qt::ShiftModifier);
        const auto second = reference.lineAt(1);
        const int down = second.xToCursor(reference.lineAt(0).cursorToX(target - removed)) + removed;
        QCOMPARE(edit->textCursor().position(), down);
        QCOMPARE(edit->textCursor().selectedText(), source.mid(target, down - target));
        QCOMPARE(edit->cursorRect(), caret(edit, down));
        QInputMethodQueryEvent query(Qt::ImCursorRectangle);
        QApplication::sendEvent(edit, &query);
        QCOMPARE(query.value(Qt::ImCursorRectangle).toRect(), edit->cursorRect());
        QTest::keyClick(edit, Qt::Key_Up, Qt::ShiftModifier);
        QCOMPARE(edit->textCursor().position(), target);
        QVERIFY(!edit->textCursor().hasSelection());
        bound->setFormats(original);
        doc->markContentsDirty(0, block.length());
        QCOMPARE(caret(edit, 2).x() - caret(edit, 0).x(), rawWidth);
        QCOMPARE(doc->toPlainText(), source);
        QCOMPARE(doc->revision(), revision);
        QVERIFY(!doc->isModified());
        QVERIFY(!doc->isUndoAvailable());
    }

    static void liveMarkers() {
        const QString source = "开始\n\n> 引用 &amp; :smile: 后文\n\n- 列表\n\n- [x] 完成\n\n[中文](https://例子.测试/路径) 尾部文字";
        MarkdownEditor editor;
        showEditor(editor);
        editor.resize(280, 420);
        auto *edit = editor.getTextEdit();
        editor.setText(source);
        for (int zoom: {0, 4}) {
            editor.zoom(zoom);
            for (const auto &syntax: {QString("> "), QString("&amp;"), QString(":smile:"), QString("-"),
                                      QString("- [x]"), QString("(https://例子.测试/路径)")}) {
                const int start = static_cast<int>(source.indexOf(syntax));
                const int end = start + static_cast<int>(syntax.size());
                const auto width = [=] { return caret(edit, end).x() - caret(edit, start).x(); };
                if (syntax.startsWith('(')) {
                    QTRY_COMPARE(width(), 0);
                } else if (syntax.startsWith('>')) {
                    QTRY_COMPARE(width(), 14);
                } else if (syntax == "- [x]") {
                    QTRY_VERIFY(width() >= 22 && width() <= 32);
                } else {
                    const auto text = syntax == "-" ? "•" : syntax == "&amp;" ? "&" : "😄";
                    const QFontMetricsF metrics(edit->document()->defaultFont());
                    QTRY_VERIFY(qAbs(width() - metrics.horizontalAdvance(text)) <= 1);
                }
                const int compact = width();
                QTextCursor cursor(editor.document());
                cursor.setPosition(start);
                edit->setTextCursor(cursor);
                QTRY_VERIFY(width() != compact);
                edit->moveCursor(QTextCursor::Start);
                QTRY_COMPARE(width(), compact);
                QCOMPARE(edit->toPlainText(), source);
            }
        }
    }

    static void taskAndImage_data() { // NOLINT(readability-identifier-naming) QtTest data slot
        QTest::addColumn<int>("zoom");
        QTest::newRow("default") << 0;
        QTest::newRow("zoomed") << 4;
    }

    void taskAndImage() {
        QFETCH(int, zoom);
        QImage image(48, 36, QImage::Format_RGB32);
        image.fill(QColor("#fa067b"));
        QVERIFY(image.save(directory_.filePath("test.png")));
        MarkdownEditor editor;
        showEditor(editor);
        editor.resize(280, 420);
        editor.zoom(zoom);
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

    static void editingAndModes() {
        MarkdownEditor editor;
        showEditor(editor);
        auto *edit = editor.getTextEdit();
        const QString paragraph = "**中文** &amp; [链接](https://example.org/long/path)\n";
        const QString source = "开始\n\n" + paragraph + "\n结束";
        editor.setText(source);
        const int start = static_cast<int>(source.indexOf("**"));
        const auto width = [=] { return caret(edit, start + 2).x() - caret(edit, start).x(); };
        QTRY_COMPARE(width(), 0);
        for (bool split: {false, true}) {
            editor.setViewModes(split, false);
            QTRY_VERIFY(width() > 0);
            QCOMPARE(editor.getText(), source);
        }
        editor.setViewModes(false, true);
        QTRY_COMPARE(width(), 0);
        QVERIFY(!editor.document()->isUndoAvailable());
        QVERIFY(!editor.document()->isModified());

        const auto match = editor.document()->find("amp");
        QCOMPARE(match.selectedText(), QString("amp"));
        const QColor color("#f809a1");
        QTextCharFormat format;
        format.setBackground(color);
        edit->setExtraSelections({{match, format}});
        const auto rect = caret(edit, match.selectionStart() - 1).united(caret(edit, match.selectionEnd() + 1));
        const auto rendered = edit->viewport()->grab(rect).toImage();
        bool highlighted = false;
        for (int y = 0; y < rendered.height(); ++y) {
            for (int x = 0; x < rendered.width(); ++x) {
                highlighted |= rendered.pixelColor(x, y) == color;
            }
        }
        QVERIFY(highlighted);
        edit->setExtraSelections({});

        QTextCursor selection(editor.document());
        selection.setPosition(start);
        selection.setPosition(start + static_cast<int>(paragraph.size()), QTextCursor::KeepAnchor);
        edit->setTextCursor(selection);
        QTRY_COMPARE(width(), 0);
        auto *clipboard = QApplication::clipboard();
        auto *saved = new QMimeData;
        if (const auto *mime = clipboard->mimeData()) {
            for (const auto &type: mime->formats()) saved->setData(type, mime->data(type));
        }
        const auto restore = qScopeGuard([=] { clipboard->setMimeData(saved); });
        QTest::keyClick(edit, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(clipboard->text(), paragraph);
        QTest::keyClick(edit, Qt::Key_X, Qt::ControlModifier);
        QCOMPARE(clipboard->text(), paragraph);
        QCOMPARE(editor.getText(), QString(source).remove(paragraph));
        QTest::keyClick(edit, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(editor.getText(), source);
        edit->undo();
        QCOMPARE(editor.getText(), QString(source).remove(paragraph));
        edit->redo();
        QCOMPARE(editor.getText(), source);
        QTRY_COMPARE(width(), 0);
    }

    static void composition() {
        MarkdownEditor editor;
        showEditor(editor);
        auto *edit = editor.getTextEdit();
        const QString source = "开始\n\n**中文** &amp; 尾部";
        editor.setText(source);
        const int start = static_cast<int>(source.indexOf("**"));
        QTRY_COMPARE(caret(edit, start).x(), caret(edit, start + 2).x());
        QTextCursor cursor(editor.document());
        cursor.setPosition(start + 3);
        edit->setTextCursor(cursor);
        QTRY_VERIFY(caret(edit, start).x() < caret(edit, start + 2).x());
        QInputMethodEvent preedit("拼音", {});
        QApplication::sendEvent(edit, &preedit);
        QCOMPARE(cursor.block().layout()->preeditAreaText(), QString("拼音"));
        QCOMPARE(editor.getText(), source);
        QInputMethodQueryEvent query(Qt::ImCursorRectangle);
        QApplication::sendEvent(edit, &query);
        QCOMPARE(query.value(Qt::ImCursorRectangle).toRect(), edit->cursorRect());
        QInputMethodEvent commit;
        commit.setCommitString("拼音");
        QApplication::sendEvent(edit, &commit);
        QCOMPARE(editor.getText(), QString(source).insert(start + 3, "拼音"));
        QVERIFY(cursor.block().layout()->preeditAreaText().isEmpty());
        edit->undo();
        edit->moveCursor(QTextCursor::Start);
        QTRY_COMPARE(caret(edit, start).x(), caret(edit, start + 2).x());
        QCOMPARE(editor.getText(), source);
    }

    static void relayout() {
        MarkdownEditor editor;
        showEditor(editor);
        auto *edit = editor.getTextEdit();
        const QString source = "开始\n\n**中文** &amp; [链接](https://example.org/long/path) 普通尾部文字重复以触发窄窗口换行，换行后还应显示这段中文。";
        editor.setText(source);
        auto *doc = editor.document();
        const auto block = doc->lastBlock();
        const int start = block.position();
        const auto prefix = [=] { return caret(edit, start + 2).x() - caret(edit, start).x(); };
        QTRY_COMPARE(prefix(), 0);
        const int lines = block.layout()->lineCount();
        QVERIFY(lines > 1);
        const int end = static_cast<int>(source.size());
        const auto tail = caret(edit, end);
        editor.resize(1000, 420);
        QTRY_COMPARE(block.layout()->lineCount(), 1);
        QCOMPARE(prefix(), 0);
        editor.resize(360, 420);
        QTRY_COMPARE(caret(edit, end), tail);
        editor.zoom(4);
        QTRY_VERIFY(caret(edit, end) != tail);
        QCOMPARE(prefix(), 0);
        editor.zoom(0);
        QTRY_COMPARE(caret(edit, end), tail);

        QTextCursor change(block);
        change.setPosition(start + 2, QTextCursor::KeepAnchor);
        change.insertText("普通");
        QTRY_VERIFY(prefix() > 0);
        doc->undo();
        QTRY_COMPARE(prefix(), 0);
        QCOMPARE(caret(edit, end), tail);
        QCOMPARE(editor.getText(), source);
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

    static void previewTableWrapping() {
        ReadingView view;
        view.resize(560, 600);
        view.show();
        QCoreApplication::processEvents();

        const QString md =
            "| 序号 | 名称 | 详细说明与链接 |\n"
            "| :---: | :--- | :--- |\n"
            "| 1 | 短列 | 这是一段非常非常长的中文表格说明内容，用来验证在预览模式下当单元格内容很长时能够自动换行并将所有文字严格限制在单元格内部而不会超出边框或覆盖到相邻列中。 |\n"
            "| 2 | URL | https://example.com/very/long/unbroken/path/segment/without/any/spaces/at/all/for/wrapping/verification |\n"
            "| 3 | 换行 | 第一行<br>第二行很长很长很长很长很长很长很长很长很长很长很长很长很长很长 |\n\n"
            "正文段落用于增量编辑验证。\n\n"
            "| A | B |\n"
            "| --- | --- |\n"
            "| 1 | 2 |\n";

        view.setSource(md, QDir::currentPath(), true, 1);
        QCoreApplication::processEvents();

        auto *doc = view.document();
        auto *layout = doc->documentLayout();
        const auto rootFrames = doc->rootFrame()->childFrames();
        QList<QTextTable *> tables;
        for (auto *frame : rootFrames) {
            if (auto *tbl = qobject_cast<QTextTable *>(frame)) tables.append(tbl);
        }
        QCOMPARE(tables.size(), 2);

        const qreal available = view.viewport()->width() - 40.0;
        auto tableBounds = [&](QTextTable *tbl) {
            qreal minL = 1e12, minT = 1e12, maxR = -1e12, maxB = -1e12;
            for (int r = 0; r < tbl->rows(); ++r) {
                for (int c = 0; c < tbl->columns(); ++c) {
                    const auto cell = tbl->cellAt(r, c);
                    const auto cf = cell.format().toTableCellFormat();
                    const auto cr = layout->blockBoundingRect(cell.firstCursorPosition().block());
                    minL = qMin(minL, cr.left() - cf.leftPadding());
                    minT = qMin(minT, cr.top() - cf.topPadding());
                    maxR = qMax(maxR, cr.right() + cf.rightPadding());
                    maxB = qMax(maxB, cr.bottom() + cf.bottomPadding());
                }
            }
            return QRectF(QPointF(minL, minT), QPointF(maxR, maxB));
        };
        auto *longTable = tables.at(0);
        const QRectF longRect = tableBounds(longTable);
        qInfo() << "long table rect:" << longRect << "available:" << available;
        QVERIFY2(longRect.width() <= available + 1.5,
                 qPrintable(QString("table width %1 exceeds available %2").arg(longRect.width()).arg(available)));
        QVERIFY(qAbs(longRect.left() - 20.0) <= 1.0);

        // Short column stays single-line, long text and unbroken URL wrap inside their cells.
        const auto shortBlock = longTable->cellAt(1, 0).firstCursorPosition().block();
        const auto longZhBlock = longTable->cellAt(1, 2).firstCursorPosition().block();
        const auto longUrlBlock = longTable->cellAt(2, 2).firstCursorPosition().block();
        const auto brBlock = longTable->cellAt(3, 2).firstCursorPosition().block();
        qInfo() << "line counts -> short:" << shortBlock.layout()->lineCount()
                << "zh:" << longZhBlock.layout()->lineCount()
                << "url:" << longUrlBlock.layout()->lineCount()
                << "br:" << brBlock.layout()->lineCount();
        QCOMPARE(shortBlock.layout()->lineCount(), 1);
        QVERIFY(longZhBlock.layout()->lineCount() > 1);
        QVERIFY(longUrlBlock.layout()->lineCount() > 1);
        QVERIFY(brBlock.layout()->lineCount() >= 2);

        // Every line in every cell must fit inside its own cell bounding box and table bounds.
        for (int r = 0; r < longTable->rows(); ++r) {
            qreal prevRight = longRect.left() - 1.0;
            for (int c = 0; c < longTable->columns(); ++c) {
                const auto cell = longTable->cellAt(r, c);
                const auto block = cell.firstCursorPosition().block();
                const QRectF cellRect = layout->blockBoundingRect(block);
                QVERIFY2(cellRect.left() >= prevRight,
                         qPrintable(QString("cell (%1,%2) left %3 overlaps prev right %4").arg(r).arg(c).arg(cellRect.left()).arg(prevRight)));
                QVERIFY2(cellRect.right() <= longRect.right() + 1.5,
                         qPrintable(QString("cell (%1,%2) right %3 exceeds table right %4").arg(r).arg(c).arg(cellRect.right()).arg(longRect.right())));
                for (int i = 0; i < block.layout()->lineCount(); ++i) {
                    const auto line = block.layout()->lineAt(i);
                    QVERIFY2(line.naturalTextWidth() <= cellRect.width() + 2.0,
                             qPrintable(QString("cell (%1,%2) line %3 width %4 exceeds cell width %5")
                                            .arg(r).arg(c).arg(i).arg(line.naturalTextWidth()).arg(cellRect.width())));
                }
                prevRight = cellRect.right();
            }
        }

        // Compact short table should stay compact rather than stretching to full width.
        auto *shortTable = tables.at(1);
        const QRectF shortRect = tableBounds(shortTable);
        QVERIFY(shortRect.width() < available * 0.5);

        // Paint offscreen to verify custom rounded border/grid decoration rendering does not crash.
        const QPixmap painted = view.grab();
        QVERIFY(!painted.isNull());
        for (auto blk = doc->begin(); blk.isValid(); blk = blk.next()) {
            if (blk.text().contains(QStringLiteral("正文段落"))) {
                const QRectF paraRect = layout->blockBoundingRect(blk);
                qInfo() << "paragraph rect:" << paraRect;
                QVERIFY2(paraRect.top() >= longRect.bottom() + 12.0,
                         qPrintable(QString("paragraph top %1 too close to table bottom %2").arg(paraRect.top()).arg(longRect.bottom())));
                break;
            }
        }

        // Search and selection inside wrapped table cells.
        const auto found = view.findText();
        const QString searchText = found.value("text").toString();
        QVERIFY(searchText.contains(QStringLiteral("序号\t名称\t详细说明与链接")));
        const int matchPos = static_cast<int>(searchText.indexOf(QStringLiteral("严格限制")));
        QVERIFY(matchPos >= 0);
        view.selectMatch(matchPos, matchPos + 4);
        QCOMPARE(view.textCursor().selectedText(), QStringLiteral("严格限制"));

        // Incremental edit on surrounding paragraph and on the table itself.
        QString edited = md;
        edited.replace(QStringLiteral("正文段落用于增量编辑验证。"), QStringLiteral("更新后的段落文本。"));
        view.setSource(edited, QDir::currentPath(), false, 2);
        QCoreApplication::processEvents();
        QVERIFY(view.findText().value("text").toString().contains(QStringLiteral("更新后的段落文本。")));

        edited.replace(QStringLiteral("短列"), QStringLiteral("修改后短列"));
        view.setSource(edited, QDir::currentPath(), false, 3);
        QCoreApplication::processEvents();
        QVERIFY(view.findText().value("text").toString().contains(QStringLiteral("修改后短列")));

        // Verify PDF export succeeds with wrapped tables.
        QTemporaryDir pdfDir;
        QVERIFY(pdfDir.isValid());
        Notebook book;
        book.name = QStringLiteral("表格测试");
        book.type = QStringLiteral("ebook");
        book.path = pdfDir.path();
        Note note;
        note.id = QStringLiteral("t1");
        note.title = QStringLiteral("长表格");
        note.content = md;
        book.notes = {note};
        QString pdfError;
        const QString pdfPath = EbookExporter::exportBook(book, {}, EbookExporter::Format::Pdf, pdfDir.path(), &pdfError);
        QVERIFY2(!pdfPath.isEmpty(), qPrintable(pdfError));
        QVERIFY(QFileInfo(pdfPath).size() > 1000);
    }

    static void previewDiagramBeforeTable() {
        ReadingView view;
        view.resize(1100, 900);
        view.show();
        QCoreApplication::processEvents();

        const QString md =
            "### 5.3 建议的职责边界\n\n"
            "当前 Lua 和 MCP 直接依赖 `MainWindow`，建议逐步形成下图所示的依赖关系。\n\n"
            "```mermaid\n"
            "flowchart TB\n"
            "    UI[主窗口与工作区] --> Sessions[会话管理]\n"
            "    Lua[Lua] --> Sessions\n"
            "    MCP[MCP] --> Sessions\n"
            "    Sessions --> Control[终端操作与状态]\n"
            "    Control --> Local[本地 PTY]\n"
            "    Control --> SSH[SSH 会话与通道]\n"
            "    Control --> Serial[串口]\n"
            "    Control --> Transfer[传输协调]\n"
            "    Transfer --> Codec[协议与编解码]\n"
            "```\n\n"
            "| 组件 | 建议的第一步 | 后续演进与约束 |\n"
            "| --- | --- | --- |\n"
            "| SerialFileAccess | 利用现有 Transport 回调回放设备应答 | 再分离能力探测、批量任务和读写状态机 |\n"
            "| MainWindow | 迁出相对独立的 LocalDocsServer | 由会话管理负责连接与查找 |\n\n"
            "```mermaid\n"
            "flowchart LR\n"
            "    A[表格后图表] --> B[正常占位]\n"
            "```\n\n"
            "### 5.4 扩展接口与维护成本\n\n"
            "---\n\n"
            "| 列一 | 列二 |\n"
            "| --- | --- |\n"
            "| 分隔线后表格 | 正常显示 |\n";

        view.setSource(md, QDir::currentPath(), true, 1);
        QTRY_VERIFY_WITH_TIMEOUT(view.diagramDrawCount() >= 2, 5000);
        QCoreApplication::processEvents();

        auto *doc = view.document();
        auto *layout = doc->documentLayout();
        qreal diag1Bottom = -1.0;
        qreal tbl1Top = -1.0;
        qreal tbl1Bottom = -1.0;
        qreal diag2Top = -1.0;
        qreal diag2Bottom = -1.0;
        qreal heading54Top = -1.0;
        qreal ruleBottom = -1.0;
        qreal tbl2Top = -1.0;

        for (auto blk = doc->begin(); blk.isValid(); blk = blk.next()) {
            const auto fmt = blk.blockFormat();
            const auto rect = layout->blockBoundingRect(blk);
            if (fmt.stringProperty(DiagramId) == QStringLiteral("diagram-1")) {
                const auto fig = fmt.property(FigureRect).toRectF();
                diag1Bottom = rect.top() + fig.bottom();
            } else if (fmt.stringProperty(DiagramId) == QStringLiteral("diagram-2")) {
                const auto fig = fmt.property(FigureRect).toRectF();
                diag2Top = rect.top();
                diag2Bottom = rect.top() + fig.bottom();
            } else if (fmt.hasProperty(RuleLine)) {
                ruleBottom = rect.top() + fmt.lineHeight();
            } else if (blk.text().contains(QStringLiteral("5.4 扩展接口与维护成本"))) {
                heading54Top = rect.top();
            } else if (fmt.hasProperty(TableRowIndex)) {
                if (auto *tbl = QTextCursor(blk).currentTable()) {
                    const auto cell = tbl->cellAt(0, 0);
                    if (cell.firstCursorPosition().block() == blk) {
                        qreal minT = 1e12, maxB = -1e12;
                        for (int r = 0; r < tbl->rows(); ++r) {
                            for (int c = 0; c < tbl->columns(); ++c) {
                                const auto tc = tbl->cellAt(r, c);
                                const auto cf = tc.format().toTableCellFormat();
                                const auto cr = layout->blockBoundingRect(tc.firstCursorPosition().block());
                                minT = qMin(minT, cr.top() - cf.topPadding());
                                maxB = qMax(maxB, cr.bottom() + cf.bottomPadding());
                            }
                        }
                        if (tbl1Top < 0.0) {
                            tbl1Top = minT;
                            tbl1Bottom = maxB;
                        } else {
                            tbl2Top = minT;
                        }
                    }
                }
            }
        }
        qInfo() << "diag1Bottom:" << diag1Bottom << "tbl1Top:" << tbl1Top << "tbl1Bottom:" << tbl1Bottom
                << "diag2Top:" << diag2Top << "diag2Bottom:" << diag2Bottom
                << "heading54Top:" << heading54Top << "ruleBottom:" << ruleBottom << "tbl2Top:" << tbl2Top;
        QVERIFY(diag1Bottom > 200.0);
        QVERIFY2(tbl1Top >= diag1Bottom,
                 qPrintable(QString("table 1 top %1 overlaps diagram 1 bottom %2").arg(tbl1Top).arg(diag1Bottom)));
        QVERIFY2(diag2Top >= tbl1Bottom,
                 qPrintable(QString("diagram 2 top %1 overlaps table 1 bottom %2").arg(diag2Top).arg(tbl1Bottom)));
        QVERIFY2(heading54Top >= diag2Bottom,
                 qPrintable(QString("heading 5.4 top %1 overlaps diagram 2 bottom %2").arg(heading54Top).arg(diag2Bottom)));
        QVERIFY2(tbl2Top >= ruleBottom,
                 qPrintable(QString("table 2 top %1 overlaps rule bottom %2").arg(tbl2Top).arg(ruleBottom)));
        QVERIFY(!view.grab().isNull());
    }

    static void liveVsPreviewParity() {
        const QString md =
            "---\n"
            "title: 一致性对比测试\n"
            "author: QSNote\n"
            "---\n\n"
            "[[toc]]\n\n"
            "# 一级标题 H1\n\n"
            "## 二级标题 H2\n\n"
            "### 三级标题 H3\n\n"
            "#### 四级标题 H4\n\n"
            "##### 五级标题 H5\n\n"
            "###### 六级标题 H6\n\n"
            "正文包含 **加粗**、*斜体*、~~删除线~~、==高亮文本==、`inline_code()`、<kbd>Ctrl</kbd>+<kbd>S</kbd>、"
            "[链接](https://example.com)、https://bare.example.org、x^2^、H~2~O、<u>下划线</u>、"
            "<font color=\"#e11d48\">红字</font>、脚注[^1]、实体 &amp;、Emoji :rocket: 以及行内公式 $E = mc^2$。\n\n"
            "> 一级引用段落，展示柔和圆角底板与左侧强调条。\n"
            "> > 二级嵌套引用段落，展示更深一层的卡片背景。\n\n"
            "- 一级无序项\n"
            "  - 二级无序项\n"
            "    - 三级无序项\n"
            "1. 有序列表第一项\n"
            "2. 有序列表第二项\n"
            "- [ ] 未完成任务\n"
            "- [x] 已完成任务\n\n"
            "---\n\n"
            "```cpp\n"
            "// 带语言围栏代码块与长行换行测试\n"
            "int computeSum(int a, int b) {\n"
            "    return a + b; // 这是一段较长的注释用于验证代码块在窗口内自动换行而不被截断\n"
            "}\n"
            "```\n\n"
            "```\n"
            "无语言围栏代码块 plain text\n"
            "```\n\n"
            "| 序号 | 名称 | 说明与样式 |\n"
            "| :---: | :--- | :--- |\n"
            "| 1 | 斑马纹行1 | 包含 `code` 与 **加粗** |\n"
            "| 2 | 斑马纹行2 | 普通单元格文本 |\n"
            "| 3 | 斑马纹行3 | 带 [链接](https://example.com) |\n\n"
            "> [!NOTE]\n"
            "> GitHub 风格提示框，包含 `inlineCode`、**强调** 与较长文本自动换行验证，确保即写即看模式能够完整渲染而不是放弃回退。\n\n"
            "::: alert-warning\n"
            "第一段警告内容，包含 `warning` 代码。\n\n"
            "第二段警告内容，验证多段落提示框。\n"
            ":::\n\n"
            "::: steps\n"
            "1. **★准备环境**\n\n"
            "   安装 Qt 6 与 CMake，确保 `cmake --build` 可以正常运行并自动换行显示完整说明。\n\n"
            "2. **构建验证**\n\n"
            "   执行 `test_livepreview` 检查显示一致性。\n"
            ":::\n\n"
            "$$\n"
            "\\int_0^1 x^2 \\, dx = \\frac{1}{3}\n"
            "$$\n\n"
            "```mermaid\n"
            "flowchart LR\n"
            "    A[预览模式] --> B[即写即看]\n"
            "    B --> C[视觉一致]\n"
            "```\n\n"
            "[^1]: 脚注说明内容。\n";

        const QString dumpDir = qEnvironmentVariable("QSNOTE_DUMP_PARITY_DIR");
        const QString prevMode = QSettings().value("Appearance/mode", "system").toString();
        const auto restoreMode = qScopeGuard([prevMode] {
            QSettings().setValue("Appearance/mode", prevMode);
            QSettings().sync();
        });

        for (const QString &mode : {QStringLiteral("light"), QStringLiteral("dark")}) {
            QSettings().setValue("Appearance/mode", mode);
            QSettings().sync();

            ReadingView preview;
            preview.resize(620, 2600);
            preview.show();
            preview.setSource(md, QDir::currentPath(), true, 1);
            QTRY_VERIFY_WITH_TIMEOUT(preview.diagramDrawCount() >= 1, 5000);
            QCoreApplication::processEvents();

            MarkdownEditor editor;
            editor.resize(620, 2600);
            editor.setViewModes(false, true);
            editor.setRenderingActive(true);
            editor.show();
            editor.setText(md);
            // Move cursor to the very end so all blocks above render in live preview state,
            // then scroll back to top so the full document is visible from line 0.
            auto *edit = editor.getTextEdit();
            QTextCursor endCur(editor.document());
            endCur.movePosition(QTextCursor::End);
            edit->setTextCursor(endCur);
            QTest::qWait(800);
            edit->verticalScrollBar()->setValue(0);
            QCoreApplication::processEvents();

            // Verify key cards rendered in live preview (metadata, toc, code, alerts, steps, math, mermaid).
            const int totalPreviewImages = [&] {
                int count = 0;
                for (auto b = editor.document()->begin(); b.isValid(); b = b.next()) {
                    const auto *data = vte::TextBlockData::get(b);
                    if (data && data->getBlockPreviewData() && !data->getBlockPreviewData()->getPreviewData().isEmpty()) ++count;
                }
                return count;
            }();
            qInfo() << mode << "live preview rendered blocks:" << totalPreviewImages;
            QVERIFY2(totalPreviewImages >= 7,
                     qPrintable(QString("Expected >= 7 previewed blocks in %1 mode, got %2").arg(mode).arg(totalPreviewImages)));

            if (!dumpDir.isEmpty()) {
                QDir().mkpath(dumpDir);
                const QPixmap pShot = preview.grab();
                const QPixmap lShot = editor.grab();
                const int w = pShot.width() + lShot.width() + 20;
                const int h = qMax(pShot.height(), lShot.height()) + 32;
                QPixmap combined(w, h);
                combined.fill(mode == "dark" ? QColor("#0d1117") : QColor("#e5e7eb"));
                QPainter p(&combined);
                p.setPen(mode == "dark" ? Qt::white : Qt::black);
                p.drawText(QRect(0, 0, pShot.width(), 28), Qt::AlignCenter, QStringLiteral("Preview (ReadingView) - ") + mode);
                p.drawText(QRect(pShot.width() + 20, 0, lShot.width(), 28), Qt::AlignCenter, QStringLiteral("Live Preview (MarkdownEditor) - ") + mode);
                p.drawPixmap(0, 30, pShot);
                p.drawPixmap(pShot.width() + 20, 30, lShot);
                p.end();
                combined.save(QDir(dumpDir).filePath(QStringLiteral("parity_%1.png").arg(mode)));
            }
        }
    }

private:
    QTemporaryDir directory_;
};

QTEST_MAIN(LivePreviewTest)
#include "livepreview.moc"
