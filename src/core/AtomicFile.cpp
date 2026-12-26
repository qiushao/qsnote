#include "AtomicFile.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

bool AtomicFile::Revision::verify(const QString &path, QString *error) {
    conflict.clear();
    if (original.isEmpty()) return true;
    QFile file(path);
    QCryptographicHash digest(QCryptographicHash::Blake2b_256);
    if (!file.open(QIODevice::ReadOnly) || !digest.addData(&file) || file.error() != QFileDevice::NoError) {
        *error = path + ": " + file.errorString();
        return false;
    }
    if (digest.result() == original) return true;
    conflict = digest.result();
    *error = QCoreApplication::translate("NotebookStore", "文件已在外部修改，未覆盖原文件：%1。请使用“全部保存”处理冲突。").arg(path);
    return false;
}

bool AtomicFile::write(const QString &path, const QByteArray &data, QString *error, Revision *revision) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        *error = QCoreApplication::translate("NotebookStore", "无法创建目录：") + QFileInfo(path).absolutePath();
        return false;
    }
    QFile current(path);
    if (!revision && current.open(QIODevice::ReadOnly)) {
        const auto bytes = current.readAll();
        if (current.error() == QFileDevice::NoError && bytes == data) return true;
    }
    current.close();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) {
        *error = path + ": " + file.errorString();
        return false;
    }
    if (revision && !revision->verify(path, error)) return false;
    if (!file.commit()) {
        *error = path + ": " + file.errorString();
        return false;
    }
    if (revision) revision->original = QCryptographicHash::hash(data, QCryptographicHash::Blake2b_256);
    return true;
}
