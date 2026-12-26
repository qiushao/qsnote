#ifndef QSNOTE_GRAPHVIZRENDERER_H
#define QSNOTE_GRAPHVIZRENDERER_H

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QProcess>
#include <QSize>
#include <QSizeF>
#include <QTimer>

class GraphvizRenderer : public QObject {
    Q_OBJECT
public:
    struct Rasterized {
        QByteArray png;
        QImage image;
        QSize logicalSize;
        QSizeF displaySize;
    };

    explicit GraphvizRenderer(QObject *parent = nullptr);
    void render(const QString &source, const QString &language, bool allowDownload = false);
    [[nodiscard]] bool isRunning() const { return process_.state() != QProcess::NotRunning; }
    void cancel() { cancelled_ = true; process_.kill(); }

    [[nodiscard]] static bool isGraphvizLanguage(const QString &language);
    [[nodiscard]] static QString engineForLanguage(const QString &language);
    [[nodiscard]] static QByteArray cachedSvg(const QString &source, const QString &language);
    [[nodiscard]] static QByteArray normalizeSvg(const QByteArray &svg);
    [[nodiscard]] static Rasterized rasterizeSvg(const QByteArray &svg, qreal scale = 2.0, qreal zoom = 1.0, bool encodePng = true);

signals:
    void finished(const QByteArray &svg, const QString &error);

private:
    void startProcess(const QString &source, const QString &language);

    QProcess process_;
    QTimer timeout_;
    QString cacheKey_;
    bool cancelled_ = false;
};

#endif
