#pragma once

#include <QImage>
#include <QList>
#include <QString>

class QPainter;

class MermaidPieRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidPieRenderer(const QString &source, Target target = Target::Export, qreal readingScale = 1);
    [[nodiscard]] bool isValid() const { return !entries_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    void paint(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    struct Entry {
        QString label;
        QString legendText;
        double value = 0;
        int colorIndex = 0;
    };

    struct Slice {
        int entryIndex = 0;
        qreal startAngle = 0;
        qreal endAngle = 0;
        QString percentText;
        qreal labelX = 0;
        qreal labelY = 0;
    };

    Target target_ = Target::Export;
    qreal readingScale_ = 1;
    qreal viewMinX_ = 0;
    QString title_;
    QList<Entry> entries_;
    QList<Slice> slices_;
    QSizeF size_;
};
