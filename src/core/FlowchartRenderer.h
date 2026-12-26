#ifndef QSNOTE_FLOWCHARTRENDERER_H
#define QSNOTE_FLOWCHARTRENDERER_H

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QSizeF>
#include <QString>

class FlowchartRenderer {
public:
    struct Result {
        QByteArray png;
        QImage image;
        QSize logicalSize;
        QSizeF naturalSize;
        QString error;
    };

    [[nodiscard]] static Result render(const QString &source, qreal scale = 2.0, qreal zoom = 1.0, bool encodePng = true);
};

#endif
