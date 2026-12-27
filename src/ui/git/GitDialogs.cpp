#include "GitDialogs.h"
#include "GitDiffView.h"
#include "HistoryFileDelegate.h"
#include "ui/Theme.h"
#include "ui/UiStyle.h"
#include <QFrame>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <utility>

namespace {
constexpr auto gitWindowFlags = Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                                Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint;
constexpr auto logFormat = "--pretty=format:%H%x1f%h%x1f%an%x1f%ai%x1f%s%x1f%b%x00";

QVBoxLayout *dialogBody(QDialog *dialog) {
    dialog->setProperty("gitWindow", true);
    auto *outer = column(dialog);
    auto *body = new QVBoxLayout;
    body->setContentsMargins(12, 12, 12, 12);
    body->setSpacing(12);
    outer->addLayout(body, 1);
    return body;
}

QHBoxLayout *dialogFooter(QDialog *dialog) {
    auto *bar = new QFrame(dialog);
    bar->setObjectName("dialogFooter");
    dialog->layout()->addWidget(bar);
    return row(bar, 20, 10, 8);
}

void addCloseFooter(QDialog *dialog, const QString &text) {
    auto *footer = dialogFooter(dialog);
    footer->addStretch();
    auto *closeButton = new QPushButton(text, dialog);
    closeButton->setAutoDefault(false);
    closeButton->setCursor(Qt::PointingHandCursor);
    QObject::connect(closeButton, &QPushButton::clicked, dialog, &QDialog::accept);
    footer->addWidget(closeButton);
}

void showInfoBox(QWidget *parent, const QString &title, const QString &message, bool error) {
    auto *box = new QMessageBox(error ? QMessageBox::Warning : QMessageBox::Information, title, {},
                                QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::PlainText);
    box->setText(message);
    box->open();
}

QString formatCommitSummaryHeader(const GitCommitInfo &commit) {
    QString text = QStringLiteral("%1 · %2 · %3\n%4")
                           .arg(commit.shortHash, commit.author, commit.date, commit.subject);
    if (!commit.body.isEmpty()) {
        text += QStringLiteral("\n\n") + commit.body;
    }
    return text;
}

QString formatFileListLabel(const QString &badge, const QString &path, const QString &originalPath) {
    const QString prefix = badge.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(badge);
    if (!originalPath.isEmpty()) {
        return QStringLiteral("%1%2 -> %3").arg(prefix, originalPath, path);
    }
    return prefix + path;
}

} // namespace

GitDiffDialog::GitDiffDialog(QWidget *parent) : QDialog(parent, gitWindowFlags), view_(new GitDiffView(this)) {
    setProperty("gitWindow", true);
    setAttribute(Qt::WA_DeleteOnClose);
    resize(1080, 680);
    view_->setLoading();
}

GitDiffDialog::GitDiffDialog(QWidget *parent, const QString &root, const QString &path,
                             const QString &commit, const QString &unsaved) : GitDiffDialog(parent) {
    setWindowTitle(commit.isEmpty() ? tr("Git 差异 - %1").arg(path) : tr("Git 差异 - %1 (%2)").arg(path, commit.left(7)));
    dialogBody(this)->addWidget(view_, 1);
    addCloseFooter(this, tr("关闭"));
    if (!commit.isEmpty()) {
        loadCommitFile(root, path, commit);
        return;
    }
    const auto display = [this](const GitDiffDocument &doc, const QString &error) {
        if (error.isEmpty()) view_->setDocument(doc);
        else view_->setMessage(error);
    };
    if (!unsaved.isNull()) {
        GitClient::fetchEditorDiff(this, root, path, unsaved, display);
    } else {
        GitClient::run(this, root, {"status", "--porcelain", "-z", "-uall", "--", path},
                       [this, root, display](const QByteArray &data, const QString &error) {
            const auto entries = GitClient::parseStatusPorcelainZ(data);
            if (entries.isEmpty()) view_->setMessage(error.isEmpty() ? tr("无差异。") : error);
            else GitClient::fetchFileDiffAgainstHead(this, root, entries.first(), display);
        });
    }
}

void GitDiffDialog::loadCommitFile(const QString &root, const QString &path, const QString &commit) {
    view_->setLoading();
    GitClient::run(this, root, {"show", "--no-ext-diff", "--no-color", "--format=", "-U20", commit, "--", path},
                   [this, token = ++request_, commit, path](const QByteArray &data, const QString &error) {
        if (token != request_) return;
        const auto hash = commit.left(7);
        if (error.isEmpty()) view_->setDocument(GitClient::parseUnifiedDiff(data, hash + "~1: " + path, hash + ": " + path, path));
        else view_->setMessage(error);
    });
}

