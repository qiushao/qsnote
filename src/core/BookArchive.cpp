#include "BookArchive.h"
#include <QBuffer>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QTextCodec>
#include <QTextDocumentFragment>
#include <QWebEngineUrlRequestJob>
#include <QWebEngineUrlScheme>
#include <QtEndian>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <chm_lib.h>
#include <private/qzipreader_p.h>

namespace {
QUrl entryUrl(const QString &path) {
    QUrl url("qsbook://archive/");
    url.setPath(path.startsWith('/') ? path : '/' + path);
    return url;
}

QString decodeChm(const QByteArray &bytes) {
    auto *codec = QTextCodec::codecForHtml(bytes, nullptr);
    if (codec) return codec->toUnicode(bytes);
    return bytes.isValidUtf8() ? QString::fromUtf8(bytes) : QTextCodec::codecForName("GB18030")->toUnicode(bytes);
}

QDomDocument xml(const QByteArray &bytes) {
    QDomDocument doc;
    doc.setContent(bytes, true);
    return doc;
}

int nesting(QDomNode node, const QString &tag) {
    int depth = 0;
    while (!(node = node.parentNode()).isNull()) {
        if (node.toElement().localName() == tag) ++depth;
    }
    return depth;
}

QUrl resolve(const QUrl &base, QString href) {
    return base.resolved(QUrl(href.replace('\\', '/')));
}
}

BookArchive::BookArchive() = default;

BookArchive::~BookArchive() {
    if (chm_) chm_close(chm_);
}

void BookArchive::registerScheme() {
    QWebEngineUrlScheme scheme("qsbook");
    scheme.setSyntax(QWebEngineUrlScheme::Syntax::Host);
    QWebEngineUrlScheme::registerScheme(scheme);
}

QString BookArchive::open(const QString &path) {
    QString error;
    const bool ok = path.endsWith(".epub", Qt::CaseInsensitive) ? readEpub(path, error) : readChm(path);
    if (!ok || chapters.isEmpty()) return error.isEmpty() ? tr("电子书已损坏或缺少可阅读的章节。") : error;
    if (home.isEmpty()) home = chapters.first();
    if (data(home).isEmpty()) return tr("无法读取电子书首页。");
    if (contents.isEmpty()) {
        for (const auto &chapter: chapters) contents.append({chapter.fileName(), chapter, 0});
    }
    return {};
}

bool BookArchive::readEpub(const QString &path, QString &error) {
    zip_ = std::make_unique<QZipReader>(path);
    for (const auto &info: zip_->fileInfoList()) {
        if (info.isFile) sizes_.insert('/' + info.filePath, info.size);
    }
    const auto encryption = xml(data(entryUrl("META-INF/encryption.xml"))).elementsByTagName("EncryptionMethod");
    for (int i = 0; i < encryption.size(); ++i) {
        const auto algorithm = encryption.at(i).toElement().attribute("Algorithm");
        if (algorithm != "http://www.idpf.org/2008/embedding" && algorithm != "http://ns.adobe.com/pdf/enc#RC") {
            error = tr("此 EPUB 受 DRM 保护，无法打开。");
            return false;
        }
    }
    const auto container = xml(data(entryUrl("META-INF/container.xml")));
    const auto package = entryUrl(container.elementsByTagName("rootfile").at(0).toElement().attribute("full-path"));
    const auto doc = xml(data(package));
    QHash<QString, QUrl> manifest;
    QUrl nav;
    QUrl ncx;
    const auto items = doc.elementsByTagName("item");
    for (int i = 0; i < items.size(); ++i) {
        const auto item = items.at(i).toElement();
        const auto target = resolve(package, item.attribute("href"));
        manifest.insert(item.attribute("id"), target);
        if (item.attribute("properties").simplified().split(' ').contains("nav")) nav = target;
        if (item.attribute("media-type") == "application/x-dtbncx+xml") ncx = target;
    }
    const auto refs = doc.elementsByTagName("itemref");
    for (int i = 0; i < refs.size(); ++i) {
        const auto target = manifest.value(refs.at(i).toElement().attribute("idref"));
        if (!sizes_.contains(target.path())) return false;
        chapters.append(target);
    }
    const auto navs = xml(data(nav)).elementsByTagName("nav");
    for (int i = 0; i < navs.size(); ++i) {
        const auto element = navs.at(i).toElement();
        if (!element.attributeNS("http://www.idpf.org/2007/ops", "type").split(' ').contains("toc")) continue;
        const auto links = element.elementsByTagName("a");
        for (int j = 0; j < links.size(); ++j) {
            const auto link = links.at(j).toElement();
            contents.append({link.text().simplified(), resolve(nav, link.attribute("href")), qMax(0, nesting(link, "ol") - 1)});
        }
        break;
    }
    if (contents.isEmpty()) {
        const auto points = xml(data(ncx)).elementsByTagName("navPoint");
        for (int i = 0; i < points.size(); ++i) {
            const auto point = points.at(i).toElement();
            contents.append({point.firstChildElement("navLabel").text().simplified(),
                             resolve(ncx, point.firstChildElement("content").attribute("src")), nesting(point, "navPoint")});
        }
    }
    return true;
}

