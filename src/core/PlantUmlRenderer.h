#ifndef QSNOTE_PLANTUMLRENDERER_H
#define QSNOTE_PLANTUMLRENDERER_H

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QProcess>
#include <QSize>
#include <QSizeF>
#include <QTimer>

class PlantUmlRenderer : public QObject {
    Q_OBJECT
public:
    struct Rasterized {
        QByteArray png;
        QImage image;
        QSize logicalSize;
        QSizeF displaySize;
    };

    explicit PlantUmlRenderer(QObject *parent = nullptr);
    void render(const QString &source);
    [[nodiscard]] bool isRunning() const { return process_.state() != QProcess::NotRunning; }
    void cancel() { cancelled_ = true; process_.kill(); }
    [[nodiscard]] static QByteArray cachedSvg(const QString &source);
    [[nodiscard]] static Rasterized rasterizeSvg(const QByteArray &svg, qreal scale = 2.0, qreal zoom = 1.0, bool encodePng = true);
signals:
    void finished(const QByteArray &svg, const QString &error);
private:
    void startProcess(const QString &source);

    QProcess process_;
    QTimer timeout_;
    QString cacheKey_;
    bool cancelled_ = false;
};

#endif
