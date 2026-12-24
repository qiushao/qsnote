#pragma once

#include <QImage>
#include <QStringList>

class MermaidFlowRenderer {
public:
    explicit MermaidFlowRenderer(const QString &source);
    [[nodiscard]] bool isValid() const { return !labels_.isEmpty(); }
    [[nodiscard]] QImage snapshot() const;

private:
    QString direction_;
    QStringList labels_;
};
