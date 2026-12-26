#pragma once

#include "AtomicFile.h"
#include "TextEncoding.h"
#include <QList>
#include <QString>
#include <QTemporaryFile>

// Positions are UTF-16 offsets in LF-normalized text, as in QTextCursor.
// The snapshot is append-only. Undo retains spans, including for large deletions.
class LargeTextBuffer {
public:
    LargeTextBuffer();
    bool load(const QString &path, TextEncoding::Format &format, QString *error, const QByteArray &encoding = {});
    bool save(const QString &path, const TextEncoding::Format &format, QString *error);
    bool encode(QIODevice *output, const TextEncoding::Format &format, QString *error, QByteArray *hash = nullptr) const;
    bool appendInitial(QStringView text);
    [[nodiscard]] qsizetype size() const { return size_; }
    [[nodiscard]] qsizetype lineCount() const { return breaks_ + 1; }
    [[nodiscard]] QString text(qsizetype position, qsizetype length) const;
    [[nodiscard]] qsizetype lineAt(qsizetype position) const;
    [[nodiscard]] qsizetype lineStart(qsizetype line) const;
    [[nodiscard]] QString errorString() const { return file_.errorString(); }

    AtomicFile::Revision &revision() { return revision_; }
    bool replace(qsizetype position, qsizetype length, QStringView insertion);
    [[nodiscard]] bool canUndo() const { return !undo_.isEmpty(); }
    [[nodiscard]] bool canRedo() const { return !redo_.isEmpty(); }
    // Return the new caret position, or -1 if the edit could not be applied.
    qsizetype undo();
    qsizetype redo();

private:
    struct Span {
        qint64 offset;
        qsizetype length;
        qsizetype breaks;
    };
    struct Edit {
        qsizetype position;
        QList<Span> removed;
        QList<Span> added;
        qsizetype line = 0;
        QList<TextEncoding::LineEnding> removedEndings;
        QList<TextEncoding::LineEnding> addedEndings;
    };
    bool store(QStringView text, QList<Span> &spans);
    qsizetype split(qsizetype position);
    void merge(qsizetype index);
    bool splice(qsizetype position, qsizetype length, const QList<Span> &insertion, QList<Span> *removed);
    qsizetype replay(QList<Edit> &from, QList<Edit> &to, bool undo);
    AtomicFile::Revision revision_;
    bool mixed_ = false;
    QList<TextEncoding::LineEnding> endings_;
    TextEncoding::LineEnding defaultEnding_ = TextEncoding::LineEnding::LF;
    mutable QTemporaryFile file_;
    QList<Span> spans_;
    qsizetype size_ = 0;
    qsizetype breaks_ = 0;
    QList<Edit> undo_;
    QList<Edit> redo_;
};
