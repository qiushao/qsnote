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
    [[nodiscard]] bool supportsInteraction() const { return isValid(); }
    [[nodiscard]] QSizeF viewSize() const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}) const;

    void fit(QSizeF size);
    void pan(const QPointF &delta) { origin_ += delta; }
    [[nodiscard]] int toggleAt(QPointF point) const;
    [[nodiscard]] QString linkAt(QPointF point) const;
    void toggle(int index, bool subtree);
    [[nodiscard]] MarkmapRenderer transitionFrom(const MarkmapRenderer &before, int index, qreal progress) const;
    [[nodiscard]] QString visibleText() const;
    void paintView(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;

private:
    struct Span {
        QString text;
        QString link;
        bool bold = false;
        bool italic = false;
        bool code = false;
        bool strike = false;
        qreal x = 0;
        qreal width = 0;
        [[nodiscard]] QFont font(int size) const;
    };

    struct Node {
        QString label;
        QList<Span> spans;
        QList<int> children;
        QRectF rect;
        QColor color;
        qreal stroke = 0;
        bool folded = false;
        bool visible = true;
        qreal opacity = 1;
    };

    QList<Node> nodes_;
    int root_ = 0;
    bool cards_ = false;
    QRectF bounds_;
    QPointF origin_;
    qreal scale_ = 1;
    [[nodiscard]] QMarginsF padding() const { return cards_ ? QMarginsF(12, 6, 12, 6) : QMarginsF(8, 0, 8, 0); }
    [[nodiscard]] QPointF anchor(const Node &node) const;
    void layout();
    void paint(QPainter &painter, int start = 0, int end = 0) const;
};
