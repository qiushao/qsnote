#pragma once

#include <QHash>
#include <QUrl>
#include <QWebEngineUrlSchemeHandler>
#include <memory>

class QZipReader;
struct chmFile;

class BookArchive : public QWebEngineUrlSchemeHandler {
    Q_OBJECT
public:
    struct Entry {
        QString title;
        QUrl url;
        int depth;
    };
    BookArchive();
    ~BookArchive() override;
    static void registerScheme();
    QString open(const QString &path);
    void requestStarted(QWebEngineUrlRequestJob *job) override;
    QList<QUrl> chapters;
    QList<Entry> contents;
    QUrl home;

private:
    bool readEpub(const QString &path, QString &error);
    bool readChm(const QString &path);
    QByteArray data(const QUrl &url) const;
    std::unique_ptr<QZipReader> zip_;
    QHash<QString, qint64> sizes_;
    chmFile *chm_ = nullptr;
    QHash<QString, QByteArray> chmNames_;
};
