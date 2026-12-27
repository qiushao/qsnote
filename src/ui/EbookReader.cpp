#include "EbookReader.h"
#include "LiteHtmlWidget.h"
#include "Theme.h"
#include "UiStyle.h"
#include "core/BookArchive.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPdfBookmarkModel>
#include <QPushButton>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWidget>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <functional>
#include <gumbo.h>

namespace {
QString extractHtmlPlainText(const QByteArray &bytes) {
    if (bytes.isEmpty()) return {};
    QByteArray utf8 = bytes;
    if (utf8.startsWith("\xEF\xBB\xBF")) utf8.remove(0, 3);
    GumboOutput *output = gumbo_parse_with_options(&kGumboDefaultOptions, utf8.constData(), static_cast<size_t>(utf8.size()));
    if (!output) return {};

    QString out;
    out.reserve(utf8.size() / 2);
    QList<const GumboNode *> stack{output->root};
    while (!stack.isEmpty()) {
        const GumboNode *node = stack.takeLast();
        if (!node) continue;
        if (node->type == GUMBO_NODE_TEXT || node->type == GUMBO_NODE_WHITESPACE || node->type == GUMBO_NODE_CDATA) {
            if (node->v.text.text) out += QString::fromUtf8(node->v.text.text);
            continue;
        }
        if (node->type != GUMBO_NODE_ELEMENT && node->type != GUMBO_NODE_DOCUMENT) continue;
        if (node->type == GUMBO_NODE_ELEMENT) {
            const GumboTag tag = node->v.element.tag;
            if (tag == GUMBO_TAG_SCRIPT || tag == GUMBO_TAG_STYLE || tag == GUMBO_TAG_NOSCRIPT || tag == GUMBO_TAG_TEMPLATE) {
                continue;
            }
        }
        const GumboVector &children = (node->type == GUMBO_NODE_DOCUMENT) ? node->v.document.children : node->v.element.children;
        for (unsigned int i = children.length; i > 0; --i) {
            stack.append(static_cast<const GumboNode *>(children.data[i - 1]));
        }
    }
    gumbo_destroy_output(&kGumboDefaultOptions, output);
    return out;
}

QStringList findSnippets(const QString &plainText, const QString &needle) {
    QStringList hits;
    if (plainText.isEmpty() || needle.isEmpty()) return hits;
    int pos = 0;
    const int nLen = static_cast<int>(needle.size());
    const int total = static_cast<int>(plainText.size());
    while ((pos = static_cast<int>(plainText.indexOf(needle, pos, Qt::CaseInsensitive))) >= 0) {
        const int start = qMax(0, pos - 24);
        const int end = qMin(total, pos + nLen + 36);
        QString snippet = plainText.mid(start, end - start).simplified();
        if (start > 0) snippet.prepend(QStringLiteral("…"));
        if (end < total) snippet.append(QStringLiteral("…"));
        hits.append(snippet);
        pos += qMax(1, nLen);
    }
    return hits;
}
} // namespace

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

    auto *column = qobject_cast<QVBoxLayout *>(layout());
    searchBar_ = new QWidget(this);
    searchBar_->setObjectName("readerSearchBar");
    auto *searchLayout = row(searchBar_, 12, 6, 8);
    query_ = new QLineEdit(searchBar_);
    query_->setPlaceholderText(tr("输入关键词，按回车搜索整本书"));
    query_->setClearButtonEnabled(true);
    Theme::addLeadingIcon(query_, QStringLiteral("search"));
    auto *closeSearch = button({}, "closeReaderSearch", searchBar_);
    closeSearch->setProperty("iconButton", true);
    closeSearch->setIcon(Theme::icon("close"));
    closeSearch->setIconSize(QSize(14, 14));
    closeSearch->setFixedSize(26, 26);
    closeSearch->setToolTip(QCoreApplication::translate("MainWindow", "关闭"));
    closeSearch->setAccessibleName(closeSearch->toolTip());
    searchLayout->addWidget(query_, 1);
    searchLayout->addWidget(closeSearch);
    results_ = new QListWidget(this);
    results_->setObjectName("readerSearchResults");
    results_->setMaximumHeight(150);
    column->addWidget(searchBar_);
    column->addWidget(results_);
    searchBar_->hide();
    results_->hide();
    const auto hideSearch = [this] {
        searchBar_->hide();
        query_->clear();
        results_->hide();
    };
    connect(closeSearch, &QPushButton::clicked, this, hideSearch);
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), query_);
    escape->setContext(Qt::WidgetShortcut);
    connect(escape, &QShortcut::activated, this, hideSearch);

    view_ = new LiteHtmlWidget(archive_, this);
    view_->setZoomFactor(state.value("zoom", 1.0).toDouble());
    column->addWidget(view_, 1);

    connect(query_, &QLineEdit::returnPressed, this, &EbookReader::startSearch);
    connect(query_, &QLineEdit::textChanged, this, [this] {
        ++generation_;
        pendingHit_ = -1;
        results_->clear();
        results_->hide();
        if (view_) view_->clearSearchHighlight();
    });
    connect(results_, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        hitUrl_ = item->data(Qt::UserRole).toUrl();
        pendingHit_ = item->data(Qt::UserRole + 1).toInt();
        if (ready_ && view_->url().adjusted(QUrl::RemoveFragment) == hitUrl_) revealHit();
        else view_->loadUrl(hitUrl_);
    });
    connect(view_, &LiteHtmlWidget::urlChanged, this, &EbookReader::viewChanged);
    connect(view_, &LiteHtmlWidget::loadFinished, this, [this](bool ok) {
        ready_ = ok;
        if (ok) revealHit();
    });

    auto start = state.value("chapter").toUrl();
    if (start.scheme() != "qsbook") start = archive_->home;
    view_->loadUrl(start);
    if (ready_ && state.contains("y")) {
        const qreal savedY = state.value("y").toDouble();
        view_->setScrollY(savedY);
        // Re-apply after initial widget show/resize so the scroll range reflects final viewport size.
        QTimer::singleShot(0, this, [this, start, savedY] {
            if (view_ && view_->url() == start) view_->setScrollY(savedY);
        });
    }
}

