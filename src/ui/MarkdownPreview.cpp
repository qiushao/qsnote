#include "MarkdownPreview.h"
#include "FindReplaceDialog.h"
#include "ReadingView.h"
#include "Theme.h"
#include "UiStyle.h"
#include "core/ArticleParser.h"
#include "core/PyplotRenderer.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QImage>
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

MarkdownPreview::MarkdownPreview(QWidget *parent) : QWidget(parent) {
    connect(&PyplotEnvironment::instance(), &PyplotEnvironment::changed, this, &MarkdownPreview::invalidatePyplot);
    setObjectName("preview");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *headings = new QShortcut(QKeySequence("Ctrl+G"), this);
    headings->setContext(Qt::WidgetWithChildrenShortcut);
    connect(headings, &QShortcut::activated, this, &MarkdownPreview::showHeadingNavigation);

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
    connect(reader_, &ReadingView::localLinkActivated, this, &MarkdownPreview::localLinkActivated);
    connect(reader_, &ReadingView::taskToggled, this, &MarkdownPreview::taskToggled);
    connect(reader_, &ReadingView::sourceLineChanged, this, [this](int line) {
        if (line >= 0) lastLine_ = line;
        emit sourceLineChanged(line);
    });
    reader_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(reader_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showContextMenu(reader_->viewport()->mapToGlobal(pos), reader_->diagramIdAt(pos));
    });
    setFocusProxy(reader_);
    setFocusPolicy(reader_->focusPolicy());
}

void MarkdownPreview::applyReaderSettings() {
    if (reader_) reader_->applyReaderSettings();
}

QVariantList MarkdownPreview::headings() const {
    return reader_ ? reader_->headings() : QVariantList{};
}

