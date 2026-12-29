#include "StaticSite.h"
#include "AtomicFile.h"
#include "SiteDocuments.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>

bool StaticSite::copyDirectory(const QString &source, const QString &destination, QString *error) {
    if (!QDir().mkpath(destination)) {
        *error = QCoreApplication::translate("StaticSite", "无法创建目录：") + destination;
        return false;
    }
    QDirIterator files(source, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const auto path = files.next();
        const auto target = destination + path.mid(source.size());
        if (QFileInfo::exists(target)) continue;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            *error = path + ": " + file.errorString();
            return false;
        }
        if (!AtomicFile::write(target, file.readAll(), error)) return false;
    }
    return true;
}

// Qt serializes DOM attributes in hash order, which can change on every app launch.
// Only normalize generated XML fragments, never user templates, scripts or CSS.
QString StaticSite::stableMarkup(QString markup) {
    static const QRegularExpression tag(R"xml(<[\w:-]+((?: [\w:.-]+="[^"]*"){2,})/?>)xml");
    static const QRegularExpression attribute(R"xml( [\w:.-]+="[^"]*")xml");
    auto tags = tag.globalMatch(markup);
    while (tags.hasNext()) {
        const auto match = tags.next();
        auto values = attribute.globalMatch(match.captured(1));
        QStringList fields;
        while (values.hasNext()) fields.append(values.next().captured());
        std::sort(fields.begin(), fields.end(), std::greater<>());
        markup.replace(match.capturedStart(1), match.capturedLength(1), fields.join(QString()));
    }
    return markup;
}

QString StaticSite::rootPath(const Notebook &book) {
    auto path = QUrl(book.config["domain"].toString()).path();
    if (!path.startsWith('/')) path.prepend('/');
    if (!path.endsWith('/')) path.append('/');
    return path;
}

bool StaticSite::prepare(Notebook &book, QString *error) {
    if (book.config["theme"].toString() == "stellar") book.config["theme"] = "next";
    if (book.config["theme"].toString() != "next" && book.config["theme"].toString() != "3-jekyll" && book.config["theme"].toString() != "shiro" && book.config["theme"].toString() != "custom" && book.config["theme"].toString() != "plume") book.config["theme"] = "pure";
    if (!book.config.contains("commentPlatform")) book.config["commentPlatform"] = "none";
    for (const auto &directory: {"source/_posts", "source/_drafts", "public"}) {
        if (!QDir().mkpath(book.path + "/" + directory)) {
            *error = QCoreApplication::translate("StaticSite", "无法创建站点目录：") + directory;
            return false;
        }
    }
    const QMap<QString, QString> pages{{"categories", "分类"}, {"tags", "标签"}, {"links", "友链"}, {"about", "关于"}};
    for (auto it = pages.cbegin(); it != pages.cend(); ++it) {
        const auto path = book.path + "/source/" + it.key() + "/index.md";
        if (QFileInfo::exists(path)) continue;
        auto source = "---\n" + QJsonDocument(QJsonObject{{"title", it.value()}, {"layout", it.key()}, {"comments", false}}).toJson() + "---\n";
        if (it.key() == "about") {
            QFile file(":/site/about.md");
            if (!file.open(QIODevice::ReadOnly)) {
                *error = file.fileName() + ": " + file.errorString();
                return false;
            }
            source = file.readAll();
        }
        if (!AtomicFile::write(path, source, error)) return false;
    }
    return true;
}

QByteArray StaticSite::postSource(const Note &note) {
    if (SiteDocuments::isDocument(note)) {
        const QJsonObject metadata{{"title", note.title}, {"layout", "doc"}, {"qsnote", true},
                                   {"draft", note.metadata["draft"].toBool()}, {"collectionId", note.metadata["collectionId"]}};
        return "---\n" + QJsonDocument(metadata).toJson() + "---\n" + note.content.toUtf8();
    }
    // Explicit front matter edited in the Markdown body is owned by the author.
    if (note.content.startsWith("---\n") || note.content.startsWith("---\r\n")) return note.content.toUtf8();
    QJsonArray categories;
    if (!note.metadata["category"].toString().isEmpty()) categories.append(note.metadata["category"]);
    QJsonArray tags;
    for (const auto &tag: note.metadata["tags"].toString().split(QRegularExpression("[,，]"), Qt::SkipEmptyParts)) {
        if (!tag.trimmed().isEmpty()) tags.append(tag.trimmed());
    }
    QJsonObject metadata{{"title", note.title}, {"layout", "post"}, {"categories", categories}, {"tags", tags}, {"qsnote", true}};
    if (note.metadata["pinned"].toBool()) metadata["pinned"] = true;
    const auto keywords = note.metadata["keywords"].toString().trimmed();
    if (!keywords.isEmpty()) metadata["keywords"] = keywords;
    const auto date = note.metadata["date"].toString();
    if (!date.isEmpty()) metadata["date"] = date;
    const auto slug = note.metadata["slug"].toString().trimmed();
    if (!slug.isEmpty()) metadata["slug"] = slug;
    return "---\n" + QJsonDocument(metadata).toJson() + "---\n" + note.content.toUtf8();
}

QString StaticSite::postBody(const QString &source) {
    if (!source.startsWith("---\n")) return source;
    const auto end = source.indexOf("\n---\n", 4);
    if (end < 0) return source;
    const auto header = QJsonDocument::fromJson(source.mid(4, end - 4).toUtf8()).object();
    return header["qsnote"].toBool() ? source.mid(end + 5) : source;
}