void GitDiffDialog::openCommit(QWidget *parent, const QString &root, const QString &path, const QString &commit) {
    auto *dialog = new GitDiffDialog(parent);
    dialog->setWindowTitle(tr("Git 提交 - %1").arg(commit.left(7)));
    auto *body = dialogBody(dialog);
    auto *header = new QLabel(tr("正在加载提交 %1…").arg(commit.left(7)), dialog);
    header->setProperty("commitSummary", true);
    header->setTextFormat(Qt::PlainText);
    header->setWordWrap(true);
    header->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body->addWidget(header);
    auto *splitter = new QSplitter(Qt::Horizontal, dialog);
    splitter->setHandleWidth(3);
    auto *files = new QListWidget(splitter);
    files->setMinimumWidth(220);
    splitter->addWidget(dialog->view_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({260, 800});
    body->addWidget(splitter, 1);
    addCloseFooter(dialog, tr("关闭"));
    dialog->show();

    GitClient::run(dialog, root, {"log", "-1", "--no-color", logFormat, "--name-status", "-z", commit, "--"},
                   [dialog, header, files, root, path, commit](const QByteArray &data, const QString &error) {
        const auto entries = GitClient::parseLogOutput(data, false);
        if (entries.isEmpty()) {
            header->clear();
            header->hide();
            dialog->view_->setMessage(error.isEmpty() ? tr("无法加载提交详情。") : error);
            return;
        }
        const auto &entry = entries.first();
        header->setText(formatCommitSummaryHeader(entry.commit));
        if (entry.files.isEmpty()) {
            dialog->view_->setMessage(tr("此次提交没有文件变更。"));
            return;
        }
        int selected = 0;
        for (const auto &file : entry.files) {
            if (file.path == path) selected = files->count();
            auto *item = new QListWidgetItem(formatFileListLabel(file.status, file.path, file.originalPath), files);
            item->setToolTip(file.path);
            item->setData(Qt::UserRole, file.path);
        }
        connect(files, &QListWidget::currentItemChanged, dialog, [dialog, root, commit](QListWidgetItem *item) {
            if (item) dialog->loadCommitFile(root, item->data(Qt::UserRole).toString(), commit);
        });
        files->setCurrentRow(selected);
    });
}

GitHistoryDialog::GitHistoryDialog(QWidget *parent, QString root, QString path, int firstLine, int lastLine)
    : QDialog(parent, gitWindowFlags), repoRoot_(std::move(root)), relativePath_(std::move(path)),
      selectionMode_(firstLine > 0), selectionStart_(firstLine), selectionEnd_(lastLine) {
    setAttribute(Qt::WA_DeleteOnClose);
    resize(1120, 720);
    setWindowTitle(selectionMode_ ? tr("Git 选区历史 - %1（第 %2-%3 行）").arg(relativePath_).arg(firstLine).arg(lastLine)
                                  : tr("Git 历史记录 - %1").arg(relativePath_.isEmpty() ? repoRoot_ : relativePath_));

    auto *body = dialogBody(this);

    auto *topBar = new QHBoxLayout;
    topBar->setContentsMargins(0, 0, 0, 0);
    topBar->setSpacing(8);
    filterEdit_ = new QLineEdit(this);
    filterEdit_->setPlaceholderText(tr("按哈希、作者、提交说明或路径筛选…"));
    filterEdit_->setClearButtonEnabled(true);
    Theme::addLeadingIcon(filterEdit_, QStringLiteral("search"));
    topBar->addWidget(filterEdit_, 1);
    auto *refreshButton = new QPushButton(tr("刷新"), this);
    refreshButton->setAutoDefault(false);
    refreshButton->setCursor(Qt::PointingHandCursor);
    topBar->addWidget(refreshButton);
    body->addLayout(topBar);

    auto *vSplitter = new QSplitter(Qt::Vertical, this);
    vSplitter->setHandleWidth(3);
    commitTree_ = new QTreeWidget(this);
    commitTree_->setRootIsDecorated(false);
    commitTree_->setAlternatingRowColors(true);
    commitTree_->setUniformRowHeights(true);
    commitTree_->setColumnCount(4);
    commitTree_->setHeaderLabels({tr("提交"), tr("提交说明"), tr("作者"), tr("日期")});
    commitTree_->header()->setStretchLastSection(false);
    commitTree_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    commitTree_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    commitTree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    commitTree_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    vSplitter->addWidget(commitTree_);

    auto *detailContainer = new QWidget(this);
    auto *detailLayout = new QVBoxLayout(detailContainer);
    detailLayout->setContentsMargins(0, 6, 0, 0);
    detailLayout->setSpacing(6);
    commitDetails_ = new QLabel(detailContainer);
    commitDetails_->setProperty("commitSummary", true);
    commitDetails_->setTextFormat(Qt::PlainText);
    commitDetails_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    commitDetails_->setWordWrap(true);
    commitDetails_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    commitDetails_->hide();
    detailLayout->addWidget(commitDetails_);

    if (!selectionMode_) {
        filesHeader_ = new QLabel(detailContainer);
        filesHeader_->setObjectName("sectionTitle");
        filesHeader_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        filesHeader_->setWordWrap(true);
        detailLayout->addWidget(filesHeader_);

        fileList_ = new QListWidget(detailContainer);
        fileList_->setItemDelegate(new HistoryFileDelegate(fileList_, filterEdit_, currentCommitFiles_));
        detailLayout->addWidget(fileList_, 1);

        connect(fileList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
            const auto &file = currentCommitFiles_.at(fileList_->row(item));
            const auto hash = entries_.at(commitTree_->currentItem()->data(0, Qt::UserRole).toInt()).commit.hash;
            (new GitDiffDialog(this, repoRoot_, file.path, hash))->show();
        });
    } else {
        diffView_ = new GitDiffView(detailContainer);
        detailLayout->addWidget(diffView_, 1);
    }
    vSplitter->addWidget(detailContainer);
    vSplitter->setStretchFactor(0, 2);
    vSplitter->setStretchFactor(1, 3);
    vSplitter->setSizes({300, 360});
    body->addWidget(vSplitter, 1);

    addCloseFooter(this, tr("关闭"));

    connect(filterEdit_, &QLineEdit::textChanged, this, [this] {
        applyFilter();
        if (!filterEdit_->text().trimmed().isEmpty()) loadNextPage();
    });
    auto *scroll = commitTree_->verticalScrollBar();
    connect(scroll, &QScrollBar::valueChanged, this, [this, scroll] {
        if (scroll->maximum() - scroll->value() <= scroll->pageStep()) loadNextPage();
    }, Qt::QueuedConnection);
    connect(commitTree_, &QTreeWidget::currentItemChanged, this, &GitHistoryDialog::onCommitSelected);
    connect(refreshButton, &QPushButton::clicked, this, &GitHistoryDialog::loadCommits);
    loadCommits();
}

