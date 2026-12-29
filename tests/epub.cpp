#include "core/BookArchive.h"
#include "core/EbookExporter.h"
#include "core/StaticSite.h"
#include "ui/LiteHtmlWidget.h"
#include "ui/Theme.h"
#include <QImage>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QtTest>
#include <algorithm>
#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

class EpubTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(settingsDir_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir_.path());
        QSettings settings;
        settings.setValue("reader/fontFamily", "Liberation Sans");
        settings.setValue("reader/fontSize", 20);
        settings.setValue("reader/lineHeight", 1.9);
        settings.setValue("reader/contentWidth", 580);
        settings.setValue("Appearance/mode", "dark");
    }

    static void previewStyle_data() { // NOLINT(readability-identifier-naming) QtTest data provider
        QTest::addColumn<int>("format");
        QTest::newRow("pdf") << int(EbookExporter::Format::Pdf);
        QTest::newRow("epub") << int(EbookExporter::Format::Epub);
        QTest::newRow("html") << int(EbookExporter::Format::Html);
        QTest::newRow("chm") << int(EbookExporter::Format::Chm);
    }

    static void previewStyle() {
        QFETCH(int, format);
        const auto type = EbookExporter::Format(format);
        if (type == EbookExporter::Format::Chm && EbookExporter::chmCompiler().isEmpty()) QSKIP("CHM compiler unavailable");
        Notebook book;
        book.name = "Preview";
        book.type = "ebook";
        book.path = QDir::currentPath();
        Note note;
        note.id = "preview";
        note.title = "Preview";
        note.content = "# Heading\n\nBody with `code` and $x^2$ [link](#end)\n\n> Quote\n\n"
                       "> [!TIP]\n> Hint\n\n- [x] Done\n\n"
                       "| Header | Value |\n| --- | --- |\n| A | B |\n\n"
                       "```cpp\nint x = 42;\n```\n\n";
        for (int i = 0; i < 80; ++i) note.content += QString("Paragraph %1  \n").arg(i);
        note.content += "\n## End\n\nFinal text";
        book.notes = {note};
        QString error;
        const auto path = EbookExporter::exportBook(book, note.id, type, book.path, &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        if (type == EbookExporter::Format::Pdf) {
            QPdfDocument pdf;
            QCOMPARE(pdf.load(path), QPdfDocument::Error::None);
            QVERIFY(pdf.pageCount() >= 4);
            QVERIFY(pdf.getAllText(1).text().contains("Body"));
            QVERIFY(pdf.getAllText(pdf.pageCount() - 1).text().contains("Final text"));
            QString text;
            for (int i = 1; i < pdf.pageCount(); ++i) text += pdf.getAllText(i).text();
            QCOMPARE(text.count("Paragraph"), 80);
            QVERIFY(!text.contains("Copy"));
            const auto page = pdf.render(1, QSize(794, 1123)).convertToFormat(QImage::Format_RGB32);
            for (const auto *color : {"#1d242e", "#183226", "#3b82f6", "#222933", "#21262d"}) {
                bool found = false;
                for (int y = 0; !found && y < page.height(); ++y) {
                    const auto *row = reinterpret_cast<const QRgb *>(page.constScanLine(y));
                    found = std::find(row, row + page.width(), QColor(color).rgb()) != row + page.width();
                }
                QVERIFY2(found, color);
            }
            return;
        }
        QByteArray html;
        if (type == EbookExporter::Format::Html) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            html = file.readAll();
        } else {
            BookArchive archive;
            QCOMPARE(archive.open(path), QString());
            html = archive.resource(archive.home).bytes;
            LiteHtmlWidget reader(&archive);
            reader.loadUrl(archive.home);
            QCOMPARE(reader.elementBackground("body"), Theme::color("window"));
            QCOMPARE(reader.elementBackground("blockquote"), QColor("#1d242e"));
            QCOMPARE(reader.elementBackground("pre"), QColor("#21262d"));
        }
        for (const auto *value : {"Liberation Sans", "20px/1.9", "max-width: 580px", "#1d242e", "#183226", "#21262d", "#c678dd"})
            QVERIFY2(html.contains(value), value);
        QVERIFY(!html.contains("<button"));
    }

    static void sitePreviewStyle() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Notebook book;
        book.name = "Preview";
        book.type = "site";
        book.path = directory.path();
        QString error;
        QVERIFY2(StaticSite::prepare(book, &error), qPrintable(error));
        QFile source(directory.filePath("source/check.md"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        source.write("Body $x^2$\n\n> [!TIP]\n> Hint\n\n```cpp\nint x = 42;\n```");
        source.close();
        for (const auto *theme : {"pure", "plume", "shiro", "next", "3-jekyll"}) {
            book.config["theme"] = theme;
            QVERIFY2(StaticSite::generate(book, &error), qPrintable(error));
            QFile page(directory.filePath("public/check/index.html"));
            QVERIFY(page.open(QIODevice::ReadOnly));
            const auto html = page.readAll();
            QVERIFY2(html.contains("css/qsnote-article.css"), theme);
            QVERIFY2(html.contains("math-inline") && html.contains("code-block") && html.contains("alert-tip"), theme);
            QFile sheet(directory.filePath("public/css/qsnote-article.css"));
            QVERIFY(sheet.open(QIODevice::ReadOnly));
            const auto css = sheet.readAll();
            for (const auto *value : {"Liberation Sans", "20px/1.9", "max-width: 580px", "#183226", "#c678dd", "invert(1)"})
                QVERIFY2(css.contains(value), value);
        }
    }

    static void incrementalSite() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Notebook book;
        book.type = "site";
        book.path = directory.path();
        QString error;
        QVERIFY2(StaticSite::prepare(book, &error), qPrintable(error));
        const auto write = [&](const QString &path, const QByteArray &data) {
            return AtomicFile::write(directory.filePath(path), data, &error);
        };
        const auto read = [&](const QString &path) {
            QFile file(directory.filePath("public/" + path));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        bool rendered = false;
        const auto generate = [&] {
            rendered = false;
            return StaticSite::generate(book, &error, [&](int step, int, const QString &) {
                if (step == 2) rendered = true;
            });
        };
        QVERIFY(write("source/_posts/a.md", "```cpp\nint a;\n```\n"));
        QVERIFY(write("source/_posts/b.md", "```mermaid\ngraph TD\nA --> B\n```\n"));
        QVERIFY2(generate(), qPrintable(error));
        const auto page = read("categories/default/b/index.html");
        QVERIFY(page.contains("diagram-1"));
        QVERIFY2(generate(), qPrintable(error));
        QVERIFY(!rendered);
        QVERIFY(write("public/index.html", "damaged"));
        QVERIFY(write("public/stale.html", "unexpected"));
        QVERIFY2(generate(), qPrintable(error));
        QVERIFY(rendered);
        QVERIFY(!QFileInfo::exists(directory.filePath("public/stale.html")));
        QCOMPARE(read("categories/default/b/index.html"), page);

        QVERIFY(write("source/_posts/a.md", "Updated text"));
        QVERIFY2(generate(), qPrintable(error));
        QVERIFY(read("categories/default/a/index.html").contains("Updated text"));
        book.config["theme"] = "3-jekyll";
        QVERIFY2(generate(), qPrintable(error));
        const auto first = read("categories/default/a/index.html");
        const auto second = read("categories/default/b/index.html");
        QVERIFY(first.contains("href=\"/categories/default/a/\" aria-current=\"page\""));
        QVERIFY(second.contains("href=\"/categories/default/b/\" aria-current=\"page\""));
        QVERIFY(!second.contains("href=\"/categories/default/a/\" aria-current=\"page\""));
        QVERIFY(QFile::remove(directory.filePath("source/_posts/a.md")));
        QVERIFY2(generate(), qPrintable(error));
        QVERIFY(!QFileInfo::exists(directory.filePath("public/categories/default/a/index.html")));
        QVERIFY(!read("categories/default/b/index.html").contains("/categories/default/a/"));
    }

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

private:
    QTemporaryDir settingsDir_;
};

QTEST_MAIN(EpubTest)
#include "epub.moc"
