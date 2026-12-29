#include "core/SitePublisher.h"
#include <QtTest>

class SitePublisherTest : public QObject {
    Q_OBJECT

private slots:
    static void incrementalPush() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv("XDG_CACHE_HOME", dir.path().toUtf8());
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
        qputenv("GIT_CONFIG_GLOBAL", dir.filePath("gitconfig").toUtf8());
        qputenv("GIT_ALLOW_PROTOCOL", "file");
        const auto remote = dir.filePath("remote.git");
        QCOMPARE(QProcess::execute("git", {"init", "--quiet", "--bare", remote}), 0);
        QCOMPARE(QProcess::execute("git", {"--git-dir=" + remote, "config", "uploadpack.allowFilter", "true"}), 0);
        const auto readRemote = [&](const QStringList &args) {
            QProcess process;
            process.start("git", QStringList{"--git-dir=" + remote} + args);
            if (!process.waitForFinished() || process.exitCode() != 0) return QByteArray();
            return process.readAllStandardOutput().trimmed();
        };
        Notebook book;
        book.config = {{"publishMethod", "github"}, {"githubRepository", remote}};
        QString error;
        QByteArray trace;
        const auto publish = [&](const QString &site, const QByteArray &content) {
            book.path = dir.filePath(site);
            QFile index(book.path + "/public/index.html");
            if (!QDir().mkpath(book.path + "/public") || !index.open(QIODevice::WriteOnly) || index.write(content) != content.size()) return false;
            index.close();
            QFile log(dir.filePath("git.log"));
            if (!log.open(QIODevice::WriteOnly)) return false;
            log.close();
            qputenv("GIT_TRACE", log.fileName().toUtf8());
            error.clear();
            const bool ok = SitePublisher::publish(book, &error);
            qunsetenv("GIT_TRACE");
            if (!log.open(QIODevice::ReadOnly)) return false;
            trace = log.readAll();
            return ok;
        };

        QVERIFY2(publish("first", "one"), qPrintable(error));
        QCOMPARE(readRemote({"show", "gh-pages:index.html"}), QByteArray("one"));
        // An older QSNote cached this commit before pushing it. Verify the tip once, without fetching.
        const auto cacheKey = QCryptographicHash::hash((book.path + "/public\n" + remote + "\ngh-pages").toUtf8(), QCryptographicHash::Sha256).toHex();
        const auto repo = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/site-publish/" + QString::fromLatin1(cacheKey) + "/repo.git";
        QCOMPARE(QProcess::execute("git", {"--git-dir=" + repo, "update-ref", "refs/heads/published", "refs/qsnote/confirmed"}), 0);
        QCOMPARE(QProcess::execute("git", {"--git-dir=" + repo, "update-ref", "-d", "refs/qsnote/confirmed"}), 0);
        QVERIFY2(publish("first", "one"), qPrintable(error));
        QCOMPARE(trace.count("git ls-remote "), 1);
        QVERIFY(!trace.contains("git fetch "));
        QVERIFY(!trace.contains("git push "));

        QVERIFY2(publish("first", "two"), qPrintable(error));
        QVERIFY(!trace.contains("git ls-remote "));
        QVERIFY(!trace.contains("git fetch "));
        QCOMPARE(trace.count("git push "), 1);
        QCOMPARE(readRemote({"show", "gh-pages^:index.html"}), QByteArray("one"));

        QVERIFY(QDir().rename(remote, remote + ".offline"));
        QVERIFY2(publish("first", "two"), qPrintable(error));
        QVERIFY(!trace.contains("git push "));
        QVERIFY(!publish("first", "three"));
        QVERIFY(!trace.contains("git fetch "));
        QVERIFY(QDir().rename(remote + ".offline", remote));
        QVERIFY2(publish("first", "three"), qPrintable(error));
        QCOMPARE(readRemote({"show", "gh-pages:index.html"}), QByteArray("three"));

        // Another publisher advances the same branch. Retry on top of its commit.
        QVERIFY2(publish("second", "other"), qPrintable(error));
        QCOMPARE(trace.count("git fetch "), 1);
        QVERIFY(trace.contains("--filter=blob:none"));
        const auto other = readRemote({"rev-parse", "gh-pages"});
        QVERIFY(!other.isEmpty());
        QVERIFY2(publish("first", "four"), qPrintable(error));
        QCOMPARE(trace.count("git push "), 2);
        QCOMPARE(trace.count("git fetch "), 1);
        QCOMPARE(readRemote({"rev-parse", "gh-pages^"}), other);
        QCOMPARE(readRemote({"show", "gh-pages:index.html"}), QByteArray("four"));
        QCOMPARE(readRemote({"rev-list", "--count", "gh-pages"}), QByteArray("5"));

        // The remote already has our output. Fetch once and skip the second push.
        QVERIFY2(publish("first", "five"), qPrintable(error));
        QCOMPARE(trace.count("git push "), 1);
        QVERIFY(!trace.contains("git fetch "));
        QVERIFY2(publish("second", "five"), qPrintable(error));
        QCOMPARE(trace.count("git push "), 1);
        QCOMPARE(trace.count("git fetch "), 1);
        QVERIFY2(publish("second", "five"), qPrintable(error));
        QVERIFY(!trace.contains("git ls-remote "));
        QVERIFY(!trace.contains("git fetch "));
        QVERIFY(!trace.contains("git push "));

        // A server policy rejection must not cause a fetch or mark the commit as published.
        QCOMPARE(QProcess::execute("git", {"--git-dir=" + remote, "config", "receive.hideRefs", "refs/heads/gh-pages"}), 0);
        QVERIFY(!publish("second", "six"));
        QVERIFY(!error.isEmpty());
        QCOMPARE(trace.count("git push "), 1);
        QVERIFY(!trace.contains("git fetch "));
        QCOMPARE(QProcess::execute("git", {"--git-dir=" + remote, "config", "--unset", "receive.hideRefs"}), 0);
        QVERIFY2(publish("second", "six"), qPrintable(error));
        QCOMPARE(readRemote({"show", "gh-pages:index.html"}), QByteArray("six"));
    }
};

QTEST_GUILESS_MAIN(SitePublisherTest)
#include "sitepublisher.moc"
