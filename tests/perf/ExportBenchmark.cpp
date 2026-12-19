#include "core/EbookExporter.h"
#include "core/ArticleRenderer.h"
#include "core/StaticSite.h"
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <private/qzipreader_p.h>
#include <sys/resource.h>

static QByteArray read(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) qFatal("Missing output %s", qPrintable(path));
    return file.readAll();
}

int benchmarkExport(const QString &format) {
    NotebookStore store;
    auto &book = store.notebooks.emplaceBack();
    const bool site = format == "site";
    book.type = site ? "site" : "ebook";
    book.id = "sample";
    book.name = "Sample";
    book.path = QDir::current().absoluteFilePath("book");
    book.config["autoNumberChapters"] = true;
    for (int i = 0; i < 100; ++i) {
        const auto id = QString::number(i);
        Note note{id, {}, "Article " + id, "# Head " + id + "\n\n**example**\n\n"};
        note.metadata = {{"slug", "post-" + id}, {"date", "2026-01-01"}, {"category", "Notes"}};
        note.path = "Article " + id + ".md";
        if (site) note.path.clear();
        if (!site && i == 1) note.parentId = "0";
        book.notes.append(note);
    }
    auto &first = book.notes[0];
    first.content += "[Next](Article%201.md#head-1)\n\n![icon](icon.png)\n\n- [x] task\n";
    book.notes[2].content += "$x^2$\n\n```mermaid\ngraph LR\nA-->B\n```\n";
    QString error;
    if (site && !store.save(&error)) qFatal("Cannot save site: %s", qPrintable(error));
    const auto imagePath = QFileInfo(QDir(book.path).filePath(first.path)).absolutePath() + "/icon.png";
    QDir().mkpath(QFileInfo(imagePath).absolutePath());
    QImage image(16, 16, QImage::Format_RGB32);
    image.fill(Qt::blue);
    if (!image.save(imagePath)) qFatal("Cannot write icon");
    QByteArray initial;
    for (const QString &phase : {"cold", "warm", "edit", "asset"}) {
        if (phase == "edit") {
            first.content += "\nchanged-article\n";
            first.contentDirty = true;
            if (site && !store.save(&error)) qFatal("Cannot update site");
        }
        if (phase == "asset") {
            image.fill(Qt::red);
            if (!image.save(imagePath)) qFatal("Cannot update image");
            if (site) book.config["theme"] = "next";
        }
        QElapsedTimer timer;
        timer.start();
        QString path;
        if (site) {
            if (!StaticSite::generate(book, &error)) qFatal("Site error: %s", qPrintable(error));
        } else {
            const auto target = format == "html" ? EbookExporter::Format::Html : EbookExporter::Format::Epub;
            path = EbookExporter::exportBook(book, {}, target, QDir::currentPath(), &error);
            if (path.isEmpty()) qFatal("Export error: %s", qPrintable(error));
        }
        const double ms = timer.nsecsElapsed() / 1e6;
        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        printf("%s-%s %.3f %ld\n", qPrintable(format), qPrintable(phase), ms, usage.ru_maxrss);
        QByteArray body;
        QByteArray icon;
        if (site) {
            QDirIterator files(book.path + "/public", {"index.html"}, QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const auto file = files.next();
                if (!file.endsWith("/post-0/index.html")) continue;
                body = read(file);
                icon = read(QFileInfo(file).absolutePath() + "/icon.png");
                break;
            }
            if (!body.contains(phase == "asset" ? "next-config" : "qsnote-pure-theme")) qFatal("Stale theme");
            if (!body.contains("post-1/#head-1") || !body.contains("icon.png")) qFatal("Broken site link");
        } else {
            if (format == "epub") {
                QZipReader zip(path);
                body = zip.fileData("book.xhtml");
                icon = zip.fileData("image-1.png");
                if (!zip.fileData("nav.xhtml").contains("1.1 Article 1")) qFatal("EPUB navigation mismatch");
            } else {
                body = read(path);
                const QByteArray prefix = "src=\"data:image/png;base64,";
                const auto start = body.indexOf(prefix) + prefix.size();
                icon = QByteArray::fromBase64(body.mid(start, body.indexOf('"', start) - start));
            }
            if (!body.contains("#chapter-2-head-1") || !body.contains("1.1 Article 1") || !body.contains("math-inline")
                || body.indexOf("1.1 Article 1") > body.indexOf("2 Article 2")) qFatal("Broken chapter, math or link");
        }
        if (QImage::fromData(icon).pixelColor(0, 0) != image.pixelColor(0, 0)) qFatal("Stale image");
        if (!body.contains("<strong>example</strong>") || !body.contains("disabled") ||
            body.contains("changed-article") != (phase == "edit" || phase == "asset")) qFatal("Wrong render");
        if (phase == "cold") initial = body;
        if (phase == "warm" && body != initial) qFatal("Cached output changed");
    }
    if (format == "html") {
        ArticleRenderer renderer(book.path, "test");
        QDomDocument graph;
        if (!renderer.render("```dot\ndigraph G { a -> b }\n```", "dot", book.path, graph, &error) ||
            !ArticleRenderer::html(graph).contains("data:image/png;base64,"))
            qFatal("Graphviz export failed: %s", qPrintable(error));
    }
    return 0;
}
