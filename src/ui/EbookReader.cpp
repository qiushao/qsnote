#include "EbookReader.h"
#include "core/BookArchive.h"
#include <QBuffer>
#include <QPdfBookmarkModel>
#include <QTreeWidget>
#include <QCryptographicHash>
#include <QFile>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSettings>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineUrlRequestJob>
#include <QWebEngineUrlScheme>
#include <QWebEngineUrlSchemeHandler>
#include <QWebEngineView>
#include <functional>

namespace {
class BookSchemeHandler : public QWebEngineUrlSchemeHandler {
public:
    explicit BookSchemeHandler(BookArchive *archive) : QWebEngineUrlSchemeHandler(archive), archive_(archive) {}

    void requestStarted(QWebEngineUrlRequestJob *job) override {
        const auto resource = archive_->resource(job->requestUrl());
        if (resource.bytes.isEmpty()) {
            job->fail(QWebEngineUrlRequestJob::UrlNotFound);
            return;
        }
        auto *buffer = new QBuffer(job);
        buffer->setData(resource.bytes);
        buffer->open(QIODevice::ReadOnly);
        job->reply(resource.mime, buffer);
    }

private:
    const BookArchive *archive_;
};

class BookRequests : public QWebEngineUrlRequestInterceptor {
public:
    using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;
    void interceptRequest(QWebEngineUrlRequestInfo &info) override {
        const auto scheme = info.requestUrl().scheme();
        info.block(scheme != "qsbook" && scheme != "data");
    }
};
}

void EbookReader::registerBookScheme() {
    QWebEngineUrlScheme scheme("qsbook");
    scheme.setSyntax(QWebEngineUrlScheme::Syntax::Host);
    QWebEngineUrlScheme::registerScheme(scheme);
}

EbookReader::EbookReader(const QString &path, QWidget *parent)
    : QWidget(parent), path_(path), settingsKey_("reader/" + QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex()) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    const auto state = QSettings().value(settingsKey_).toMap();
    if (path.endsWith(".pdf", Qt::CaseInsensitive)) {
        pdf_ = new QQuickWidget(this);
        pdf_->setResizeMode(QQuickWidget::SizeRootObjectToView);
        pdf_->rootContext()->setContextProperty("bookUrl", QUrl::fromLocalFile(path));
        pdf_->rootContext()->setContextProperty("savedState", state);
        pdf_->rootContext()->setContextProperty("readerSettings", this);
        layout->addWidget(pdf_);
        pdf_->setSource(QUrl("qrc:/reader/PdfReader.qml"));
        if (auto *root = pdf_->rootObject()) {
            bookmarks_ = root->findChild<QPdfBookmarkModel *>("pdfBookmarks");
            if (bookmarks_) connect(bookmarks_, &QAbstractItemModel::modelReset, this, &EbookReader::outlineChanged);
        }
        if (pdf_->status() == QQuickWidget::Error) layout->addWidget(new QLabel(pdf_->errors().value(0).toString(), this));
        return;
    }
    archive_ = new BookArchive;
    archive_->setParent(this);
    const auto error = archive_->open(path);
    if (!error.isEmpty()) {
        layout->addWidget(new QLabel(error, this));
        return;
    }
    buildArchiveView(state);
}

