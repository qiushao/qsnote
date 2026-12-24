#pragma once

#include <QImage>
#include <QStringList>

class MermaidFlowRenderer {
public:
    explicit MermaidFlowRenderer(const QString &source);
    [[nodiscard]] bool isValid() const { return !labels_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const;
    [[nodiscard]] QImage snapshot(QSize cardPixels = {}) const;

private:
    QString direction_;
    QStringList labels_;
};
