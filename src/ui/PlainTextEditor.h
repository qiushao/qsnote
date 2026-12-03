#ifndef QSNOTE_PLAINTEXTEDITOR_H
#define QSNOTE_PLAINTEXTEDITOR_H

#include <QPlainTextEdit>

class PlainTextEditor : public QPlainTextEdit {
public:
    explicit PlainTextEditor(QWidget *parent);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void highlightCurrentLine();
    void updateLineNumberArea();

    QWidget *lineNumberArea_;
    bool lineNumbersVisible_ = true;
};

#endif
