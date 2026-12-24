#include "MarkdownPreview.h"
#ifdef QSNOTE_BUILD_PERF
#include "ReadingView.h"
#include "core/ArticleParser.h"
#include "core/DiagramRuntime.h"
#include "core/MermaidFlowRenderer.h"
#include "core/MermaidSequenceRenderer.h"
#include "core/MermaidClassRenderer.h"
#include "core/MermaidGanttRenderer.h"
#include "core/MermaidPieRenderer.h"
#include "core/MermaidXYChartRenderer.h"
#include <algorithm>
#endif
#include "FindReplaceDialog.h"
#include "Theme.h"
#include "UiStyle.h"
#include "core/MarkmapRenderer.h"
#include "core/PlantUmlRenderer.h"
#include "core/PyplotRenderer.h"
#include "core/WebTranslations.h"
#include <QDesktopServices>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontDatabase>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMimeDatabase>
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebChannel>
#include <QWebEngineDownloadRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>

namespace {
class PreviewPage : public QWebEnginePage {
public:
    using QWebEnginePage::QWebEnginePage;

protected:
    bool acceptNavigationRequest(const QUrl &url, NavigationType type, bool mainFrame) override {
        if (type == NavigationTypeLinkClicked) {
            if (url.adjusted(QUrl::RemoveFragment) == QUrl("qrc:/web/preview.html")) return true;
            if (url.scheme() == "https" || url.scheme() == "http" || url.scheme() == "mailto") QDesktopServices::openUrl(url);
            return false;
        }
        return !mainFrame || url.adjusted(QUrl::RemoveFragment) == QUrl("qrc:/web/preview.html");
    }
};

// The preview only renders a generated page, so Chromium's "Save page" and "View page
// source" entries are meaningless here. Their texts are provided by the Qt WebEngine
// translators rather than by this class, so translate the same source strings to find
// them in the current UI language.
void removePageItems(QMenu *menu) {
    const QStringList unwanted{
            QCoreApplication::translate("RenderViewContextMenuQt", "Save page"),
            QCoreApplication::translate("RenderViewContextMenuQt", "View page source")};
    for (QAction *action: menu->actions()) {
        if (!action->isSeparator() && unwanted.contains(action->text())) menu->removeAction(action);
    }
    // Removing entries leaves the separators that grouped them behind.
    QAction *kept = nullptr;
    for (QAction *action: menu->actions()) {
        if (action->isSeparator() && (!kept || kept->isSeparator())) menu->removeAction(action);
        else
            kept = action;
    }
    const auto remaining = menu->actions();
    if (!remaining.isEmpty() && remaining.constLast()->isSeparator()) menu->removeAction(remaining.constLast());
}
}// namespace

QVariantMap PreviewBridge::localImage(const QString &url, const QString &knownVersion) { // NOLINT(readability-convert-member-functions-to-static): WebChannel slot.
    const QUrl location(url);
    if (!location.isLocalFile()) return {};
    const auto path = location.toLocalFile();
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()) return {};
    const auto version = QStringLiteral("%1:%2:%3").arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch())
                             .arg(info.metadataChangeTime().toMSecsSinceEpoch());
    if (version == knownVersion) return {{"version", version}};
    if (!QImageReader(path).canRead()) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent).name();
    return {{"version", version}, {"data", "data:" + mime + ";base64," + QString::fromLatin1(file.readAll().toBase64())}};
}

void PreviewBridge::setPyplotContext(const QString &root, const QString &directory, int revision) {
    revision_ = revision;
    notebookRoot_ = root;
    directory_ = directory;
#ifdef QSNOTE_BUILD_PERF
    if (revision != precomputedRevision_) {
        precomputedRevision_ = -1;
        precomputedPlantUml_.clear();
        precomputedPyplot_.clear();
    }
#endif
    if (pyplot_) pyplot_->cancel();
    if (plantUml_) plantUml_->cancel();
}

#ifdef QSNOTE_BUILD_PERF
void PreviewBridge::setPrecomputedGraphics(int revision, const QHash<QString, QPair<QByteArray, QString>> &plantUml,
                                           const QList<QPair<QByteArray, QString>> &pyplot) {
    precomputedRevision_ = revision;
    precomputedPlantUml_ = plantUml;
    precomputedPyplot_ = pyplot;
}
#endif

