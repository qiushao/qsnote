#pragma once

#include <QByteArray>
#include <QString>

namespace AtomicFile {
struct Revision {
    QByteArray original;
    QByteArray conflict;
    bool verify(const QString &path, QString *error);
};

// Creates parent directories and preserves timestamps when the bytes are unchanged.
bool write(const QString &path, const QByteArray &data, QString *error, Revision *revision = nullptr);
}// namespace AtomicFile