void GitHistoryDialog::showStatusMessage(const QString &message) {
    commitDetails_->clear();
    commitDetails_->hide();
    if (selectionMode_) {
        diffView_->setMessage(message);
    } else {
        filesHeader_->setText(message);
        fileList_->clear();
    }
}

void GitHistoryDialog::loadCommits() {
    const auto token = ++historyRequestToken_;
    revision_.clear();
    loadingPage_ = false;
    commitTree_->clear();
    entries_.clear();
    showStatusMessage(selectionMode_ ? tr("正在加载选区历史记录…") : tr("正在加载历史记录…"));
    // Keep page offsets stable if a new commit arrives while the dialog is open.
    GitClient::run(this, repoRoot_, {"rev-parse", "--verify", "HEAD"}, [this, token](const QByteArray &data, const QString &error) {
        if (token != historyRequestToken_) return;
        if (!error.isEmpty()) {
            showStatusMessage(error.contains("Needed a single revision") ? tr("未找到提交历史。") : error);
            return;
        }
        revision_ = QString::fromLatin1(data.trimmed());
        loadNextPage();
    });
}

void GitHistoryDialog::loadNextPage() {
    if (loadingPage_ || revision_.isEmpty()) return;
    loadingPage_ = true;
    const int firstRow = commitTree_->topLevelItemCount();
    constexpr int pageSize = 100;
    QStringList args{"log", "--no-color", "--no-ext-diff", logFormat, "-z",
                     "--skip=" + QString::number(firstRow), "--max-count=" + QString::number(pageSize)};
    if (selectionMode_) {
        args << "-L" << QString("%1,%2:%3").arg(selectionStart_).arg(selectionEnd_).arg(relativePath_) << revision_;
    } else {
        args << "--full-diff" << "--name-status" << revision_ << "--";
        if (!relativePath_.isEmpty()) args << relativePath_;
    }
    GitClient::run(this, repoRoot_, args, [this, firstRow, token = historyRequestToken_](const QByteArray &data, const QString &error) {
        if (token != historyRequestToken_) return;
        loadingPage_ = false;
        if (!error.isEmpty()) {
            showStatusMessage(error);
            return;
        }
        const auto page = GitClient::parseLogOutput(data, selectionMode_);
        if (page.size() < pageSize) revision_.clear();
        if (page.isEmpty() && firstRow == 0) {
            showStatusMessage(selectionMode_ ? tr("未找到所选行的历史记录。") : tr("未找到提交历史。"));
            return;
        }
        entries_.append(page);
        for (int i = firstRow; i < entries_.size(); ++i) {
            const auto &commit = entries_.at(i).commit;
            auto *item = new QTreeWidgetItem(commitTree_, {commit.shortHash, commit.subject, commit.author, commit.date});
            item->setData(0, Qt::UserRole, i);
        }
        applyFilter(firstRow);
        if (!filterEdit_->text().trimmed().isEmpty()) loadNextPage();
    });
}

