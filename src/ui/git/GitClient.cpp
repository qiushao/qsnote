#include "GitClient.h"
#include "core/TextEncoding.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <algorithm>

namespace {
constexpr qsizetype maxDiffBytes = 4 * 1024 * 1024;
constexpr qsizetype maxDiffLines = 50000;

QString diffTooLarge() {
    return QCoreApplication::translate("GitClient", "差异过大，无法预览。");
}

QStringList splitLines(const QString &text) {
    if (text.isEmpty()) {
        return {};
    }
    QString normalized = text;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    QStringList lines = normalized.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && normalized.endsWith(QLatin1Char('\n'))) {
        lines.removeLast();
    }
    return lines;
}

void flushDiffBlock(QStringList &removed,
                    QStringList &added,
                    int &leftLine,
                    int &rightLine,
                    GitDiffDocument &doc) {
    const qsizetype paired = qMin(removed.size(), added.size());
    for (qsizetype i = 0; i < paired; ++i) {
        doc.rows.append({GitDiffRow::Kind::Modified, leftLine++, rightLine++, removed.at(i), added.at(i)});
        ++doc.deletedLines;
        ++doc.addedLines;
    }
    for (qsizetype i = paired; i < removed.size(); ++i) {
        doc.rows.append({GitDiffRow::Kind::Deleted, leftLine++, 0, removed.at(i), {}});
        ++doc.deletedLines;
    }
    for (qsizetype i = paired; i < added.size(); ++i) {
        doc.rows.append({GitDiffRow::Kind::Added, 0, rightLine++, {}, added.at(i)});
        ++doc.addedLines;
    }
    removed.clear();
    added.clear();
}

QList<GitCommitFile> parseCommitFilesZ(const QByteArray &output) {
    QList<GitCommitFile> files;
    const QList<QByteArray> tokens = output.split('\0');
    qsizetype i = 0;
    while (i < tokens.size()) {
        const QByteArray &statusToken = tokens.at(i);
        if (statusToken.isEmpty()) {
            ++i;
            continue;
        }
        const QString status = QString::fromUtf8(statusToken).trimmed();
        if (i + 1 >= tokens.size()) {
            break;
        }
        GitCommitFile file;
        file.status = status.left(1);
        if ((file.status == QStringLiteral("R") || file.status == QStringLiteral("C")) &&
            i + 2 < tokens.size()) {
            file.originalPath = QString::fromUtf8(tokens.at(i + 1));
            file.path = QString::fromUtf8(tokens.at(i + 2));
            i += 3;
        } else {
            file.path = QString::fromUtf8(tokens.at(i + 1));
            i += 2;
        }
        if (!file.path.isEmpty()) {
            files.append(std::move(file));
        }
    }
    return files;
}

} // namespace

QString GitStatusEntry::statusBadge() const {
    if (isUntracked()) {
        return QStringLiteral("?");
    }
    if (indexStatus == u'U' || workTreeStatus == u'U') {
        return QStringLiteral("U");
    }
    if (indexStatus == u'R' || workTreeStatus == u'R') {
        return QStringLiteral("R");
    }
    if (indexStatus == u'A') {
        return QStringLiteral("A");
    }
    if (indexStatus == u'D' || workTreeStatus == u'D') {
        return QStringLiteral("D");
    }
    if (indexStatus == u'M' || workTreeStatus == u'M') {
        return QStringLiteral("M");
    }
    const QString combined = QString(indexStatus) + workTreeStatus;
    return combined.trimmed();
}

