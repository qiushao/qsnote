#pragma once

#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>
#include <QStringList>

class MermaidClassRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidClassRenderer(const QString &source, Target target = Target::Export, qreal scale = 1);
    [[nodiscard]] bool isValid() const { return !classes_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    enum class Marker { None, Dependency, Extension, Composition, Aggregation };

    struct ClassNode {
        QString name;
        QStringList members;
        QStringList methods;
        QRectF rect;
        qreal lineHeight = 17;
        qreal divider1 = 0;
        qreal divider2 = 0;
        qreal membersTop = 0;
        qreal methodsTop = 0;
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
    };

    Target target_;
    bool horizontal_ = false;
    qreal itemStep_ = 3;
    QList<ClassNode> classes_;
    QList<Relation> relations_;
    QSizeF size_;
};
