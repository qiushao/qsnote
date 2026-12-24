#pragma once

#include <QHash>
#include <QObject>
#include <QUrl>
#include <memory>

class QZipReader;
struct chmFile;

class BookArchive : public QObject {
    Q_OBJECT
public:
    struct Entry {
        QString title;
        QUrl url;
        int depth;
    };
    struct Resource {
        QByteArray bytes;
        QByteArray mime;
    };
    BookArchive();
    ~BookArchive() override;
    QString open(const QString &path);
    Resource resource(const QUrl &url) const;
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
