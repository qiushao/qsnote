#pragma once

#include "PlainTextEditor.h"
#include "core/LargeTextBuffer.h"
#include <memory>

class LargeTextEditor : public PlainTextEditor {
    Q_OBJECT
public:
    LargeTextEditor(std::shared_ptr<LargeTextBuffer> buffer, QWidget *parent);
    [[nodiscard]] LargeTextBuffer &buffer() const { return *buffer_; }
    [[nodiscard]] qsizetype anchor() const { return anchor_; }
    [[nodiscard]] qsizetype position() const { return position_; }
    [[nodiscard]] qsizetype firstLine() const { return firstLine_; }
    void selectRange(qsizetype anchor, qsizetype position);
    void setBuffer(std::shared_ptr<LargeTextBuffer> buffer);
    void refreshWindow();
    bool replaceRange(qsizetype position, qsizetype length, QStringView insertion);

signals:
    void edited();
    void storageError(const QString &error);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QMimeData *createMimeDataFromSelection() const override;
    void prepareMenu(QMenu *menu) override;

private:
    void loadWindow(qsizetype line);
    void updateScroll();
    void showCursor();
    void rememberCursor();
    void applyChange(int position, int removed, int added);
    void replay(bool undo);
    std::shared_ptr<LargeTextBuffer> buffer_;
    QScrollBar *scroll_;
    QTimer *recenter_;
    qsizetype firstLine_ = 0;
    qsizetype start_ = 0;
    qsizetype anchor_ = 0;
    qsizetype position_ = 0;
    bool loading_ = false;
};
