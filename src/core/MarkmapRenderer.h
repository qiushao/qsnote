#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QString>

class MarkmapRenderer {
public:
    explicit MarkmapRenderer(const QString &source);
    [[nodiscard]] bool isValid() const { return !nodes_.isEmpty(); }
    [[nodiscard]] QImage snapshot() const;

private:
    struct Node {
        QString label;
        QList<int> children;
        QRectF rect;
        QColor color;
        qreal stroke = 0;
        [[nodiscard]] QPointF anchor() const { return rect.bottomRight() + QPointF(0, stroke / 2); }
    };

    QList<Node> nodes_;
    int root_ = 0;
    QRectF bounds_;
    void layout();
    void paint(QPainter &painter) const;
};