void EbookReader::buildArchiveView(const QVariantMap &state) {
    // Index backwards so duplicate targets keep their first outline position.
    for (auto i = archive_->contents.size(); i > 0; --i) {
        const auto &target = archive_->contents.at(i - 1).url;
        const auto index = static_cast<int>(i - 1);
        outlineTargets_.insert(target, index);
        chapterTargets_.insert(target.adjusted(QUrl::RemoveFragment | QUrl::RemoveQuery), index);
    }
    auto *profile = new QWebEngineProfile(this);
    profile->installUrlSchemeHandler("qsbook", new BookSchemeHandler(archive_));
    profile->setUrlRequestInterceptor(new BookRequests(profile));
    auto *settings = profile->settings();
    settings->setAttribute(QWebEngineSettings::JavascriptEnabled, false);
    settings->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, false);
    settings->setAttribute(QWebEngineSettings::PluginsEnabled, false);
    settings->setDefaultTextEncoding("UTF-8");
    web_ = new QWebEngineView(this);
    web_->setPage(new QWebEnginePage(profile, web_));
    web_->setZoomFactor(state.value("zoom", 1.0).toDouble());
    auto *column = qobject_cast<QVBoxLayout *>(layout());
    query_ = new QLineEdit(this);
    query_->setPlaceholderText(tr("输入关键词，按回车搜索整本书"));
    query_->setClearButtonEnabled(true);
    results_ = new QListWidget(this);
    results_->setMaximumHeight(150);
    column->addWidget(query_);
    column->addWidget(results_);
    query_->hide();
    results_->hide();
    column->addWidget(web_, 1);
    QFile script(":/reader/find.js");
    if (script.open(QIODevice::ReadOnly)) script_ = QString::fromUtf8(script.readAll());
    connect(query_, &QLineEdit::returnPressed, this, &EbookReader::startSearch);
    connect(query_, &QLineEdit::textChanged, this, [this] {
        ++generation_;
        pendingHit_ = -1;
        results_->clear();
        results_->hide();
        delete scanner_;
        scanner_ = nullptr;
    });
    connect(results_, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        hitUrl_ = item->data(Qt::UserRole).toUrl();
        pendingHit_ = item->data(Qt::UserRole + 1).toInt();
        if (ready_ && web_->url().adjusted(QUrl::RemoveFragment) == hitUrl_) revealHit();
        else web_->load(hitUrl_);
    });
    connect(web_, &QWebEngineView::urlChanged, this, &EbookReader::viewChanged);
    connect(web_, &QWebEngineView::loadStarted, this, [this] { ready_ = false; });
    auto start = state.value("chapter").toUrl();
    if (start.scheme() != "qsbook") start = archive_->home;
    connect(web_, &QWebEngineView::loadFinished, this, [this, start, state, first = true](bool ok) mutable {
        ready_ = ok;
        if (!ok) return;
        if (first && web_->url() == start && state.contains("y")) {
            // Aim at the stored pixel center to avoid rounding down at fractional scales.
            // The page ratio includes both screen scaling and zoom.
            const auto y = state.value("y").toDouble();
            web_->page()->runJavaScript(QStringLiteral("scrollTo(0,(%1+0.5)/devicePixelRatio)").arg(y), QWebEngineScript::ApplicationWorld);
        }
        first = false;
        revealHit();
    });
    web_->load(start);
}

EbookReader::~EbookReader() {
    blockSignals(true); // Closing the PDF resets its bookmark model during workspace teardown.
    savePosition();
    delete pdf_;
    ++generation_;
    delete scanner_;
    delete web_; // Pages must release the profile before QObject destroys it.
}

void EbookReader::hideEvent(QHideEvent *event) {
    savePosition();
    QWidget::hideEvent(event);
}

void EbookReader::savePdf(int page, double x, double y, double zoom, bool fitWidth) {
    QSettings().setValue(settingsKey_, QVariantMap{{"page", page}, {"x", x}, {"y", y}, {"zoom", zoom}, {"fitWidth", fitWidth}});
}

void EbookReader::savePosition() {
    if (pdf_ && pdf_->rootObject()) QMetaObject::invokeMethod(pdf_->rootObject(), "savePosition");
    if (web_ && ready_) {
        QSettings().setValue(settingsKey_, QVariantMap{{"chapter", web_->url()}, {"y", web_->page()->scrollPosition().y()}, {"zoom", web_->zoomFactor()}});
    }
}

void EbookReader::populateOutline(QTreeWidget *tree) const {
    int ordinal = 0;
    const auto add = [&ordinal](QTreeWidgetItem *parent, const QString &title, int position, const QVariant &target) {
        auto *item = new QTreeWidgetItem(parent, {title});
        item->setData(0, Qt::UserRole, position);
        item->setData(0, Qt::UserRole + 1, QString::number(ordinal++));
        item->setData(0, Qt::UserRole + 2, target);
        return item;
    };
    if (bookmarks_) {
        const std::function<void(QTreeWidgetItem *, const QModelIndex &)> append = [&](QTreeWidgetItem *parent, const QModelIndex &index) {
            for (int row = 0; row < bookmarks_->rowCount(index); ++row) {
                const auto child = bookmarks_->index(row, 0, index);
                auto *item = add(parent, child.data(int(QPdfBookmarkModel::Role::Title)).toString(),
                                 child.data(int(QPdfBookmarkModel::Role::Page)).toInt(), QVariant::fromValue(QPersistentModelIndex(child)));
                append(item, child);
            }
        };
        append(tree->invisibleRootItem(), {});
    } else if (web_) {
        QList<QTreeWidgetItem *> parents{tree->invisibleRootItem()};
        for (const auto &entry: std::as_const(archive_->contents)) {
            while (parents.size() > entry.depth + 1) parents.removeLast();
            parents.append(add(parents.last(), entry.title, ordinal, entry.url));
        }
    }
}