QString PreviewBridge::mermaidMindmap(const QString &source) {
    return MarkmapRenderer::fromMermaid(source);
}

void PreviewBridge::renderPyplot(const QString &source, int revision, int id) {
    if (revision != revision_) {
        emit pyplotRendered(revision, id, {}, tr("Python 绘图已取消。"));
        return;
    }
#ifdef QSNOTE_BUILD_PERF
    if (revision == precomputedRevision_ && !precomputedPyplot_.isEmpty()) {
        const auto entry = precomputedPyplot_.takeFirst();
        QTimer::singleShot(0, this, [this, revision, id, data = QString::fromLatin1(entry.first.toBase64()), error = entry.second] {
            emit pyplotRendered(revision, id, data, error);
        });
        return;
    }
#endif
    if (pyplot_) pyplot_->cancel();
    if (plantUml_) plantUml_->cancel();
    auto *renderer = new PyplotRenderer(this);
    pyplot_ = renderer;
    connect(renderer, &PyplotRenderer::finished, this, [this, renderer, revision, id](const QByteArray &png, const QString &error) {
        pyplot_.clear();
        emit pyplotRendered(revision, id, QString::fromLatin1(png.toBase64()), error);
        renderer->deleteLater();
    });
    renderer->render(source, notebookRoot_, directory_);
}

void PreviewBridge::renderPlantUml(const QString &source, int revision, int id) {
    if (revision != revision_) {
        emit plantUmlRendered(revision, id, {}, {});
        return;
    }
#ifdef QSNOTE_BUILD_PERF
    if (revision == precomputedRevision_ && precomputedPlantUml_.contains(source)) {
        const auto entry = precomputedPlantUml_.value(source);
        QTimer::singleShot(0, this, [this, revision, id, data = QString::fromLatin1(entry.first.toBase64()), error = entry.second] {
            emit plantUmlRendered(revision, id, data, error);
        });
        return;
    }
#endif
    auto *renderer = new PlantUmlRenderer(this);
    plantUml_ = renderer;
    connect(renderer, &PlantUmlRenderer::finished, this, [this, renderer, revision, id](const QByteArray &png, const QString &error) {
        if (plantUml_ == renderer) plantUml_.clear();
        emit plantUmlRendered(revision, id, QString::fromLatin1(png.toBase64()), error);
        renderer->deleteLater();
    });
    renderer->render(source);
}

MarkdownPreview::MarkdownPreview(QWidget *parent) : QWidget(parent), bridge_(new PreviewBridge(this)) {
    connect(&PyplotEnvironment::instance(), &PyplotEnvironment::changed, this, &MarkdownPreview::invalidatePyplot);
    setObjectName("preview");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *headings = new QShortcut(QKeySequence("Ctrl+G"), this);
    headings->setContext(Qt::WidgetWithChildrenShortcut);
    connect(headings, &QShortcut::activated, this, &MarkdownPreview::showHeadingNavigation);
#ifdef QSNOTE_BUILD_PERF
    if (qApp->property("nativeReading").toBool()) {
        reader_ = new ReadingView(this);
        layout->addWidget(reader_);
        connect(reader_, &ReadingView::rendered, this, [this](int revision) {
            if (revision != revision_) return;
            renderedRevision_ = revision;
            if (pendingLine_ >= 0) {
                const int line = pendingLine_;
                pendingLine_ = -1;
                scrollToLine(line, pendingLineCentered_);
            }
            if (!pendingAnchor_.isEmpty()) scrollToAnchor(pendingAnchor_);
            if (pendingFind_ || (findDialog_ && findDialog_->isVisible())) loadFindText();
            emit rendered(revision);
        });
        connect(reader_, &ReadingView::pyplotFallbackRequested, this,
                [this](int revision, const QHash<QString, QPair<QByteArray, QString>> &plantUml,
                       const QList<QPair<QByteArray, QString>> &pyplot) {
            if (revision != revision_ || !reader_) return;
            bridge_->setPrecomputedGraphics(revision_, plantUml, pyplot);
            fallbackToWebView();
            loading_ = true;
            webView_->load(QUrl("qrc:/web/preview.html"));
        });
        connect(reader_, &ReadingView::localLinkActivated, this, &MarkdownPreview::localLinkActivated);
        connect(reader_, &ReadingView::taskToggled, this, &MarkdownPreview::taskToggled);
        connect(reader_, &ReadingView::sourceLineChanged, this, &MarkdownPreview::sourceLineChanged);
        reader_->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(reader_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
            showContextMenu(reader_->viewport()->mapToGlobal(pos), reader_->diagramIdAt(pos));
        });
        setFocusProxy(reader_);
        setFocusPolicy(reader_->focusPolicy());
        return;
    }
