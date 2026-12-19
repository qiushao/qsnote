#include "LargeTextEditor.h"
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTimer>
#include <utility>

namespace {
constexpr qsizetype windowLines = 384;
}

LargeTextEditor::LargeTextEditor(std::shared_ptr<LargeTextBuffer> buffer, QWidget *parent)
    : PlainTextEditor(parent), buffer_(std::move(buffer)), scroll_(new QScrollBar(Qt::Vertical, this)), recenter_(new QTimer(this)) {
    // Qt owns the local visual lines. The outer scrollbar addresses logical lines.
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setUndoRedoEnabled(false); // The buffer owns undo across window changes.
    scroll_->setObjectName("documentScroll");
    recenter_->setSingleShot(true);
    connect(scroll_, &QScrollBar::valueChanged, this, [this](int line) { loadWindow(line); });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (!loading_) updateScroll();
    });
    connect(recenter_, &QTimer::timeout, this, [this] {
        const auto first = firstVisibleBlock();
        const auto line = firstLine_ + first.blockNumber();
        const auto wrapped = verticalScrollBar()->value() - first.firstLineNumber();
        loadWindow(line);
        if (wrapped > 0) verticalScrollBar()->setValue(verticalScrollBar()->value() + wrapped);
    });
    connect(document(), &QTextDocument::contentsChange, this, &LargeTextEditor::applyChange);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &LargeTextEditor::rememberCursor);
    connect(this, &QPlainTextEdit::selectionChanged, this, &LargeTextEditor::rememberCursor);
    loadWindow(0);
}

void LargeTextEditor::loadWindow(qsizetype line) {
    recenter_->stop();
    const QScopedValueRollback<bool> guard(loading_, true);
    const auto count = buffer_->lineCount();
    const auto first = qBound<qsizetype>(0, line - windowLines / 3, qMax<qsizetype>(0, count - windowLines));
    const auto begin = buffer_->lineStart(first);
    const auto end = first + windowLines >= count ? buffer_->size() : buffer_->lineStart(first + windowLines) - 1;
    if (begin < 0 || end < begin) {
        emit storageError(buffer_->errorString());
        return;
    }
    const auto content = buffer_->text(begin, end - begin);
    if (content.size() != end - begin) {
        emit storageError(buffer_->errorString());
        return;
    }
    firstLine_ = first;
    start_ = begin;
    setPlainText(content);
    setLineWindow(firstLine_, count, scroll_->sizeHint().width());
    showCursor();
    const auto top = document()->findBlockByNumber(static_cast<int>(line - first));
    if (top.isValid()) verticalScrollBar()->setValue(top.firstLineNumber());
    updateScroll();
}

void LargeTextEditor::resizeEvent(QResizeEvent *event) {
    PlainTextEditor::resizeEvent(event);
    const auto rect = contentsRect();
    const int width = scroll_->sizeHint().width();
    scroll_->setGeometry(rect.right() - width + 1, rect.top(), width, rect.height());
    updateScroll();
}

void LargeTextEditor::updateScroll() {
    const auto top = firstVisibleBlock().blockNumber();
    const auto count = buffer_->lineCount();
    const QSignalBlocker blocker(scroll_);
    scroll_->setRange(0, static_cast<int>(qMin<qsizetype>(count - 1, INT_MAX)));
    scroll_->setPageStep(qMax(1, viewport()->height() / fontMetrics().height()));
    scroll_->setValue(static_cast<int>(firstLine_ + top));
    setLineWindow(firstLine_, count, scroll_->sizeHint().width());
    if (loading_) return;
    if ((firstLine_ && top < 48) || (firstLine_ + blockCount() < count && top + 96 >= blockCount())
        || blockCount() > 2 * windowLines) recenter_->start(0);
}