void GitHistoryDialog::applyFilter(int firstRow) {
    const QString query = filterEdit_->text().trimmed();
    QTreeWidgetItem *firstMatch = nullptr;
    for (int i = firstRow; i < commitTree_->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = commitTree_->topLevelItem(i);
        const bool match = query.isEmpty() ||
                           item->text(0).contains(query, Qt::CaseInsensitive) ||
                           item->text(1).contains(query, Qt::CaseInsensitive) ||
                           item->text(2).contains(query, Qt::CaseInsensitive) ||
                           item->text(3).contains(query, Qt::CaseInsensitive) ||
                           HistoryFileDelegate::matches(entries_.at(i).files, query);
        item->setHidden(!match);
        if (match && firstMatch == nullptr) {
            firstMatch = item;
        }
    }
    if (firstMatch && (!commitTree_->currentItem() || commitTree_->currentItem()->isHidden())) {
        commitTree_->setCurrentItem(firstMatch);
    } else if (firstRow == 0 && firstMatch == nullptr && commitTree_->topLevelItemCount() > 0) {
        commitTree_->setCurrentItem(nullptr);
        showStatusMessage(tr("未找到提交历史。"));
    }
}

void GitHistoryDialog::onCommitSelected() {
    QTreeWidgetItem *item = commitTree_->currentItem();
    if (item == nullptr) {
        return;
    }
    const int idx = item->data(0, Qt::UserRole).toInt();
    if (idx < 0 || idx >= entries_.size()) {
        return;
    }
    const auto &entry = entries_.at(idx);
    const auto &commit = entry.commit;
    commitDetails_->setText(formatCommitSummaryHeader(commit));
    commitDetails_->show();
    if (selectionMode_) {
        const QString leftTitle = QStringLiteral("%1~1: %2").arg(commit.shortHash, relativePath_);
        const QString rightTitle = QStringLiteral("%1: %2").arg(commit.shortHash, relativePath_);
        diffView_->setDocument(
                GitClient::parseUnifiedDiff(entry.unifiedDiff, leftTitle, rightTitle, relativePath_));
        return;
    }

    fileList_->clear();
    currentCommitFiles_ = entry.files;
    for (const auto &file : std::as_const(currentCommitFiles_)) {
        auto *fileItem = new QListWidgetItem(formatFileListLabel(file.status, file.path, file.originalPath), fileList_);
        fileItem->setToolTip(file.path);
    }
    filesHeader_->setText(currentCommitFiles_.isEmpty() ? tr("此次提交没有文件变更。")
        : tr("更改的文件（%1）— 双击查看差异").arg(currentCommitFiles_.size()));
}