namespace GitClient {

QList<GitStatusEntry> parseStatusPorcelainZ(const QByteArray &output) {
    QList<GitStatusEntry> entries;
    const QList<QByteArray> tokens = output.split('\0');
    for (qsizetype i = 0; i < tokens.size(); ++i) {
        const QByteArray &token = tokens.at(i);
        if (token.size() < 4 || token.at(2) != ' ') {
            continue;
        }
        GitStatusEntry entry;
        entry.indexStatus = QLatin1Char(token.at(0));
        entry.workTreeStatus = QLatin1Char(token.at(1));
        entry.path = QString::fromUtf8(token.mid(3));
        if ((entry.indexStatus == u'R' || entry.indexStatus == u'C' ||
             entry.workTreeStatus == u'R' || entry.workTreeStatus == u'C') &&
            i + 1 < tokens.size()) {
            entry.originalPath = QString::fromUtf8(tokens.at(++i));
        }
        entries.append(std::move(entry));
    }
    return entries;
}

QList<GitHistoryEntry> parseLogOutput(const QByteArray &output, bool selection) {
    QList<GitHistoryEntry> entries;
    // With -z, names end in NUL, but a -L patch ends in a newline.
    const auto separator = selection ? QByteArrayLiteral("\n\0") : QByteArrayLiteral("\0\0");
    qsizetype start = 0;
    while (start < output.size()) {
        const auto end = output.indexOf(separator, start);
        const auto record = output.mid(start, end < 0 ? -1 : end - start);
        start = end < 0 ? output.size() : end + 2;
        const auto headerEnd = record.indexOf('\0');
        const auto fields = (headerEnd < 0 ? record : record.left(headerEnd)).split('\x1f');
        if (fields.size() < 5) {
            continue;
        }
        GitHistoryEntry entry;
        auto &commit = entry.commit;
        commit.hash = QString::fromUtf8(fields.at(0)).trimmed();
        commit.shortHash = QString::fromUtf8(fields.at(1)).trimmed();
        commit.author = QString::fromUtf8(fields.at(2)).trimmed();
        commit.date = QString::fromUtf8(fields.at(3)).left(16);
        commit.subject = QString::fromUtf8(fields.at(4)).trimmed();
        if (fields.size() >= 6) {
            commit.body = QString::fromUtf8(fields.at(5)).trimmed();
        }
        if (!commit.hash.isEmpty()) {
            if (headerEnd >= 0) {
                if (selection) entry.unifiedDiff = record.mid(headerEnd + 1);
                else entry.files = parseCommitFilesZ(record.mid(headerEnd + 1));
            }
            entries.append(std::move(entry));
        }
    }
    return entries;
}

QList<GitBlameLine> parseBlamePorcelain(const QByteArray &output) {
    QList<GitBlameLine> result;
    struct CommitMeta {
        QString author;
        QString date;
        QString dateTime;
        QString summary;
    };
    QHash<QString, CommitMeta> cache;
    const QStringList lines = splitLines(QString::fromUtf8(output));
    static const QRegularExpression headerRe(QStringLiteral(R"(^([0-9a-f]{40,64})\s+\d+\s+(\d+)(?:\s+\d+)?$)"));

    QString currentHash;
    int currentLine = 0;
    CommitMeta currentMeta;
    bool inBlock = false;
    for (const QString &line : lines) {
        if (!inBlock) {
            const auto match = headerRe.match(line);
            if (!match.hasMatch()) {
                continue;
            }
            currentHash = match.captured(1);
            currentLine = match.captured(2).toInt();
            currentMeta = cache.value(currentHash);
            inBlock = true;
            continue;
        }
        if (line.startsWith(QLatin1Char('\t'))) {
            cache.insert(currentHash, currentMeta);
            GitBlameLine blame;
            blame.lineNumber = currentLine;
            blame.hash = currentHash;
            blame.shortHash = currentHash.left(7);
            blame.uncommitted = std::all_of(currentHash.cbegin(), currentHash.cend(),
                                            [](QChar ch) { return ch == u'0'; });
            blame.author = blame.uncommitted ? QCoreApplication::translate("GitClient", "尚未提交") : currentMeta.author;
            blame.date = currentMeta.date;
            blame.dateTime = currentMeta.dateTime;
            blame.summary = currentMeta.summary;
            result.append(std::move(blame));
            inBlock = false;
            continue;
        }
        if (line.startsWith(QStringLiteral("author "))) {
            currentMeta.author = line.mid(7).trimmed();
        } else if (line.startsWith(QStringLiteral("author-time "))) {
            bool ok = false;
            const qint64 secs = line.mid(12).trimmed().toLongLong(&ok);
            if (ok) {
                const QDateTime dt = QDateTime::fromSecsSinceEpoch(secs);
                currentMeta.date = dt.toString(QStringLiteral("yyyy-MM-dd"));
                currentMeta.dateTime = dt.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
            }
        } else if (line.startsWith(QStringLiteral("summary "))) {
            currentMeta.summary = line.mid(8).trimmed();
        }
    }
    return result;
}

GitDiffDocument parseUnifiedDiff(const QByteArray &output,
                                 const QString &leftTitle,
                                 const QString &rightTitle,
                                 const QString &filePath) {
    GitDiffDocument doc;
    doc.leftTitle = leftTitle;
    doc.rightTitle = rightTitle;
    doc.filePath = filePath;
    if (output.size() > maxDiffBytes || output.count('\n') > maxDiffLines) {
        doc.notice = diffTooLarge();
        return doc;
    }
    const QString text = QString::fromUtf8(output);
    const QStringList lines = splitLines(text);
    static const QRegularExpression hunkRe(QStringLiteral(R"(^@@\s+-(\d+)(?:,(\d+))?\s+\+(\d+)(?:,(\d+))?\s+@@(.*)$)"));

    bool inHunk = false;
    int leftLine = 0;
    int rightLine = 0;
    QStringList removed;
    QStringList added;

    for (const QString &line : lines) {
        if (line.startsWith(QStringLiteral("Binary files ")) || line == QStringLiteral("GIT binary patch")) {
            doc.binary = true;
            doc.notice = QCoreApplication::translate("GitClient", "二进制文件存在差异。");
            return doc;
        }
        if (line.startsWith(QStringLiteral("@@ "))) {
            flushDiffBlock(removed, added, leftLine, rightLine, doc);
            const auto match = hunkRe.match(line);
            if (match.hasMatch()) {
                const int nextLeft = match.captured(1).toInt();
                const int nextRight = match.captured(3).toInt();
                if (inHunk && (nextLeft > leftLine || nextRight > rightLine)) {
                    doc.rows.append({GitDiffRow::Kind::HunkHeader, 0, 0, line, line});
                }
                leftLine = nextLeft;
                rightLine = nextRight;
                inHunk = true;
            }
            continue;
        }
        if (!inHunk) {
            continue;
        }
        if (line.startsWith(QStringLiteral("diff --git "))) {
            flushDiffBlock(removed, added, leftLine, rightLine, doc);
            inHunk = false;
            continue;
        }
        if (line.startsWith(QStringLiteral("\\ No newline at end of file"))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('-'))) {
            removed.append(line.mid(1));
        } else if (line.startsWith(QLatin1Char('+'))) {
            added.append(line.mid(1));
        } else if (line.startsWith(QLatin1Char(' '))) {
            flushDiffBlock(removed, added, leftLine, rightLine, doc);
            const QString content = line.mid(1);
            doc.rows.append({GitDiffRow::Kind::Context, leftLine++, rightLine++, content, content});
        }
    }
    flushDiffBlock(removed, added, leftLine, rightLine, doc);
    if (doc.rows.isEmpty()) {
        doc.notice = QCoreApplication::translate("GitClient", "无差异。");
    }
    return doc;
}