void MarkdownPreview::showSettings() {
    QDialog dialog(this);
    dialog.setObjectName("readerSettings");
    dialog.setWindowTitle(tr("阅读设置（所有笔记）"));
    dialog.setMinimumWidth(440);
    auto *layout = new QFormLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setHorizontalSpacing(18);
    layout->setVerticalSpacing(12);
    layout->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    QSettings settings;
    settings.beginGroup("reader");
    auto *font = new QComboBox(&dialog);
    font->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    font->setMinimumContentsLength(16);
    font->setObjectName("readerFont");
    font->addItem(tr("系统默认"), QString());
    for (const auto &family : QFontDatabase::families()) font->addItem(family, family);
    font->setCurrentIndex(qMax(0, font->findData(settings.value("fontFamily", QString()))));
    layout->addRow(tr("字体"), font);
    auto *size = new QSpinBox(&dialog);
    size->setObjectName("readerFontSize");
    size->setRange(8, 72);
    size->setMaximumWidth(140);
    size->setValue(settings.value("fontSize", 16).toInt());
    layout->addRow(tr("字号（px）"), size);
    auto *spacing = new QDoubleSpinBox(&dialog);
    spacing->setObjectName("readerLineHeight");
    spacing->setRange(1.0, 3.0);
    spacing->setSingleStep(0.05);
    spacing->setMaximumWidth(140);
    spacing->setValue(settings.value("lineHeight", 1.75).toDouble());
    layout->addRow(tr("行距倍数"), spacing);
    auto *width = new QSpinBox(&dialog);
    width->setObjectName("readerContentWidth");
    width->setRange(0, 3000);
    width->setMaximumWidth(140);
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
    query->setClearButtonEnabled(true);
    Theme::addLeadingIcon(query, QStringLiteral("search"));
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
    const auto headings = reader_->headings();
    for (int i = 0; i < headings.size(); ++i) {
        const auto heading = headings[i].toMap();
        auto *item = new QListWidgetItem(QString(qMax(0, heading.value("level").toInt() - 1) * 2, ' ') + heading.value("title").toString(), list);
        item->setData(Qt::UserRole, i);
    }
    hint->setText(headings.isEmpty() ? tr("当前笔记没有标题") : tr("输入关键词筛选，回车或双击跳转"));
    filter(query->text());
    auto jump = [this, dialog, list, generation] {
        const auto *item = list->currentItem();
        if (!item || item->isHidden() || revision_ != generation) return;
        reader_->jumpToHeading(item->data(Qt::UserRole).toInt());
        dialog->close();
        setFocus();
    };
    connect(query, &QLineEdit::returnPressed, dialog, jump);
    connect(list, &QListWidget::itemActivated, dialog, jump);
    auto *close = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    layout->addWidget(close);
    connect(close, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    dialog->show();
    query->setFocus();
}

void MarkdownPreview::showFind() {
    pendingFind_ = true;
    if (renderedRevision_ == revision_) loadFindText();
}

void MarkdownPreview::loadFindText() {
    if (!isVisible()) return;
    const auto snapshot = reader_->findText();
    if (!findDialog_) {
        findCursor_ = QTextCursor(new QTextDocument(this));
        findDialog_ = new FindReplaceDialog(this, findCursor_, [this](int start, int end) {
            reader_->selectMatch(start, end);
        });
    }
    const auto text = snapshot.value("text").toString();
    if (findCursor_.document()->toPlainText() != text) findCursor_.document()->setPlainText(text);
    findCursor_.setPosition(snapshot.value("start").toInt());
    findCursor_.setPosition(snapshot.value("end").toInt(), QTextCursor::KeepAnchor);
    if (pendingFind_) {
        pendingFind_ = false;
        findDialog_->present();
    }
}

void MarkdownPreview::setHeadingFoldingEnabled(bool enabled) {
    QSettings().setValue("reader/headingFolding", enabled);
    reader_->setFolding(enabled);
}

void MarkdownPreview::showContextMenu(const QPoint &globalPos, const QString &diagramId) {
    QScopedPointer<QMenu> menu(reader_->createStandardContextMenu());
    if (!menu) return;
    if (!diagramId.isEmpty()) {
        QAction *first = menu->actions().isEmpty() ? nullptr : menu->actions().constFirst();
        auto *copy = new QAction(tr("复制图片"), menu.data());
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
        menu->addAction(tr("展开所有章节"), this, [this] { reader_->expandAll(true); });
        menu->addAction(tr("折叠所有章节"), this, [this] { reader_->expandAll(false); });
    }
    menu->exec(globalPos);
}

void MarkdownPreview::saveDiagram(const QString &diagramId) {
    const auto path = QFileDialog::getSaveFileName(this, tr("保存图片"), diagramId + ".png", tr("PNG 图片 (*.png)"));
    if (path.isEmpty()) return;
    captureDiagram(diagramId, Capture::File, path);
}

void MarkdownPreview::captureDiagram(const QString &diagramId, Capture mode, const QString &path) {
    const QByteArray png = reader_->diagramPng(diagramId);
    if (png.isEmpty()) return;
    if (mode == Capture::File) {
        QFile file(path);
        if (file.open(QIODevice::WriteOnly)) file.write(png);
        return;
    }
    QImage image;
    if (image.loadFromData(png, "PNG")) QApplication::clipboard()->setImage(image);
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
        lastLine_ = 0;
        pendingAnchor_.clear();
    }
    markdown_ = markdown;
    documentId_ = documentId;
    baseUrl_ = baseUrl;
    directory_ = directory;
    notebookRoot_ = notebookRoot;
    pyplotCancelled_ = false;
    ++revision_;
    if (findDialog_) findCursor_.document()->clear();
    const auto article = parseArticleMarkdown(markdown_);
    loading_ = true;
    reader_->setSource(markdown_, directory_, reset, revision_, notebookRoot_, &article);
}

void MarkdownPreview::scrollToAnchor(const QString &anchor) {
    pendingAnchor_ = anchor;
    if (anchor.isEmpty() || renderedRevision_ != revision_) return;
    reader_->jumpToAnchor(anchor);
    pendingAnchor_.clear();
}

void MarkdownPreview::scrollToLine(int line, bool center) {
    lastLine_ = qMax(0, line);
    if (loading_) {
        if (reader_->isRendering()) {
            pendingLine_ = lastLine_;
            pendingLineCentered_ = center;
        } else {
            reader_->scrollToLine(line, center);
        }
    } else {
        pendingLine_ = lastLine_;
        pendingLineCentered_ = center;
    }
}

bool MarkdownPreview::querySyncLine(bool onlyIfUserScrolled, const std::function<void(int)> &callback) {
    if (!loading_) return false;
    const int line = reader_->isRendering()
        ? (onlyIfUserScrolled ? -1 : pendingLine_)
        : reader_->syncLine(onlyIfUserScrolled);
    QTimer::singleShot(0, this, [callback, line] { callback(line); });
    return true;
}

void MarkdownPreview::invalidatePyplot() {
    if (pyplotCancelled_ || !loading_) return;
    ++revision_;
    const auto article = parseArticleMarkdown(markdown_);
    reader_->setSource(markdown_, directory_, false, revision_, notebookRoot_, &article);
}

void MarkdownPreview::cancelPyplot() {
    pyplotCancelled_ = true;
    ++revision_;
    reader_->cancelGraphics();
}
