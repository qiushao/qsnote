#ifndef QSNOTE_FUNCTIONPLOTRENDERER_H
#define QSNOTE_FUNCTIONPLOTRENDERER_H

#include <QByteArray>
#include <QImage>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>

class FunctionPlotRenderer {
public:
    struct InteractiveState {
        double xMin = -6.0;
        double xMax = 6.0;
        double yMin = -4.0;
        double yMax = 4.0;
        bool hasHover = false;
        double hoverX = 0.0;
        double hoverY = 0.0;
        bool initialized = false;
    };

    struct Result {
        QByteArray png;
        QImage image;
        QSize logicalSize;
        QSizeF naturalSize;
        QString error;
        bool interactive = false;
        QRectF plotArea;
        bool xLog = false;
        bool yLog = false;
        bool xInvert = false;
        bool yInvert = false;
        InteractiveState state;
    };

    [[nodiscard]] static Result render(const QString &source,
                                       qreal availableWidth = 800.0,
                                       bool interactive = false,
                                       qreal scale = 2.0,
                                       qreal zoom = 1.0,
                                       const InteractiveState *overrideState = nullptr,
                                       bool encodePng = true);
};

#endif
