#include "core/BookArchive.h"
#include "core/EbookExporter.h"
#include <QImage>
#include <QtTest>
#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

class EpubTest : public QObject {
    Q_OBJECT

private slots:
    static void read() {
        for (const auto &path: {"中文路径/二.epub", "中文路径/三.epub"}) {
            BookArchive archive;
            QCOMPARE(archive.open(path), QString());
            const QUrl first("qsbook://archive/内容/首页.xhtml");
            const QUrl second("qsbook://archive/内容/第二章.xhtml");
            QCOMPARE(archive.home, first);
            QCOMPARE(archive.chapters, QList<QUrl>({first, second}));
            QCOMPARE(archive.contents.size(), 2);
            QCOMPARE(archive.contents[0].title, QString("开始"));
            QCOMPARE(archive.contents[0].depth, 0);
            QCOMPARE(archive.contents[0].url, first);
            QCOMPARE(archive.contents[1].title, QString("下节"));
            QCOMPARE(archive.contents[1].depth, 1);
            QCOMPARE(archive.contents[1].url, QUrl("qsbook://archive/内容/第二章.xhtml#part"));
            const auto chapter = archive.resource(archive.contents[1].url);
            QCOMPARE(chapter.mime, QByteArray("text/html"));
            QVERIFY(chapter.bytes.contains("第二章"));
            const auto image = archive.resource(first.resolved(QUrl("图.png")));
            QCOMPARE(image.mime, QByteArray("image/png"));
            QCOMPARE(QImage::fromData(image.bytes).size(), QSize(2, 3));
            for (const auto &url: {"qsbook://archive/超限", "qsbook://archive/缺失", "qsbook://archive/内容/../内容/图.png",
                                   "qsbook://other/内容/图.png", "file:///内容/图.png"}) {
                QVERIFY(archive.resource(QUrl(url)).bytes.isEmpty());
            }
        }
    }

    static void invalid() {
        QCOMPARE(BookArchive().open("损坏.epub"), QString("电子书已损坏或缺少可阅读的章节。"));
        QCOMPARE(BookArchive().open("加密.epub"), QString("此 EPUB 受 DRM 保护，无法打开。"));
        QCOMPARE(BookArchive().open("超限.epub"), QString("无法读取电子书首页。"));
    }

    static void damagedEntries() {
        BookArchive archive;
        QCOMPARE(archive.open("条目损坏.epub"), QString());
        QVERIFY(archive.resource(archive.home.resolved(QUrl("图.png"))).bytes.isEmpty());
        QVERIFY(archive.resource(archive.chapters.last()).bytes.isEmpty());
        QVERIFY(!archive.resource(archive.home).bytes.isEmpty());
    }

    static void reopen() {
        BookArchive archive;
        QCOMPARE(archive.open("中文路径/二.epub"), QString());
        const auto first = archive.home;
        QVERIFY(!archive.open("加密.epub").isEmpty());
        QVERIFY(archive.resource(first).bytes.isEmpty());
        QVERIFY(archive.chapters.isEmpty());
        QVERIFY(archive.contents.isEmpty());
        QVERIFY(archive.home.isEmpty());
        QCOMPARE(archive.open("中文路径/三.epub"), QString());
        QCOMPARE(archive.chapters.size(), 2);
    }

    static void chm() {
        if (EbookExporter::chmCompiler().isEmpty()) QSKIP("CHM compiler unavailable");
        Notebook book;
        book.name = "帮助";
        book.path = QDir::currentPath();
        book.type = "ebook";
        Note note;
        note.id = "chapter";
        note.title = "章节";
        note.content = "帮助正文";
        book.notes = {note};
        QString error;
        const auto path = EbookExporter::exportBook(book, {}, EbookExporter::Format::Chm, book.path, &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        BookArchive archive;
        QCOMPARE(archive.open(path), QString());
        QVERIFY(archive.resource(archive.home).bytes.contains("帮助正文"));
        QVERIFY(archive.resource(QUrl("qsbook://archive/%23SYSTEM")).bytes.isEmpty());
    }

#ifdef Q_OS_UNIX
    static void writeFailure() {
        QTemporaryDir destination;
        QVERIFY(destination.isValid());
        Notebook book;
        book.path = destination.path();
        book.name = "失败";
        book.type = "ebook";
        Note note;
        note.id = "one";
        note.title = "章节";
        note.content = "正文";
        book.notes = {note};
        QString error;
        // Allow the first local header, then fail writes in the staging file.
        rlimit original{};
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &original), 0);
        auto limit = original;
        limit.rlim_cur = 64;
        const auto previous = std::signal(SIGXFSZ, SIG_IGN);
        QCOMPARE(setrlimit(RLIMIT_FSIZE, &limit), 0);
        const auto path = EbookExporter::exportBook(book, {}, EbookExporter::Format::Epub, book.path, &error);
        const auto restored = setrlimit(RLIMIT_FSIZE, &original);
        std::signal(SIGXFSZ, previous);
        QCOMPARE(restored, 0);
        QVERIFY(path.isEmpty());
        QCOMPARE(error, QString("无法写入 EPUB 文件。"));
        QVERIFY(QDir(book.path).isEmpty());
    }
#endif

    static void roundTrip() {
        Notebook book;
        book.name = "导出";
        book.type = "ebook";
        book.path = QDir::currentPath();
        Note first;
        first.id = "one";
        first.title = "第一章";
        first.content = "正文\n\n![插图](图.png)";
        Note second;
        second.id = "two";
        second.parentId = first.id;
        second.title = "第二章";
        second.content = "尾声";
        book.notes = {first, second};
        QString error;
        const auto path = EbookExporter::exportBook(book, {}, EbookExporter::Format::Epub, book.path, &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        BookArchive archive;
        QCOMPARE(archive.open(path), QString());
        QCOMPARE(archive.home, QUrl("qsbook://archive/book.xhtml"));
        QCOMPARE(archive.contents.size(), 2);
        QCOMPARE(archive.contents[1].depth, 1);
        QCOMPARE(archive.contents[1].url.fragment(), QString("chapter-2"));
        QVERIFY(archive.resource(archive.home).bytes.contains("尾声"));
        const auto image = archive.resource(archive.home.resolved(QUrl("image-1.png")));
        QCOMPARE(QImage::fromData(image.bytes).size(), QSize(2, 3));
    }
};

QTEST_MAIN(EpubTest)
#include "epub.moc"