void LargeTextEditor::showCursor() {
    const QScopedValueRollback<bool> guard(loading_, true);
    const auto local = [this](qsizetype offset) {
        return static_cast<int>(qBound(qsizetype(0), offset - start_, qsizetype(document()->characterCount() - 1)));
    };
    QTextCursor cursor(document());
    cursor.setPosition(local(anchor_));
    cursor.setPosition(local(position_), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
}

void LargeTextEditor::rememberCursor() {
    if (loading_) return;
    const auto cursor = textCursor();
    if (!cursor.hasSelection() || (cursor.anchor() != 0 && cursor.anchor() != document()->characterCount() - 1))
        anchor_ = start_ + cursor.anchor();
    position_ = start_ + cursor.position();
}

void LargeTextEditor::selectRange(qsizetype anchor, qsizetype position) {
    anchor_ = anchor;
    position_ = position;
    if (position < start_ || position >= start_ + document()->characterCount()) loadWindow(buffer_->lineAt(position));
    showCursor();
    ensureCursorVisible();
}

void LargeTextEditor::setBuffer(std::shared_ptr<LargeTextBuffer> buffer) {
    if (buffer_ == buffer) return;
    buffer_ = std::move(buffer);
    refreshWindow();
    emit edited();
}

void LargeTextEditor::refreshWindow() {
    anchor_ = qMin(anchor_, buffer_->size());
    position_ = qMin(position_, buffer_->size());
    loadWindow(buffer_->lineAt(position_));
}

void LargeTextEditor::applyChange(int position, int removed, int added) {
    if (loading_ || (!removed && !added)) return;
    QTextCursor cursor(document());
    cursor.setPosition(position);
    cursor.setPosition(position + added, QTextCursor::KeepAnchor);
    const auto inserted = cursor.selectedText().replace(QChar::ParagraphSeparator, '\n');
    auto begin = start_ + position;
    auto end = begin + removed;
    // A selection may extend past the part represented by the local cursor.
    if (removed && begin == start_) begin = qMin(begin, qMin(anchor_, position_));
    if (removed && position + added == document()->characterCount() - 1) end = qMax(end, qMax(anchor_, position_));
    if (!buffer_->replace(begin, end - begin, inserted)) {
        QTimer::singleShot(0, this, &LargeTextEditor::refreshWindow);
        emit storageError(buffer_->errorString());
        return;
    }
    if (begin < start_) {
        start_ = begin;
        firstLine_ = buffer_->lineAt(begin);
        recenter_->start(0);
    }
    updateScroll();
    emit edited();
}

bool LargeTextEditor::replaceRange(qsizetype position, qsizetype length, QStringView insertion) {
    if (!buffer_->replace(position, length, insertion)) {
        emit storageError(buffer_->errorString());
        return false;
    }
    anchor_ = position_ = position + insertion.size();
    refreshWindow();
    emit edited();
    return true;
}

void LargeTextEditor::replay(bool undo) {
    if (undo ? !buffer_->canUndo() : !buffer_->canRedo()) return;
    const auto caret = undo ? buffer_->undo() : buffer_->redo();
    if (caret < 0) {
        emit storageError(buffer_->errorString());
        return;
    }
    anchor_ = position_ = caret;
    refreshWindow();
    emit edited();
}

void LargeTextEditor::keyPressEvent(QKeyEvent *event) {
    if (event->matches(QKeySequence::Undo)) return replay(true);
    if (event->matches(QKeySequence::Redo)) return replay(false);
    if (event->matches(QKeySequence::SelectAll)) return selectRange(0, buffer_->size());
    if (event->matches(QKeySequence::MoveToStartOfDocument)) return selectRange(0, 0);
    if (event->matches(QKeySequence::MoveToEndOfDocument)) return selectRange(buffer_->size(), buffer_->size());
    if (event->matches(QKeySequence::SelectStartOfDocument)) return selectRange(anchor_, 0);
    if (event->matches(QKeySequence::SelectEndOfDocument)) return selectRange(anchor_, buffer_->size());
    if (position_ < start_ || position_ >= start_ + document()->characterCount()) selectRange(anchor_, position_);
    PlainTextEditor::keyPressEvent(event);
}

void LargeTextEditor::inputMethodEvent(QInputMethodEvent *event) {
    if (position_ < start_ || position_ >= start_ + document()->characterCount()) selectRange(anchor_, position_);
    PlainTextEditor::inputMethodEvent(event);
}

void LargeTextEditor::mousePressEvent(QMouseEvent *event) {
    if (!(event->modifiers() & Qt::ShiftModifier)) anchor_ = start_ + cursorForPosition(event->pos()).position();
    PlainTextEditor::mousePressEvent(event);
}

void LargeTextEditor::mouseMoveEvent(QMouseEvent *event) {
    if (event->buttons() & Qt::LeftButton) {
        const auto cursor = cursorForPosition(event->pos());
        selectRange(anchor_, start_ + cursor.position());
    } else PlainTextEditor::mouseMoveEvent(event);
}

QMimeData *LargeTextEditor::createMimeDataFromSelection() const {
    auto *data = new QMimeData;
    data->setText(buffer_->text(qMin(anchor_, position_), qAbs(position_ - anchor_)));
    return data;
}

void LargeTextEditor::prepareMenu(QMenu *menu) {
    for (auto *action : menu->actions()) {
        const auto name = action->objectName();
        if (name == "edit-undo" || name == "edit-redo") {
            const bool undo = name == "edit-undo";
            action->setEnabled(undo ? buffer_->canUndo() : buffer_->canRedo());
            action->disconnect();
            connect(action, &QAction::triggered, this, [this, undo] { replay(undo); });
        } else if (name == "select-all") {
            action->disconnect();
            connect(action, &QAction::triggered, this, [this] { selectRange(0, buffer_->size()); });
        }
    }
}