#endif
    createWebView();
}

#ifdef QSNOTE_BUILD_PERF
void MarkdownPreview::fallbackToWebView() {
    if (!reader_) return;
    const bool focused = reader_->hasFocus();
    reader_->cancelGraphics();
    reader_->hide();
    reader_->setParent(nullptr);
    reader_->deleteLater();
    reader_ = nullptr;
    loading_ = false;
    createWebView();
    if (focused) webView_->setFocus();
}
#endif

void MarkdownPreview::createWebView() {
    webView_ = new QWebEngineView(this);
    layout()->addWidget(webView_);
    setFocusProxy(webView_);
    setFocusPolicy(webView_->focusPolicy());
    webView_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(webView_, &QWidget::customContextMenuRequested, this, &MarkdownPreview::requestContextMenu);
    webView_->setPage(new PreviewPage(this));
    webView_->page()->setBackgroundColor(Theme::color("window"));
    installWebTranslations(webView_->page());
    auto *channel = new QWebChannel(webView_->page());
    channel->registerObject("previewBridge", bridge_);
    webView_->page()->setWebChannel(channel);
    webView_->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, true);
    webView_->settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
    // The standard "Save image" action emits a download request that the application
    // must accept, otherwise Qt WebEngine silently cancels it and the item does
    // nothing. Local images are inlined as data URLs, so no other path saves them.
    connect(webView_->page()->profile(), &QWebEngineProfile::downloadRequested, this, [this](QWebEngineDownloadRequest *download) {
        if (download->page() != webView_->page()) return;
        const auto mime = download->mimeType();
        if (!mime.isEmpty() && !mime.startsWith("image/")) return;
        auto name = download->suggestedFileName();
        if (name.isEmpty()) name = QStringLiteral("image");
        const auto suffix = QMimeDatabase().mimeTypeForName(mime).preferredSuffix();
        if (!suffix.isEmpty() && QFileInfo(name).suffix().isEmpty()) name += '.' + suffix;
        const auto path = QFileDialog::getSaveFileName(this, tr("保存图片"), name, tr("图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp *.svg)"));
        if (path.isEmpty()) {
            download->cancel();
            return;
        }
        const QFileInfo target(path);
        download->setDownloadDirectory(target.absolutePath());
        download->setDownloadFileName(target.fileName());
        download->accept();
    });
    connect(bridge_, &PreviewBridge::readyReceived, this, [this] {
        ready_ = true;
        applyReaderSettings();
        setHeadingFoldingEnabled(QSettings().value("reader/headingFolding", false).toBool());
        emit bridge_->documentChanged(markdown_, revision_, true, baseUrl_);
        const int line = pendingLine_;
        pendingLine_ = -1;
        if (line >= 0) scrollToLine(line, pendingLineCentered_);
    });
    connect(bridge_, &PreviewBridge::renderedReceived, this, [this](int revision) {
        renderedRevision_ = revision;
        if (!pendingAnchor_.isEmpty()) scrollToAnchor(pendingAnchor_);
        if (pendingFind_ || (findDialog_ && findDialog_->isVisible())) loadFindText();
        emit rendered(revision);
    });
    connect(bridge_, &PreviewBridge::sourceLineReceived, this, [this](int revision, int line) {
        if (revision == revision_ && line >= 0) emit sourceLineChanged(line);
    });
    connect(bridge_, &PreviewBridge::syncLineReceived, this, [this](int requestId, int line) {
        if (auto callback = syncLineCallbacks_.take(requestId)) callback(line);
    });
    connect(bridge_, &PreviewBridge::taskChangedReceived, this, [this](int revision, int line, bool checked) {
        if (revision == revision_ && line >= 0) emit taskToggled(line, checked);
    });
    connect(bridge_, &PreviewBridge::localLinkRequested, this, [this](int revision, const QString &url) {
        const QUrl target(url);
        if (revision == revision_ && revision == renderedRevision_ && target.isLocalFile()) emit localLinkActivated(target);
    });
    connect(bridge_, &PreviewBridge::diagramPngReceived, this, [this](int requestId, const QString &data) {
        if (requestId != captureId_ || capture_ == Capture::None || data.isEmpty()) return;
        const auto mode = capture_;
        const auto path = capturePath_;
        capture_ = Capture::None;
        capturePath_.clear();
        const QByteArray png = QByteArray::fromBase64(data.toLatin1());
        if (mode == Capture::File) {
            QFile file(path);
            if (file.open(QIODevice::WriteOnly)) file.write(png);
            return;
        }
        QImage image;
        if (image.loadFromData(png, "PNG")) QApplication::clipboard()->setImage(image);
    });
}

