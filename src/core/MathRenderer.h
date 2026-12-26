#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QSizeF>
#include <QString>

class MathRenderer {
public:
    struct Result {
        QImage image;
        QByteArray png;
        QSizeF logicalSize;
        qreal baseline = 0.0;
        qreal descent = 0.0;
        QString error;

        [[nodiscard]] bool isValid() const { return error.isEmpty() && !image.isNull(); }
    };

    static void ensureFontsLoaded();
    [[nodiscard]] static bool validate(const QString &tex, QString *error = nullptr);
    [[nodiscard]] static Result render(const QString &tex, bool displayMode, qreal fontSizePx,
                                       const QColor &foreground, qreal dpr = 2.0, bool encodePng = true);
    [[nodiscard]] static QString stripDelimiters(const QString &raw, bool *displayOut = nullptr);
};
