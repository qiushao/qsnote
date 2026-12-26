#ifndef QSNOTE_LAYERARCHRENDERER_H
#define QSNOTE_LAYERARCHRENDERER_H

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QSizeF>
#include <QString>

class LayerArchRenderer {
public:
    struct Result {
        QByteArray png;
        QImage image;
        QSize logicalSize;
        QSizeF naturalSize;
        QString error;
    };

    [[nodiscard]] static Result render(const QString &source, qreal availableWidth = 680.0, qreal scale = 2.0, qreal zoom = 1.0, bool encodePng = true);
};

#endif
