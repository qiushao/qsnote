#pragma once

#include <QImage>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

class QPainter;

class MermaidClassRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidClassRenderer(const QString &source, Target target = Target::Export, qreal scale = 1);
    [[nodiscard]] bool isValid() const { return !classes_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    void paint(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    enum class Marker { None, Dependency, Extension, Composition, Aggregation };

    struct ClassNode {
        QString id;
        QString name;
        QString annotation;
        QStringList members;
        QStringList methods;
        QRectF rect;
        qreal lineHeight = 17;
        qreal divider1 = 0;
        qreal divider2 = 0;
        qreal membersTop = 0;
        qreal methodsTop = 0;
        int rank = 0;
        int order = 0;
    };

    struct Relation {
        int from = 0;
        int to = 0;
        bool dashed = false;
        Marker startMarker = Marker::None;
        Marker endMarker = Marker::None;
        QString startCard;
        QString endCard;
        QString label;
        QRectF labelBox;
        QList<QPointF> points;
    };

    bool parseSimple(const QString &source, qreal readingScale);
    bool parseExtended(const QString &source);
    void paintSimple(QPainter &painter, int start, int end) const;
    void paintExtended(QPainter &painter, int start, int end) const;

    Target target_;
    bool extended_ = false;
    bool horizontal_ = false;
    bool reverse_ = false;
    qreal itemStep_ = 3;
    QList<ClassNode> classes_;
    QList<Relation> relations_;
    QSizeF size_;
};
