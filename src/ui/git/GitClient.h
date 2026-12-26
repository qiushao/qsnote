#pragma once

#include <QByteArray>
#include <QList>
#include <QStringList>
#include <functional>

class QObject;

struct GitStatusEntry {
    QString path;
    QString originalPath;
    QChar indexStatus = u' ';
    QChar workTreeStatus = u' ';

    [[nodiscard]] bool isUntracked() const { return indexStatus == u'?' && workTreeStatus == u'?'; }
    [[nodiscard]] QString statusBadge() const;
};

struct GitCommitInfo {
    QString hash;
    QString shortHash;
    QString author;
    QString date;
    QString subject;
    QString body;
};

struct GitCommitFile {
    QString status;
    QString path;
    QString originalPath;
};

struct GitHistoryEntry {
    GitCommitInfo commit;
    QByteArray unifiedDiff;
    QList<GitCommitFile> files;
};

struct GitBlameLine {
    int lineNumber = 0;
    QString hash;
    QString shortHash;
    QString author;
    QString date;
    QString dateTime;
    QString summary;
    bool uncommitted = false;
};

struct GitDiffRow {
    enum class Kind { Context, Added, Deleted, Modified, HunkHeader };
    Kind kind = Kind::Context;
    int leftLine = 0;
    int rightLine = 0;
    QString leftText;
    QString rightText;
};

struct GitDiffDocument {
    QList<GitDiffRow> rows;
    QString filePath;
    int addedLines = 0;
    int deletedLines = 0;
    bool binary = false;
    QString leftTitle;
    QString rightTitle;
    QString notice;
};

namespace GitClient {
using Result = std::function<void(const QByteArray &, const QString &)>;
using DiffResult = std::function<void(const GitDiffDocument &, const QString &)>;
void run(QObject *context, const QString &root, QStringList arguments, const Result &callback, const QByteArray &input = {});
QList<GitStatusEntry> parseStatusPorcelainZ(const QByteArray &output);
QList<GitHistoryEntry> parseLogOutput(const QByteArray &output, bool selection);
QList<GitBlameLine> parseBlamePorcelain(const QByteArray &output);
GitDiffDocument parseUnifiedDiff(const QByteArray &output, const QString &leftTitle, const QString &rightTitle, const QString &filePath);
void fetchFileDiffAgainstHead(QObject *context, const QString &root, const GitStatusEntry &entry, const DiffResult &callback);
void fetchEditorDiff(QObject *context, const QString &root, const QString &path, const QString &text, const DiffResult &callback);
void commitPaths(QObject *context, const QString &root, const QStringList &paths, const QStringList &untracked,
                 const QString &message, const Result &callback);
} // namespace GitClient
