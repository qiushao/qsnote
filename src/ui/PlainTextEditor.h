#ifndef QSNOTE_PLAINTEXTEDITOR_H
#define QSNOTE_PLAINTEXTEDITOR_H

#include <QPlainTextEdit>

class PlainTextEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit PlainTextEditor(QWidget *parent);
    void setAnnotationArea(QWidget *area);

signals:
    void preparingMenu(QMenu *menu);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

    void setLineWindow(qsizetype first, qsizetype total, int rightMargin);
    virtual void prepareMenu(QMenu *) {}

private:
    qsizetype firstLine_ = 0;
    qsizetype totalLines_ = 0;
    int rightMargin_ = 0;
    void highlightCurrentLine();
    void updateLineNumberArea();

    QWidget *annotationArea_ = nullptr;
    QWidget *lineNumberArea_;
    bool lineNumbersVisible_ = true;
};

#endif