void EbookReader::openOutlineTarget(const QVariant &target) {
    if (web_) {
        web_->load(target.toUrl());
    } else if (pdf_ && pdf_->rootObject()) {
        const auto index = target.value<QPersistentModelIndex>();
        if (!index.isValid()) return;
        QMetaObject::invokeMethod(pdf_->rootObject(), "goToBookmark",
                                  Q_ARG(QVariant, index.data(int(QPdfBookmarkModel::Role::Page))),
                                  Q_ARG(QVariant, index.data(int(QPdfBookmarkModel::Role::Location))),
                                  Q_ARG(QVariant, index.data(int(QPdfBookmarkModel::Role::Zoom))));
    }
}

int EbookReader::outlinePosition() const {
    if (pdf_ && pdf_->rootObject()) return pdf_->rootObject()->property("currentPage").toInt();
    if (!web_) return -1;
    const auto url = web_->url();
    const auto it = outlineTargets_.constFind(url);
    if (it != outlineTargets_.cend()) return it.value();
    return chapterTargets_.value(url.adjusted(QUrl::RemoveFragment | QUrl::RemoveQuery), -1);
}

int EbookReader::pageCount() const {
    return pdf_ && pdf_->rootObject() ? pdf_->rootObject()->property("pageCount").toInt() : 0;
}

void EbookReader::goToPage(int page) {
    if (pdf_ && pdf_->rootObject()) QMetaObject::invokeMethod(pdf_->rootObject(), "goToPage", Q_ARG(QVariant, page));
}

qreal EbookReader::zoomFactor() const {
    if (web_) return web_->zoomFactor();
    if (pageCount() > 0) return pdf_->rootObject()->property("zoomFactor").toReal();
    return 0;
}

void EbookReader::changeZoom(bool increase) {
    const auto scale = zoomFactor();
    if (scale <= 0) return;
    const auto next = qBound(0.25, increase ? scale * 1.2 : scale / 1.2, web_ ? 5.0 : 8.0);
    if (web_) {
        web_->setZoomFactor(next);
        emit viewChanged();
    } else {
        QMetaObject::invokeMethod(pdf_->rootObject(), "setZoom", Q_ARG(QVariant, next));
    }
}

void EbookReader::showFind() {
    if (pdf_ && pdf_->rootObject()) {
        pdf_->setFocus();
        QMetaObject::invokeMethod(pdf_->rootObject(), "showFind");
    } else if (query_) {
        query_->show();
        query_->setFocus();
        query_->selectAll();
    }
}

QString EbookReader::findScript(int hit) const {
    const auto args = QJsonDocument(QJsonArray{search_, hit}).toJson(QJsonDocument::Compact);
    return script_ + ".apply(null," + QString::fromUtf8(args) + ')';
}

void EbookReader::revealHit() {
    if (pendingHit_ < 0 || web_->url().adjusted(QUrl::RemoveFragment) != hitUrl_) return;
    web_->page()->runJavaScript(findScript(pendingHit_), QWebEngineScript::ApplicationWorld);
    pendingHit_ = -1;
}

void EbookReader::startSearch() {
    ++generation_;
    delete scanner_;
    scanner_ = nullptr;
    results_->clear();
    search_ = query_->text();
    results_->setVisible(!search_.isEmpty());
    if (search_.isEmpty()) return;
    auto *progress = new QListWidgetItem(tr("正在搜索…"), results_);
    progress->setFlags(Qt::NoItemFlags);
    chapterIndex_ = 0;
    scanner_ = new QWebEnginePage(web_->page()->profile(), web_);
    connect(scanner_, &QWebEnginePage::loadFinished, this, [this](bool ok) {
        if (!ok) { scanNext(); return; }
        const auto chapter = scanner_->url();
        scanner_->runJavaScript(findScript(-1), QWebEngineScript::ApplicationWorld,
            [self = QPointer<EbookReader>(this), generation = generation_, chapter](const QVariant &value) {
                if (!self || self->generation_ != generation) return;
                QString title = chapter.fileName();
                for (const auto &entry: std::as_const(self->archive_->contents)) {
                    if (entry.url.adjusted(QUrl::RemoveFragment) == chapter) { title = entry.title; break; }
                }
                const auto hits = value.toList();
                for (int i = 0; i < hits.size(); ++i) {
                    auto *item = new QListWidgetItem(title + "  ·  " + hits.at(i).toString().simplified(), self->results_);
                    item->setData(Qt::UserRole, chapter);
                    item->setData(Qt::UserRole + 1, i);
                }
                self->scanNext();
            });
    });
    scanNext();
}

void EbookReader::scanNext() {
    if (chapterIndex_ < archive_->chapters.size()) scanner_->load(archive_->chapters.at(chapterIndex_++));
    else {
        scanner_->deleteLater();
        scanner_ = nullptr;
        delete results_->takeItem(0);
        if (results_->count() == 0) {
            auto *item = new QListWidgetItem(tr("没有找到匹配项"), results_);
            item->setFlags(Qt::NoItemFlags);
        }
    }
}