void MarkdownPreview::applyReaderSettings() {
#ifdef QSNOTE_BUILD_PERF
    if (reader_) {
        reader_->applyReaderSettings();
        return;
    }
#endif
    webView_->page()->setBackgroundColor(Theme::color("window"));
    if (!ready_) return;
    QSettings settings;
    settings.beginGroup("reader");
    // 阅读区与窗口同色，主题模式和主题色改变时背景一起偏移。
    const QJsonObject options{
        {"theme", Theme::isDark() ? "dark" : "light"},
        {"surface", Theme::color("window").name()},
        {"foreground", Theme::color("text").name()},
        {"scrollbar", Theme::color("scrollbar").name()},
        {"scrollbarHover", Theme::color("scrollbarHover").name()},
        {"fontFamily", settings.value("fontFamily").toString()},
        {"fontSize", qBound(8, settings.value("fontSize", 16).toInt(), 72)},
        {"lineHeight", qBound(1.0, settings.value("lineHeight", 1.75).toDouble(), 3.0)},
        {"contentWidth", qBound(0, settings.value("contentWidth", 0).toInt(), 3000)}
    };
    webView_->page()->runJavaScript("window.qsnotePreview.setReaderStyle(" + QString::fromUtf8(QJsonDocument(options).toJson(QJsonDocument::Compact)) + ")");
}

void MarkdownPreview::showSettings() {
    QDialog dialog(this);
    dialog.setObjectName("readerSettings");
    dialog.setWindowTitle(tr("阅读设置（所有笔记）"));
    auto *layout = new QFormLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    layout->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
    QSettings settings;
    settings.beginGroup("reader");
    auto *font = new QComboBox(&dialog);
    font->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    font->setMinimumContentsLength(16);
    font->setObjectName("readerFont");
    font->addItem(tr("系统默认"), QString());
    for (const auto &family: QFontDatabase::families()) font->addItem(family, family);
    font->setCurrentIndex(qMax(0, font->findData(settings.value("fontFamily", QString()))));
    layout->addRow(tr("字体"), font);
    auto *size = new QSpinBox(&dialog);
    size->setObjectName("readerFontSize");
    size->setRange(8, 72);
    size->setValue(settings.value("fontSize", 16).toInt());
    layout->addRow(tr("字号（px）"), size);
    auto *spacing = new QDoubleSpinBox(&dialog);
    spacing->setObjectName("readerLineHeight");
    spacing->setRange(1.0, 3.0);
    spacing->setSingleStep(0.05);
    spacing->setValue(settings.value("lineHeight", 1.75).toDouble());
    layout->addRow(tr("行距倍数"), spacing);
    auto *width = new QSpinBox(&dialog);
    width->setObjectName("readerContentWidth");
    width->setRange(0, 3000);
    width->setValue(settings.value("contentWidth", 0).toInt());
    layout->addRow(tr("最大正文宽度（px，0 为不限）"), width);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    setPrimaryButton(buttons->button(QDialogButtonBox::Ok));
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    settings.setValue("fontFamily", font->currentData());
    settings.setValue("fontSize", size->value());
    settings.setValue("lineHeight", spacing->value());
    settings.setValue("contentWidth", width->value());
    settings.sync();
    applyReaderSettings();
}