bool BookArchive::readChm(const QString &path) {
#ifdef Q_OS_WIN
    chm_ = chm_open(const_cast<wchar_t *>(reinterpret_cast<const wchar_t *>(path.utf16())));
#else
    chm_ = chm_open(QFile::encodeName(path).constData());
#endif
    if (!chm_) return false;
    const auto collect = [](chmFile *, chmUnitInfo *info, void *context) {
        auto *archive = static_cast<BookArchive *>(context);
        const auto name = decodeChm(info->path);
        archive->chmNames_.insert(name.toCaseFolded(), info->path);
        const auto ext = QFileInfo(name).suffix().toLower();
        if (ext == "htm" || ext == "html" || ext == "xhtml") archive->chapters.append(entryUrl(name));
        return CHM_ENUMERATOR_CONTINUE;
    };
    if (!chm_enumerate(chm_, CHM_ENUMERATE_NORMAL | CHM_ENUMERATE_FILES, collect, this)) return false;
    QUrl toc;
    const auto system = data(entryUrl("/#SYSTEM"));
    for (qsizetype i = 4; i + 4 <= system.size();) {
        const auto type = qFromLittleEndian<quint16>(system.constData() + i);
        const auto size = qFromLittleEndian<quint16>(system.constData() + i + 2);
        i += 4;
        if (size > system.size() - i) break;
        if (type == 0 || type == 2) {
            const auto name = decodeChm(system.mid(i, size).split('\0').first());
            const auto url = resolve(entryUrl("/"), name);
            if (type == 0) toc = url;
            else home = url;
        }
        i += size;
    }
    if (toc.isEmpty()) {
        for (const auto &name: std::as_const(chmNames_)) {
            if (name.toLower().endsWith(".hhc")) { toc = entryUrl(decodeChm(name)); break; }
        }
    }
    const auto hhc = decodeChm(data(toc));
    const QRegularExpression tokens(R"(<(/?ul|object|/object|param)\b([^>]*)>)", QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression attrs(R"re((name|value)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))re", QRegularExpression::CaseInsensitiveOption);
    int level = 0;
    QString title;
    QString href;
    auto matches = tokens.globalMatch(hhc);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const auto tag = match.captured(1).toLower();
        if (tag == "ul") ++level;
        else if (tag == "/ul") level = qMax(0, level - 1);
        else if (tag == "object") { title.clear(); href.clear(); }
        else if (tag == "param") {
            QHash<QString, QString> fields;
            auto attributes = attrs.globalMatch(match.captured(2));
            while (attributes.hasNext()) {
                const auto a = attributes.next();
                fields.insert(a.captured(1).toLower(), QTextDocumentFragment::fromHtml(a.captured(a.lastCapturedIndex())).toPlainText());
            }
            const auto key = fields.value("name").toLower();
            if (key == "name") title = fields.value("value");
            if (key == "local") href = fields.value("value");
        } else if (!href.isEmpty()) {
            contents.append({title, resolve(toc, href), qMax(0, level - 1)});
        }
    }
    return true;
}

QByteArray BookArchive::data(const QUrl &url) const {
    const auto path = url.path();
    constexpr qint64 maxSize = 128 * 1024 * 1024;
    if (zip_) {
        const auto size = sizes_.value(path, -1);
        if (size <= 0 || size > maxSize) return {};
        return zip_->fileData(path.mid(1));
    }
    chmUnitInfo info{};
    const auto name = chmNames_.value(path.toCaseFolded(), path.toUtf8());
    if (!chm_ || chm_resolve_object(chm_, name.constData(), &info) != CHM_RESOLVE_SUCCESS || info.length > maxSize) return {};
    QByteArray bytes(static_cast<qsizetype>(info.length), Qt::Uninitialized);
    if (chm_retrieve_object(chm_, &info, reinterpret_cast<unsigned char *>(bytes.data()), 0, bytes.size()) != bytes.size()) return {};
    return bytes;
}

void BookArchive::requestStarted(QWebEngineUrlRequestJob *job) {
    const auto url = job->requestUrl();
    auto bytes = data(url);
    if (url.host() != "archive" || bytes.isEmpty()) {
        job->fail(QWebEngineUrlRequestJob::UrlNotFound);
        return;
    }
    auto mime = QMimeDatabase().mimeTypeForFile(url.fileName(), QMimeDatabase::MatchExtension).name().toLatin1();
    if (mime == "application/xhtml+xml") mime = "text/html";
    if (chm_ && mime == "text/html") bytes = QByteArray::fromHex("efbbbf") + decodeChm(bytes).toUtf8();
    auto *buffer = new QBuffer(job);
    buffer->setData(bytes);
    buffer->open(QIODevice::ReadOnly);
    job->reply(mime, buffer);
}