GitCommitDialog::GitCommitDialog(QWidget *parent, QString root, QStringList preselectPrefixes)
    : QDialog(parent, gitWindowFlags), repoRoot_(std::move(root)), preselectPrefixes_(std::move(preselectPrefixes)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Git 提交 - %1").arg(repoRoot_));
    resize(1080, 680);

    auto *body = dialogBody(this);
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setHandleWidth(3);

    auto *leftPanel = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 6, 0);
    leftLayout->setSpacing(6);

    auto *selectBar = new QHBoxLayout;
    selectBar->setContentsMargins(0, 0, 0, 0);
    selectBar->setSpacing(6);
    auto *selectAllButton = new QPushButton(tr("全选"), leftPanel);
    selectAllButton->setAutoDefault(false);
    selectAllButton->setCursor(Qt::PointingHandCursor);
    auto *selectNoneButton = new QPushButton(tr("全不选"), leftPanel);
    selectNoneButton->setAutoDefault(false);
    selectNoneButton->setCursor(Qt::PointingHandCursor);
    refreshButton_ = new QPushButton(tr("刷新"), leftPanel);
    refreshButton_->setAutoDefault(false);
    refreshButton_->setCursor(Qt::PointingHandCursor);
    selectBar->addWidget(selectAllButton);
    selectBar->addWidget(selectNoneButton);
    selectBar->addStretch();
    selectBar->addWidget(refreshButton_);
    leftLayout->addLayout(selectBar);

    fileList_ = new QListWidget(leftPanel);
    fileList_->setMinimumWidth(260);
    leftLayout->addWidget(fileList_, 1);

    diffView_ = new GitDiffView(this);
    auto *rightPanel = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(6, 0, 0, 0);
    rightLayout->setSpacing(0);
    rightLayout->addWidget(diffView_);
    splitter->addWidget(leftPanel);
    splitter->addWidget(rightPanel);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({320, 740});
    body->addWidget(splitter, 1);

    auto *messageLabel = new QLabel(tr("提交说明："), this);
    messageLabel->setObjectName("sectionTitle");
    body->addWidget(messageLabel);
    messageEdit_ = new QPlainTextEdit(this);
    messageEdit_->setPlaceholderText(tr("请输入提交说明…"));
    messageEdit_->setFixedHeight(96);
    body->addWidget(messageEdit_);

    auto *footer = dialogFooter(this);
    statusLabel_ = new QLabel(tr("正在加载变更…"), this);
    statusLabel_->setProperty("dim", true);
    statusLabel_->setTextFormat(Qt::PlainText);
    statusLabel_->setWordWrap(true);
    footer->addWidget(statusLabel_, 1);
    auto *cancelButton = new QPushButton(tr("取消"), this);
    cancelButton->setAutoDefault(false);
    cancelButton->setCursor(Qt::PointingHandCursor);
    commitButton_ = new QPushButton(tr("提交"), this);
    setPrimaryButton(commitButton_);
    commitButton_->setAutoDefault(false);
    commitButton_->setCursor(Qt::PointingHandCursor);
    commitButton_->setEnabled(false);
    footer->addWidget(cancelButton);
    footer->addWidget(commitButton_);

    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(commitButton_, &QPushButton::clicked, this, &GitCommitDialog::performCommit);
    connect(refreshButton_, &QPushButton::clicked, this, &GitCommitDialog::reloadStatus);
    connect(selectAllButton, &QPushButton::clicked, this, [this]() {
        const QSignalBlocker blocker(fileList_);
        for (int i = 0; i < fileList_->count(); ++i) {
            fileList_->item(i)->setCheckState(Qt::Checked);
        }
        updateCommitState();
    });
    connect(selectNoneButton, &QPushButton::clicked, this, [this]() {
        const QSignalBlocker blocker(fileList_);
        for (int i = 0; i < fileList_->count(); ++i) {
            fileList_->item(i)->setCheckState(Qt::Unchecked);
        }
        updateCommitState();
    });
    connect(fileList_, &QListWidget::currentRowChanged, this, [this]() { loadSelectedDiff(); });
    connect(fileList_, &QListWidget::itemChanged, this, [this]() { updateCommitState(); });
    connect(messageEdit_, &QPlainTextEdit::textChanged, this, &GitCommitDialog::updateCommitState);
    new QShortcut(Qt::CTRL | Qt::Key_Return, this, [this]() {
        if (commitButton_->isEnabled()) {
            performCommit();
        }
    });
    new QShortcut(Qt::CTRL | Qt::Key_Enter, this, [this]() {
        if (commitButton_->isEnabled()) {
            performCommit();
        }
    });

    reloadStatus();
}

bool GitCommitDialog::matchesPreselect(const QString &path) const {
    if (preselectPrefixes_.isEmpty()) {
        return true;
    }
    for (const QString &prefix : preselectPrefixes_) {
        if (prefix.isEmpty() || path == prefix || path.startsWith(prefix + QLatin1Char('/'))) {
            return true;
        }
    }
    return false;
}