void run(QObject *context, const QString &root, QStringList arguments, const Result &callback, const QByteArray &input) {
    auto *process = new QProcess(context);
    process->setWorkingDirectory(root);
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("LC_ALL", "C");
    environment.insert("GIT_TERMINAL_PROMPT", "0");
    process->setProcessEnvironment(environment);
    const bool diff = arguments.first() == "diff" || (arguments.first() == "show" && arguments.contains("--format="));
    const bool noIndex = diff && arguments.contains("--no-index");
    if (diff) {
        // Bound memory even for a new or deleted file with millions of lines.
        QObject::connect(process, &QProcess::readyReadStandardOutput, process, [process] {
            if (process->bytesAvailable() > maxDiffBytes) process->kill();
        });
    }
    QObject::connect(process, &QProcess::errorOccurred, context, [process, callback](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        process->deleteLater();
        callback({}, process->errorString());
    });
    QObject::connect(process, &QProcess::finished, context, [process, callback, diff, noIndex](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        if (diff && process->bytesAvailable() > maxDiffBytes) {
            callback({}, diffTooLarge());
        } else if (status == QProcess::NormalExit && (code == 0 || (noIndex && code == 1))) {
            callback(process->readAllStandardOutput(), {});
        } else {
            auto error = QString::fromUtf8(process->readAllStandardError()).trimmed();
            if (error.isEmpty()) error = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
            callback({}, error.isEmpty() ? QCoreApplication::translate("GitClient", "Git 命令执行失败（退出码 %1）。").arg(code) : error);
        }
    });
    arguments = QStringList{"--literal-pathspecs", "-c", "core.quotePath=false"} + arguments;
    process->start("git", arguments);
    if (!input.isEmpty()) process->write(input);
    process->closeWriteChannel();
}

