#pragma once

#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>
#include <QStringList>

class QPainter;

class MermaidXYChartRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidXYChartRenderer(const QString &source, Target target = Target::Export,
                                    qreal viewportWidth = 700, qreal readingScale = 1);
    [[nodiscard]] bool isValid() const { return !plots_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    void paint(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    enum class AxisType { Band, Linear };
    enum class PlotType { Bar, Line };

    struct Axis {
        AxisType type = AxisType::Band;
        QString title;
        QStringList categories;
        double minVal = 0;
        double maxVal = 0;
        QList<double> linearTicks;
        QStringList tickLabels;
        QRectF rect;
        qreal rangeStart = 0;
        qreal rangeEnd = 0;
        qreal outerPadding = 0;
        qreal titleTextHeight = 0;
        qreal labelTextHeight = 0;
        bool showAxisLine = false;
        bool showLabel = false;
        bool showTick = false;
        bool showTitle = false;
        bool reverseLinear = false;

        [[nodiscard]] qreal innerStart() const { return rangeStart + outerPadding; }
        [[nodiscard]] qreal innerEnd() const { return rangeEnd - outerPadding; }
        [[nodiscard]] qreal tickDistance() const;
        [[nodiscard]] qreal scaleBand(int index) const;
        [[nodiscard]] qreal scaleLinear(double value) const;
    };

    struct Plot {
        PlotType type = PlotType::Bar;
        QString title;
        QColor color;
        QList<double> values;
        QList<double> linearX;
    };

    Target target_ = Target::Export;
    qreal readingScale_ = 1;
    bool horizontal_ = false;
    QString title_;
    QRectF titleRect_;
    bool showChartTitle_ = false;
    QRectF plotRect_;
    QRectF legendRect_;
    QList<int> legendPlots_;
    Axis xAxis_;
    Axis yAxis_;
    QList<Plot> plots_;
    QSizeF size_;
};