void GitCommitDialog::reloadStatus() {
    if (busy_) {
        return;
    }
    busy_ = true;
    refreshButton_->setEnabled(false);
    statusLabel_->setText(tr("正在加载变更…"));
    fileList_->clear();
    entries_.clear();
    diffView_->setLoading();
    updateCommitState();

    ++diffToken_;
    GitClient::run(this, repoRoot_, {"status", "--porcelain", "-z", "-uall"},
            [this](const QByteArray &data, const QString &error) {
                busy_ = false;
                refreshButton_->setEnabled(true);
                if (!error.isEmpty()) {
                    statusLabel_->setText(error);
                    diffView_->setMessage(error);
                    updateCommitState();
                    return;
                }
                entries_ = GitClient::parseStatusPorcelainZ(data);
                fileList_->blockSignals(true);
                int firstCheckedRow = -1;
                for (int i = 0; i < entries_.size(); ++i) {
                    const GitStatusEntry &entry = entries_.at(i);
                    auto *item = new QListWidgetItem(
                            formatFileListLabel(entry.statusBadge(), entry.path, entry.originalPath), fileList_);
                    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                    const bool checked = matchesPreselect(entry.path);
                    item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
                    item->setToolTip(entry.path);
                    if (checked && firstCheckedRow < 0) {
                        firstCheckedRow = i;
                    }
                }
                fileList_->blockSignals(false);
                if (entries_.isEmpty()) {
                    statusLabel_->setText(tr("没有可提交的更改，工作区干净。"));
                    diffView_->setMessage(tr("没有本地更改。"));
                } else {
                    fileList_->setCurrentRow(firstCheckedRow >= 0 ? firstCheckedRow : 0);
                }
                updateCommitState();
            });
}

void GitCommitDialog::loadSelectedDiff() {
    const int row = fileList_->currentRow();
    if (row < 0 || row >= entries_.size()) {
        return;
    }
    const GitStatusEntry &entry = entries_.at(row);
    const quint64 token = ++diffToken_;
    diffView_->setLoading();
    GitClient::fetchFileDiffAgainstHead(
            this, repoRoot_, entry,
            [this, token](const GitDiffDocument &doc, const QString &error) {
                if (token != diffToken_) {
                    return;
                }
                if (!error.isEmpty()) {
                    diffView_->setMessage(error);
                    return;
                }
                diffView_->setDocument(doc);
            });
}

void GitCommitDialog::updateCommitState() {
    int checkedCount = 0;
    for (int i = 0; i < fileList_->count(); ++i) {
        if (fileList_->item(i)->checkState() == Qt::Checked) {
            ++checkedCount;
        }
    }
    const bool hasMessage = !messageEdit_->toPlainText().trimmed().isEmpty();
    commitButton_->setEnabled(!busy_ && checkedCount > 0 && hasMessage);
    if (!busy_ && !entries_.isEmpty()) {
        statusLabel_->setText(tr("已选择 %1 / %2 个文件用于提交")
                                      .arg(checkedCount)
                                      .arg(entries_.size()));
    }
}

void GitCommitDialog::performCommit() {
    if (busy_) {
        return;
    }
    QStringList selectedPaths;
    QStringList untracked;
    for (int i = 0; i < fileList_->count() && i < entries_.size(); ++i) {
        if (fileList_->item(i)->checkState() == Qt::Checked) {
            selectedPaths.append(entries_.at(i).path);
            if (entries_.at(i).isUntracked()) untracked.append(entries_.at(i).path);
            if (entries_.at(i).indexStatus == u'R') {
                selectedPaths.append(entries_.at(i).originalPath);
            }
        }
    }
    selectedPaths.removeDuplicates();
    const QString message = messageEdit_->toPlainText().trimmed();
    if (selectedPaths.isEmpty() || message.isEmpty()) {
        return;
    }

    busy_ = true;
    setEnabled(false);
    commitButton_->setEnabled(false);
    statusLabel_->setText(tr("正在提交…"));

    GitClient::commitPaths(
            this, repoRoot_, selectedPaths, untracked, message,
            [this](const QByteArray &output, const QString &error) {
                busy_ = false;
                setEnabled(true);
                if (!error.isEmpty()) {
                    statusLabel_->setText(error);
                    showInfoBox(this, tr("Git 提交"), error, true);
                    updateCommitState();
                    return;
                }
                if (!output.isEmpty()) {
                    showInfoBox(parentWidget(), tr("Git 提交"), QString::fromUtf8(output).trimmed(), false);
                }
                accept();
            });
}
