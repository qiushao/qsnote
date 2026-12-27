#include "BookArchive.h"
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QTextCodec>
#include <QTextDocumentFragment>
#include <QtEndian>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <chm_lib.h>
#include <miniz.h>

namespace {
bool isArchiveUrl(const QUrl &url) {
    return url.isValid() && url.scheme() == "qsbook" && url.authority() == "archive";
}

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

struct BookArchive::Epub {
    QFile file;
    mz_zip_archive zip{};
    QHash<QString, mz_uint> entries;

    ~Epub() {
        if (zip.m_pState) mz_zip_reader_end(&zip);
    }
};

BookArchive::BookArchive() = default;

BookArchive::~BookArchive() {
    close();
}

void BookArchive::close() {
    epub_.reset();
    if (chm_) chm_close(chm_);
    chm_ = nullptr;
    chmNames_.clear();
    chapters.clear();
    contents.clear();
    home.clear();
}

QString BookArchive::open(const QString &path) {
    close();
    QString error;
    const bool ok = path.endsWith(".epub", Qt::CaseInsensitive) ? readEpub(path, error) : readChm(path);
    if (!ok || chapters.isEmpty()) {
        close();
        return error.isEmpty() ? tr("电子书已损坏或缺少可阅读的章节。") : error;
    }
    if (home.isEmpty()) home = chapters.first();
    if (data(home).isEmpty()) {
        close();
        return tr("无法读取电子书首页。");
    }
    if (contents.isEmpty()) {
        for (const auto &chapter: chapters) contents.append({chapter.fileName(), chapter, 0});
    }
    return {};
}

bool BookArchive::readEpub(const QString &path, QString &error) {
    epub_ = std::make_unique<Epub>();
    epub_->file.setFileName(path);
    if (!epub_->file.open(QIODevice::ReadOnly)) return false;
    auto *zip = &epub_->zip;
    zip->m_pIO_opaque = &epub_->file;
    zip->m_pRead = [](void *opaque, mz_uint64 offset, void *buffer, size_t size) -> size_t {
        auto *file = static_cast<QFile *>(opaque);
        if (offset > static_cast<mz_uint64>(file->size()) || !file->seek(static_cast<qint64>(offset))) return 0;
        return file->read(static_cast<char *>(buffer), static_cast<qint64>(size)) == static_cast<qint64>(size) ? size : 0;
    };
    if (!mz_zip_reader_init(zip, epub_->file.size(), MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY)) return false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(zip); ++i) {
        if (mz_zip_reader_is_file_a_directory(zip, i)) continue;
        const auto length = mz_zip_reader_get_filename(zip, i, nullptr, 0);
        if (length <= 1) continue;
        QByteArray name(length, Qt::Uninitialized);
        mz_zip_reader_get_filename(zip, i, name.data(), length);
        name.chop(1);
        if (name.isValidUtf8()) epub_->entries.insert('/' + QString::fromUtf8(name), i);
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
        if (!isArchiveUrl(target) || !epub_->entries.contains(target.path())) return false;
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
    if (!isArchiveUrl(url)) return {};
    const auto path = url.path();
    if (path.contains(QChar::Null) || path.contains('\\') || path.split('/').contains("..")) return {};
    constexpr qint64 maxSize = 128 * 1024 * 1024;
    if (epub_) {
        const auto entry = epub_->entries.constFind(path);
        if (entry == epub_->entries.cend()) return {};
        auto *zip = &epub_->zip;
        mz_zip_archive_file_stat info{};
        if (!mz_zip_reader_file_stat(zip, *entry, &info) || !info.m_comp_size ||
            !info.m_uncomp_size || info.m_uncomp_size > maxSize) return {};
        // The fixed output buffer bounds actual inflation. miniz also checks size and CRC.
        QByteArray bytes(static_cast<qsizetype>(info.m_uncomp_size), Qt::Uninitialized);
        if (!mz_zip_reader_extract_to_mem(zip, *entry, bytes.data(), bytes.size(), 0)) return {};
        return bytes;
    }
    chmUnitInfo info{};
    const auto name = chmNames_.value(path.toCaseFolded(), path.toUtf8());
    if (!chm_ || chm_resolve_object(chm_, name.constData(), &info) != CHM_RESOLVE_SUCCESS || info.length > maxSize) return {};
    QByteArray bytes(static_cast<qsizetype>(info.length), Qt::Uninitialized);
    if (chm_retrieve_object(chm_, &info, reinterpret_cast<unsigned char *>(bytes.data()), 0, bytes.size()) != bytes.size()) return {};
    return bytes;
}

BookArchive::Resource BookArchive::resource(const QUrl &url) const {
    // CHM enumeration can omit regular entries that resolve by name. Keep metadata private.
    if (chm_ && (url.path().startsWith("/#") || url.path().startsWith("/$"))) return {};
    auto bytes = data(url);
    if (bytes.isEmpty()) return {};
    auto mime = QMimeDatabase().mimeTypeForFile(url.fileName(), QMimeDatabase::MatchExtension).name().toLatin1();
    if (mime == "application/xhtml+xml") mime = "text/html";
    if (chm_ && mime == "text/html") bytes = QByteArray::fromHex("efbbbf") + decodeChm(bytes).toUtf8();
    return {std::move(bytes), std::move(mime)};
}