void fetchFileDiffAgainstHead(QObject *context, const QString &root, const GitStatusEntry &entry, const DiffResult &callback) {
    const auto path = entry.path;
    const bool added = entry.isUntracked() || entry.indexStatus == u'A';
    QStringList args{"diff", "--no-ext-diff", "--no-color", "-U20"};
    if (added) args << "--no-index" << "--" << "/dev/null" << path;
    else {
        args << "HEAD" << "--" << path;
        if (!entry.originalPath.isEmpty()) args << entry.originalPath;
    }
    run(context, root, args, [path, added, callback](const QByteArray &data, const QString &error) {
        const auto left = added ? QCoreApplication::translate("GitClient", "（新文件）") : "HEAD: " + path;
        callback(parseUnifiedDiff(data, left, QCoreApplication::translate("GitClient", "工作区：%1").arg(path), path), error);
    });
}

void fetchEditorDiff(QObject *context, const QString &root, const QString &path, const QString &text, const DiffResult &callback) {
    run(context, root, {"show", "HEAD:" + path}, [context, root, path, text, callback](const QByteArray &data, const QString &error) {
        const bool added = error.contains("not in 'HEAD'") || error.contains("does not exist in 'HEAD'") ||
                           error.contains("invalid object name 'HEAD'");
        if (!error.isEmpty() && !added) {
            callback({}, error);
            return;
        }
        TextEncoding::Format format;
        QString original;
        if (!TextEncoding::decode(data, original, format)) original = QString::fromUtf8(data);
        const auto left = added ? QCoreApplication::translate("GitClient", "（新文件）") : "HEAD: " + path;
        const auto right = QCoreApplication::translate("GitClient", "编辑器（未保存）：%1").arg(path);
        // Let Git compare the normalized HEAD snapshot with stdin. The editor buffer stays off disk.
        auto *snapshot = new QTemporaryFile(context);
        const auto bytes = original.toUtf8();
        if (!snapshot->open() || snapshot->write(bytes) != bytes.size() || !snapshot->flush()) {
            callback({}, snapshot->errorString());
            return;
        }
        snapshot->close();
        run(context, root, {"diff", "--no-index", "--no-color", "--no-ext-diff", "-U20", "--", snapshot->fileName(), "-"},
            [snapshot, left, right, path, callback](const QByteArray &patch, const QString &diffError) {
                snapshot->deleteLater();
                callback(parseUnifiedDiff(patch, left, right, path), diffError);
            }, text.toUtf8());
    });
}

void commitPaths(QObject *context, const QString &root, const QStringList &paths, const QStringList &untracked,
                 const QString &message, const Result &callback) {
    // --only leaves unrelated staged changes intact. Only new files need an index entry first.
    const auto commit = [context, root, paths, message, callback] {
        run(context, root, {"commit", "--only", "-m", message, "--pathspec-from-file=-", "--pathspec-file-nul"},
            callback, paths.join(QChar::Null).toUtf8());
    };
    if (untracked.isEmpty()) {
        commit();
        return;
    }
    run(context, root, {"add", "--intent-to-add", "--pathspec-from-file=-", "--pathspec-file-nul"},
        [commit, callback](const QByteArray &, const QString &error) {
            if (error.isEmpty()) commit();
            else callback({}, error);
        }, untracked.join(QChar::Null).toUtf8());
}

} // namespace GitClient
