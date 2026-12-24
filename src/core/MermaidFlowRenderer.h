#pragma once

#include <QImage>
#include <QStringList>

class MermaidFlowRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidFlowRenderer(const QString &source, Target target = Target::Export, qreal scale = 1);
    [[nodiscard]] bool isValid() const { return !labels_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    struct Span {
        QString text;
        bool bold = false;
        bool italic = false;
    };
    using Line = QList<Span>;

    Target target_;
    bool fork_ = false;
    bool join_ = false;
    bool cycle_ = false;
    int diamondIndex_ = -1;
    QString direction_;
    QStringList edgeLabels_;
    QList<QRectF> edgeBoxes_;
    QList<QList<Line>> labels_;
    QList<QRectF> nodes_;
    QSizeF size_;
};
