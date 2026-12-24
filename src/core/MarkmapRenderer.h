#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QString>

class MarkmapRenderer {
public:
    static QString fromMermaid(const QString &source);
    explicit MarkmapRenderer(const QString &source);
    [[nodiscard]] bool isValid() const { return !nodes_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}) const;

    void fit(QSizeF size);
    void pan(const QPointF &delta) { origin_ += delta; }
    [[nodiscard]] int toggleAt(QPointF point) const;
    void toggle(int index, bool subtree);
    [[nodiscard]] MarkmapRenderer transitionFrom(const MarkmapRenderer &before, int index, qreal progress) const;
    [[nodiscard]] QString visibleText() const;
    void paintView(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;

private:
    struct Node {
        QString label;
        QList<int> children;
        QRectF rect;
        QColor color;
        qreal stroke = 0;
        bool folded = false;
        bool visible = true;
        qreal opacity = 1;
        [[nodiscard]] QPointF anchor() const { return rect.bottomRight() + QPointF(0, stroke / 2); }
    };

    QList<Node> nodes_;
    int root_ = 0;
    QRectF bounds_;
    QPointF origin_;
    qreal scale_ = 1;
    void layout();
    void paint(QPainter &painter, int start = 0, int end = 0) const;
};