void MarkdownPreview::showHeadingNavigation() {
    if (headingDialog_) {
        headingDialog_->raise();
        headingDialog_->activateWindow();
        return;
    }
    if (renderedRevision_ != revision_) return;
    auto *dialog = new QDialog(this);
    headingDialog_ = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("readerHeadings");
    dialog->setWindowTitle(tr("跳转到标题"));
    dialog->resize(420, 360);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    auto *query = new QLineEdit(dialog);
    query->setObjectName("readerHeadingFilter");
    query->setPlaceholderText(tr("搜索标题"));
    layout->addWidget(query);
    auto *list = new QListWidget(dialog);
    list->setObjectName("readerHeadingList");
    layout->addWidget(list);
    auto *hint = new QLabel(tr("正在读取标题…"), dialog);
    hint->setProperty("dim", true);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto filter = [list](const QString &text) {
        QListWidgetItem *first = nullptr;
        for (int i = 0; i < list->count(); ++i) {
            auto *item = list->item(i);
            item->setHidden(!item->text().contains(text, Qt::CaseInsensitive));
            if (!item->isHidden() && !first) first = item;
        }
        list->setCurrentItem(first);
    };
    connect(query, &QLineEdit::textChanged, dialog, filter);
    const int generation = revision_;
    const QPointer<QDialog> guard(dialog);
    auto populate = [guard, list, hint, query, filter](const QVariant &value) {
        if (!guard || !guard->isVisible()) return;
        const auto headings = value.toList();
        for (int i = 0; i < headings.size(); ++i) {
            const auto heading = headings[i].toMap();
            auto *item = new QListWidgetItem(QString(qMax(0, heading.value("level").toInt() - 1) * 2, ' ') + heading.value("title").toString(), list);
            item->setData(Qt::UserRole, i);
        }
        hint->setText(headings.isEmpty() ? tr("当前笔记没有标题") : tr("输入关键词筛选，回车或双击跳转"));
        filter(query->text());
    };
    auto jump = [this, dialog, list, generation] {
        const auto *item = list->currentItem();
        if (!item || item->isHidden() || revision_ != generation) return;
        const int index = item->data(Qt::UserRole).toInt();
#ifdef QSNOTE_BUILD_PERF
        if (reader_) reader_->jumpToHeading(index);
#endif
        if (webView_) webView_->page()->runJavaScript(QStringLiteral("window.qsnotePreview.jumpToHeading(%1, %2)").arg(generation).arg(index));
        dialog->close();
        setFocus();
    };
    connect(query, &QLineEdit::returnPressed, dialog, jump);
    connect(list, &QListWidget::itemActivated, dialog, jump);
    auto *close = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    layout->addWidget(close);
    connect(close, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    dialog->show();
#ifdef QSNOTE_BUILD_PERF
    if (reader_) populate(reader_->headings());
#endif
    if (webView_) webView_->page()->runJavaScript("window.qsnotePreview.headings()", populate);
    query->setFocus();
}

void MarkdownPreview::showFind() {
    pendingFind_ = true;
    if (renderedRevision_ == revision_) loadFindText();
}

void MarkdownPreview::loadFindText() {
    const QPointer<MarkdownPreview> guard(this);
    auto present = [this, guard, generation = revision_](const QVariant &value) {
        if (!guard || generation != revision_ || !value.isValid() || !isVisible()) return;
        if (!findDialog_) {
            findCursor_ = QTextCursor(new QTextDocument(this));
            findDialog_ = new FindReplaceDialog(this, findCursor_, [this](int start, int end) {
#ifdef QSNOTE_BUILD_PERF
                if (reader_) return reader_->selectMatch(start, end);
#endif
                webView_->page()->runJavaScript(QStringLiteral("window.qsnotePreview.selectMatch(%1, %2, %3)").arg(revision_).arg(start).arg(end));
            });
        }
        const auto snapshot = value.toMap();
        const auto text = snapshot.value("text").toString();
        if (findCursor_.document()->toPlainText() != text) findCursor_.document()->setPlainText(text);
        findCursor_.setPosition(snapshot.value("start").toInt());
        findCursor_.setPosition(snapshot.value("end").toInt(), QTextCursor::KeepAnchor);
        if (pendingFind_) {
            pendingFind_ = false;
            findDialog_->present();
        }
    };
#ifdef QSNOTE_BUILD_PERF
    if (reader_) return present(reader_->findText());
#endif
    webView_->page()->runJavaScript("window.qsnotePreview.findText()", present);
}

void MarkdownPreview::setHeadingFoldingEnabled(bool enabled) {
    QSettings().setValue("reader/headingFolding", enabled);
#ifdef QSNOTE_BUILD_PERF
    if (reader_) reader_->setFolding(enabled);
#endif
    if (ready_) webView_->page()->runJavaScript(QStringLiteral("window.qsnotePreview.setHeadingFolding(%1)").arg(enabled ? "true" : "false"));
}

void MarkdownPreview::requestContextMenu(const QPoint &pos) {
    const QPoint globalPos = webView_->mapToGlobal(pos);
    const QPointer<MarkdownPreview> guard(this);
    // Diagrams render as inline SVG, which the standard menu cannot copy. Hit-test the
    // page first; runJavaScript is asynchronous, so the menu is shown from its callback.
    webView_->page()->runJavaScript(QStringLiteral("window.qsnotePreview.diagramIdAt(%1,%2)").arg(pos.x()).arg(pos.y()),
                          [this, guard, globalPos](const QVariant &value) {
        if (!guard) return;
        showContextMenu(globalPos, value.toString());
    });
}

void MarkdownPreview::showContextMenu(const QPoint &globalPos, const QString &diagramId) {
    QScopedPointer<QMenu> menu;
#ifdef QSNOTE_BUILD_PERF
    if (reader_) menu.reset(reader_->createStandardContextMenu());
#endif
    if (webView_) menu.reset(webView_->createStandardContextMenu());
    removePageItems(menu.data());
    if (!diagramId.isEmpty()) {
        QAction *first = menu->actions().isEmpty() ? nullptr : menu->actions().constFirst();
        auto *copy = new QAction(tr("复制图片"), menu.data());
        // Defer until after menu->exec(): running the capture (and especially a modal
        // save dialog) from the action slot while the menu still holds the X11 grab
        // crashes Qt when the menu processes the next mouse event.
        connect(copy, &QAction::triggered, this, [this, diagramId] {
            QTimer::singleShot(0, this, [this, diagramId] { captureDiagram(diagramId, Capture::Clipboard); });
        });
        menu->insertAction(first, copy);
        auto *save = new QAction(tr("保存图片…"), menu.data());
        connect(save, &QAction::triggered, this, [this, diagramId] {
            QTimer::singleShot(0, this, [this, diagramId] { saveDiagram(diagramId); });
        });
        menu->insertAction(first, save);
        menu->insertSeparator(first);
    }
    menu->addSeparator();
    menu->addAction(tr("查找阅读内容…"), this, &MarkdownPreview::showFind);
    auto *headings = menu->addAction(tr("跳转到标题…"), this, &MarkdownPreview::showHeadingNavigation);
    headings->setShortcut(QKeySequence("Ctrl+G"));
    headings->setEnabled(renderedRevision_ == revision_);
    menu->addAction(tr("阅读设置…"), this, &MarkdownPreview::showSettings);
    auto *fold = menu->addAction(tr("标题折叠"));
    fold->setCheckable(true);
    fold->setChecked(QSettings().value("reader/headingFolding", false).toBool());
    connect(fold, &QAction::triggered, this, &MarkdownPreview::setHeadingFoldingEnabled);
    if (fold->isChecked()) {
        auto expand = [this](bool expanded) {
#ifdef QSNOTE_BUILD_PERF
            if (reader_) reader_->expandAll(expanded);
#endif
            if (webView_) webView_->page()->runJavaScript(expanded ? "window.qsnotePreview.expandAll()" : "window.qsnotePreview.expandAll(false)");
        };
        menu->addAction(tr("展开所有章节"), this, [expand] { expand(true); });
        menu->addAction(tr("折叠所有章节"), this, [expand] { expand(false); });
    }
    menu->exec(globalPos);
}

void MarkdownPreview::saveDiagram(const QString &diagramId) {
    const auto path = QFileDialog::getSaveFileName(this, tr("保存图片"), diagramId + ".png", tr("PNG 图片 (*.png)"));
    if (path.isEmpty()) return;
    captureDiagram(diagramId, Capture::File, path);
}

void MarkdownPreview::captureDiagram(const QString &diagramId, Capture mode, const QString &path) {
#ifdef QSNOTE_BUILD_PERF
    if (reader_) {
        const QByteArray png = reader_->diagramPng(diagramId);
        if (png.isEmpty()) return;
        if (mode == Capture::File) {
            QFile file(path);
            if (file.open(QIODevice::WriteOnly)) file.write(png);
            return;
        }
        QImage image;
        if (image.loadFromData(png, "PNG")) QApplication::clipboard()->setImage(image);
        return;
    }
#endif
    capture_ = mode;
    capturePath_ = path;
    const int requestId = ++captureId_;
    webView_->page()->runJavaScript(QStringLiteral("window.qsnotePreview.renderDiagram(%1,\"%2\")").arg(requestId).arg(diagramId));
}

void MarkdownPreview::hideEvent(QHideEvent *event) {
    pendingFind_ = false;
    if (findDialog_) {
        findDialog_->close();
        findCursor_.document()->clear();
    }
    if (headingDialog_) headingDialog_->close();
    QWidget::hideEvent(event);
}

void MarkdownPreview::setMarkdown(const QString &markdown, const QString &documentId, const QString &directory, const QString &notebookRoot) {
    const auto baseUrl = directory.isEmpty() ? QString() : QUrl::fromLocalFile(directory + '/').toString(QUrl::FullyEncoded);
    if (!pyplotCancelled_ && loading_ && markdown == markdown_ && documentId == documentId_ && baseUrl == baseUrl_ && notebookRoot == notebookRoot_) return;
    if (headingDialog_) headingDialog_->close();
    const bool reset = documentId != documentId_ || baseUrl != baseUrl_ || notebookRoot != notebookRoot_;
    if (reset) {
        pendingLine_ = -1;
        pendingAnchor_.clear();
    }
    markdown_ = markdown;
    documentId_ = documentId;
    baseUrl_ = baseUrl;
    directory_ = directory;
    notebookRoot_ = notebookRoot;
    pyplotCancelled_ = false;
    ++revision_;
    bridge_->setPyplotContext(notebookRoot_, directory_, revision_);
    if (findDialog_) findCursor_.document()->clear();
#ifdef QSNOTE_BUILD_PERF
    // Do not send unsupported formulas, diagrams, or disabled pyplot blocks through the native test renderer.
    if (reader_) {
        const auto article = parseArticleMarkdown(markdown_);
        const bool hasPyplot = std::any_of(article.nodes.cbegin(), article.nodes.cend(),
                                           [](const ArticleNode &node) { return node.isPyplot(); });
        const bool allowGraphviz = !DiagramRuntime::graphviz().isEmpty();
        const bool nativeOk = canRenderArticle(markdown_, article, true, true, allowGraphviz, true, true, true, true, true, true, true)
            && std::all_of(article.nodes.cbegin(), article.nodes.cend(), [](const ArticleNode &node) {
                if (node.isMermaid())
                    return MermaidFlowRenderer(node.text, MermaidFlowRenderer::Target::Reading).isValid()
                        || MermaidSequenceRenderer(node.text, MermaidSequenceRenderer::Target::Reading).isValid()
                        || MermaidClassRenderer(node.text, MermaidClassRenderer::Target::Reading).isValid()
                        || MermaidGanttRenderer(node.text, MermaidGanttRenderer::Target::Reading).isValid()
                        || MermaidPieRenderer(node.text, MermaidPieRenderer::Target::Reading).isValid()
                        || MermaidXYChartRenderer(node.text, MermaidXYChartRenderer::Target::Reading).isValid();
                return !node.isMarkmap() || MarkmapRenderer(node.text).supportsInteraction();
            })
            && (!hasPyplot || PyplotEnvironment::executionError(notebookRoot_, directory_).isEmpty());
        if (!nativeOk) fallbackToWebView();
    }
    if (reader_) {
        loading_ = true;
        reader_->setSource(markdown_, directory_, reset, revision_, notebookRoot_);
        return;
    }
#endif
    if (!loading_) {
        loading_ = true;
        webView_->load(QUrl("qrc:/web/preview.html"));
    } else if (ready_) {
        emit bridge_->documentChanged(markdown_, revision_, reset, baseUrl_);
    }
}

void MarkdownPreview::scrollToAnchor(const QString &anchor) {
    pendingAnchor_ = anchor;
    if (anchor.isEmpty() || renderedRevision_ != revision_) return;
#ifdef QSNOTE_BUILD_PERF
    if (reader_) {
        reader_->jumpToAnchor(anchor);
        pendingAnchor_.clear();
        return;
    }
#endif
    const auto arguments = QJsonDocument(QJsonArray{revision_, anchor}).toJson(QJsonDocument::Compact);
    webView_->page()->runJavaScript("window.qsnotePreview.jumpToAnchor(..." + QString::fromUtf8(arguments) + ")");
    pendingAnchor_.clear();
}

void MarkdownPreview::scrollToLine(int line, bool center) {
#ifdef QSNOTE_BUILD_PERF
    if (reader_ && loading_) {
        if (reader_->isRendering()) {
            pendingLine_ = qMax(0, line);
            pendingLineCentered_ = center;
        } else {
            reader_->scrollToLine(line, center);
        }
        return;
    }
#endif
    if (ready_) emit bridge_->scrollRequested(revision_, qMax(0, line), center);
    else {
        pendingLine_ = qMax(0, line);
        pendingLineCentered_ = center;
    }
}

bool MarkdownPreview::querySyncLine(bool onlyIfUserScrolled, const std::function<void(int)> &callback) {
#ifdef QSNOTE_BUILD_PERF
    if (reader_ && loading_) {
        const int line = reader_->isRendering()
            ? (onlyIfUserScrolled ? -1 : pendingLine_)
            : reader_->syncLine(onlyIfUserScrolled);
        QTimer::singleShot(0, this, [callback, line] { callback(line); });
        return true;
    }
#endif
    if (!ready_) return false;
    const int requestId = ++syncLineRequestId_;
    syncLineCallbacks_.insert(requestId, callback);
    emit bridge_->syncLineRequested(requestId, revision_, onlyIfUserScrolled);
    return true;
}

void MarkdownPreview::invalidatePyplot() {
    if (pyplotCancelled_) return;
    ++revision_;
    bridge_->setPyplotContext(notebookRoot_, directory_, revision_);
#ifdef QSNOTE_BUILD_PERF
    if (reader_) {
        if (!loading_) return;
        const auto article = parseArticleMarkdown(markdown_);
        const bool hasPyplot = std::any_of(article.nodes.cbegin(), article.nodes.cend(),
                                           [](const ArticleNode &node) { return node.isPyplot(); });
        if (hasPyplot && !PyplotEnvironment::executionError(notebookRoot_, directory_).isEmpty()) {
            fallbackToWebView();
            loading_ = true;
            webView_->load(QUrl("qrc:/web/preview.html"));
            return;
        }
        reader_->setSource(markdown_, directory_, false, revision_, notebookRoot_);
        return;
    }
#endif
    if (ready_) emit bridge_->documentChanged(markdown_, revision_, false, baseUrl_);
}

void MarkdownPreview::cancelPyplot() {
    pyplotCancelled_ = true;
    ++revision_;
    bridge_->setPyplotContext({}, {}, revision_);
#ifdef QSNOTE_BUILD_PERF
    if (reader_) reader_->cancelGraphics();
#endif
}
