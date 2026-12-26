#include "PlainTextEditor.h"
#include "Theme.h"
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QFontInfo>
#include <QMenu>
#include <QPainter>
#include <QScopedPointer>
#include <QTextBlock>
#include <QWheelEvent>

PlainTextEditor::PlainTextEditor(QWidget *parent) : QPlainTextEdit(parent), lineNumberArea_(new QWidget(this)) {
    lineNumberArea_->setObjectName("lineNumberArea");
    lineNumberArea_->installEventFilter(this);
    connect(this, &QPlainTextEdit::blockCountChanged, this, [this] { updateLineNumberArea(); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &rect, int dy) {
        if (dy != 0) lineNumberArea_->scroll(0, dy);
        else
            lineNumberArea_->update(0, rect.y(), lineNumberArea_->width(), rect.height());
        if (rect.contains(viewport()->rect())) updateLineNumberArea();
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &PlainTextEditor::highlightCurrentLine);
    updateLineNumberArea();
    highlightCurrentLine();
}

void PlainTextEditor::resizeEvent(QResizeEvent *event) {
    QPlainTextEdit::resizeEvent(event);
    updateLineNumberArea();
}

void PlainTextEditor::changeEvent(QEvent *event) {
    QPlainTextEdit::changeEvent(event);
    if (event->type() == QEvent::FontChange) {
        updateLineNumberArea();
    } else if (event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange) {
        highlightCurrentLine();
        lineNumberArea_->update();
    }
}

void PlainTextEditor::wheelEvent(QWheelEvent *event) {
    if (!(event->modifiers() & Qt::ControlModifier)) {
        QPlainTextEdit::wheelEvent(event);
        return;
    }

    const int steps = event->angleDelta().y() / 120;
    const int currentSize = font().pointSize() > 0 ? font().pointSize() : fontInfo().pointSize();
    const int nextSize = qMax(2, currentSize + steps);
    if (steps != 0 && nextSize != currentSize) {
        setStyleSheet(QStringLiteral("QPlainTextEdit { font-size: %1pt; }").arg(nextSize));
    }
    event->accept();
}

void PlainTextEditor::contextMenuEvent(QContextMenuEvent *event) {
    const QScopedPointer<QMenu> menu(createStandardContextMenu());
    prepareMenu(menu.data());
    emit preparingMenu(menu.data());
    menu->addSeparator();
    auto *showLineNumbers = menu->addAction(QCoreApplication::translate("PlainTextEditor", "显示行号"));
    showLineNumbers->setCheckable(true);
    showLineNumbers->setChecked(lineNumbersVisible_);
    connect(showLineNumbers, &QAction::toggled, this, [this](bool checked) {
        lineNumbersVisible_ = checked;
        updateLineNumberArea();
    });
    menu->exec(event->globalPos());
}

bool PlainTextEditor::eventFilter(QObject *watched, QEvent *event) {
    if (watched != lineNumberArea_ || event->type() != QEvent::Paint) return QPlainTextEdit::eventFilter(watched, event);
    QPainter painter(lineNumberArea_);
    painter.fillRect(lineNumberArea_->rect(), Theme::color("panel"));
    painter.setPen(Theme::color("textDim"));
    painter.setFont(font());
    auto block = firstVisibleBlock();
    qreal top = blockBoundingGeometry(block).translated(contentOffset()).top();
    while (block.isValid() && top < lineNumberArea_->height()) {
        const qreal height = blockBoundingRect(block).height();
        if (block.isVisible() && top + height >= 0) {
            painter.drawText(0, qRound(top), lineNumberArea_->width() - 6, fontMetrics().height(), Qt::AlignRight, QString::number(firstLine_ + block.blockNumber() + 1));
        }
        top += height;
        block = block.next();
    }
    return true;
}

void PlainTextEditor::highlightCurrentLine() {
    QTextEdit::ExtraSelection selection;
    selection.format.setBackground(Theme::color("hoverSoft"));
    selection.format.setProperty(QTextFormat::FullWidthSelection, true);
    selection.cursor = textCursor();
    selection.cursor.clearSelection();
    setExtraSelections({selection});
}

void PlainTextEditor::setLineWindow(qsizetype first, qsizetype total, int rightMargin) {
    if (firstLine_ == first && totalLines_ == total && rightMargin_ == rightMargin) return;
    firstLine_ = first;
    totalLines_ = total;
    rightMargin_ = rightMargin;
    updateLineNumberArea();
}

void PlainTextEditor::setAnnotationArea(QWidget *area) {
    annotationArea_ = area;
    updateLineNumberArea();
}

void PlainTextEditor::updateLineNumberArea() {
    const int width = lineNumbersVisible_ ? 12 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * static_cast<int>(QString::number(totalLines_ ? totalLines_ : blockCount()).size()) : 0;
    const int extra = annotationArea_ ? annotationArea_->width() : 0;
    setViewportMargins(width + extra, 0, rightMargin_, 0);
    if (annotationArea_) annotationArea_->setGeometry(contentsRect().left(), viewport()->geometry().top(), extra, viewport()->height());
    lineNumberArea_->setGeometry(contentsRect().left() + extra, viewport()->geometry().top(), width, viewport()->height());
    lineNumberArea_->setVisible(lineNumbersVisible_);
    lineNumberArea_->update();
}