EbookReader::~EbookReader() {
    blockSignals(true); // Closing the PDF resets its bookmark model during workspace teardown.
    savePosition();
    delete pdf_;
    ++generation_;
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
    if (view_ && ready_) {
        QSettings().setValue(settingsKey_, QVariantMap{{"chapter", view_->url()}, {"y", view_->scrollY()}, {"zoom", view_->zoomFactor()}});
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
    } else if (view_) {
        QList<QTreeWidgetItem *> parents{tree->invisibleRootItem()};
        for (const auto &entry : std::as_const(archive_->contents)) {
            while (parents.size() > entry.depth + 1) parents.removeLast();
            parents.append(add(parents.last(), entry.title, ordinal, entry.url));
        }
    }
}

void EbookReader::openOutlineTarget(const QVariant &target) {
    if (view_) {
        view_->loadUrl(target.toUrl());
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
    if (!view_) return -1;
    const auto url = view_->url();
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
    if (view_) return view_->zoomFactor();
    if (pageCount() > 0) return pdf_->rootObject()->property("zoomFactor").toReal();
    return 0;
}

void EbookReader::changeZoom(bool increase) {
    const auto scale = zoomFactor();
    if (scale <= 0) return;
    const auto next = qBound(0.25, increase ? scale * 1.2 : scale / 1.2, view_ ? 5.0 : 8.0);
    if (view_) {
        view_->setZoomFactor(next);
        emit viewChanged();
    } else {
        QMetaObject::invokeMethod(pdf_->rootObject(), "setZoom", Q_ARG(QVariant, next));
    }
}

void EbookReader::showFind() {
    if (pdf_ && pdf_->rootObject()) {
        pdf_->setFocus();
        QMetaObject::invokeMethod(pdf_->rootObject(), "showFind");
    } else if (searchBar_ && query_) {
        searchBar_->show();
        query_->setFocus();
        query_->selectAll();
    }
}

void EbookReader::revealHit() {
    if (!view_ || pendingHit_ < 0 || view_->url().adjusted(QUrl::RemoveFragment) != hitUrl_) return;
    view_->highlightSearchHit(search_, pendingHit_);
    pendingHit_ = -1;
}

void EbookReader::startSearch() {
    ++generation_;
    results_->clear();
    search_ = query_->text();
    results_->setVisible(!search_.isEmpty());
    if (view_) view_->clearSearchHighlight();
    if (search_.isEmpty() || !archive_) return;

    auto *progress = new QListWidgetItem(tr("正在搜索…"), results_);
    progress->setFlags(Qt::NoItemFlags);

    // Combine outline entries and enumerated chapters (deduplicated) so CHM entries
    // omitted by chm_enumerate() are still searched (G04/G06).
    searchChapters_.clear();
    QSet<QUrl> seen;
    for (const auto &entry : std::as_const(archive_->contents)) {
        const QUrl base = entry.url.adjusted(QUrl::RemoveFragment);
        if (base.isValid() && !seen.contains(base)) {
            seen.insert(base);
            searchChapters_.append(base);
        }
    }
    for (const auto &chapter : std::as_const(archive_->chapters)) {
        const QUrl base = chapter.adjusted(QUrl::RemoveFragment);
        if (base.isValid() && !seen.contains(base)) {
            seen.insert(base);
            searchChapters_.append(base);
        }
    }
    chapterIndex_ = 0;
    const int gen = generation_;
    QTimer::singleShot(0, this, [this, gen] {
        if (gen == generation_) scanBatch();
    });
}

void EbookReader::scanBatch() {
    if (!archive_) return;
    constexpr int batchSize = 24;
    const int end = qMin(static_cast<int>(searchChapters_.size()), chapterIndex_ + batchSize);
    while (chapterIndex_ < end) {
        const QUrl chapter = searchChapters_.at(chapterIndex_++);
        const auto res = archive_->resource(chapter);
        if (res.bytes.isEmpty()) continue;
        const QString plain = extractHtmlPlainText(res.bytes);
        const QStringList hits = findSnippets(plain, search_);
        if (hits.isEmpty()) continue;

        QString title = chapter.fileName();
        for (const auto &entry : std::as_const(archive_->contents)) {
            if (entry.url.adjusted(QUrl::RemoveFragment) == chapter) {
                title = entry.title;
                break;
            }
        }
        for (int i = 0; i < hits.size(); ++i) {
            auto *item = new QListWidgetItem(title + "  ·  " + hits.at(i), results_);
            item->setData(Qt::UserRole, chapter);
            item->setData(Qt::UserRole + 1, i);
        }
    }
    if (chapterIndex_ < searchChapters_.size()) {
        const int gen = generation_;
        QTimer::singleShot(0, this, [this, gen] {
            if (gen == generation_) scanBatch();
        });
    } else {
        delete results_->takeItem(0);
        if (results_->count() == 0) {
            auto *item = new QListWidgetItem(tr("没有找到匹配项"), results_);
            item->setFlags(Qt::NoItemFlags);
        }
    }
}
