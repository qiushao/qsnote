#ifndef QSNOTE_PLOTRENDERER_H
#define QSNOTE_PLOTRENDERER_H

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QSizeF>
#include <QString>

class PlotRenderer {
public:
    struct Result {
        QByteArray png;
        QImage image;
        QSize logicalSize;
        QSizeF naturalSize;
        QString error;
    };

    [[nodiscard]] static Result renderSimplePlot(const QString &source, qreal availableWidth = 800.0, qreal scale = 2.0, qreal zoom = 1.0, bool encodePng = true);
};

#endif
