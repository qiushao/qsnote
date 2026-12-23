#ifndef QSNOTE_PLANTUMLRENDERER_H
#define QSNOTE_PLANTUMLRENDERER_H

#include <QObject>
#include <QProcess>
#include <QTimer>

class PlantUmlRenderer : public QObject {
    Q_OBJECT
public:
    explicit PlantUmlRenderer(QObject *parent = nullptr);
    void render(const QString &source);
    [[nodiscard]] bool isRunning() const { return process_.state() != QProcess::NotRunning; }
    void cancel() { cancelled_ = true; process_.kill(); }
signals:
    void finished(const QByteArray &png, const QString &error);
private:
    void startProcess(const QString &source);

    QProcess process_;
    QTimer timeout_;
    bool cancelled_ = false;
};

#endif
