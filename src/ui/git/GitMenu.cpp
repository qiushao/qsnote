#include "GitMenu.h"
#include "GitDialogs.h"
#include "ui/LargeTextEditor.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextEdit>
#include <utility>

namespace {
QString repository(const QString &path) {
    if (path.endsWith("/.git") || path.contains("/.git/")) return {};
    const QFileInfo info(path);
    auto dir = info.isDir() && !info.isSymLink() ? QDir(path) : info.absoluteDir();
    do {
        // Linked worktrees and submodules have a .git file instead of a directory.
        if (dir.exists(".git/HEAD") || QFileInfo(dir.filePath(".git")).isFile()) return dir.absolutePath();
    } while (dir.cdUp());
    return {};
}

class BlameArea : public QWidget {
public:
    BlameArea(QAbstractScrollArea *editor, QString root, QString path, int offset, const QString &unsaved)
        : QWidget(qobject_cast<QTextEdit *>(editor) ? editor->parentWidget() : editor), editor_(editor),
          plain_(qobject_cast<PlainTextEditor *>(editor)), rich_(qobject_cast<QTextEdit *>(editor)),
          root_(std::move(root)), path_(std::move(path)), offset_(offset) {
        setObjectName("blameArea");
        setFixedWidth(qBound(160, fontMetrics().horizontalAdvance(QLatin1Char('0')) * 24 + 16, 260));
        setMouseTracking(true);
        hide();
        auto *document = plain_ ? plain_->document() : rich_->document();
        connect(document, &QTextDocument::contentsChange, this, [this](int, int removed, int added) {
            if (removed || added) dismiss();
        });
        editor_->viewport()->installEventFilter(this);
        load(unsaved);
    }

    void refresh(const QString &root) {
        if (root == root_ && !isHidden()) load({});
    }

    void dismiss() {
        ++request_;
        if (plain_) plain_->setAnnotationArea(nullptr);
        hide();
        deleteLater();
    }

private:
    void load(const QString &unsaved) {
        QStringList args{"blame", "--porcelain"};
        if (auto *large = qobject_cast<LargeTextEditor *>(editor_)) {
            offset_ = static_cast<int>(large->firstLine());
            args << "-L" << QString("%1,+%2").arg(offset_ + 1).arg(large->document()->blockCount());
        }
        if (!unsaved.isNull()) args << "--contents" << "-";
        args << "--" << path_;
        GitClient::run(this, root_, args, [this, request = ++request_](const QByteArray &data, const QString &error) {
            if (request != request_) return;
            if (!error.isEmpty()) {
                auto *parent = editor_->window();
                dismiss();
                QMessageBox::warning(parent, "Git Blame", error);
                return;
            }
            lines_ = GitClient::parseBlamePorcelain(data);
            if (!lines_.isEmpty()) offset_ -= lines_.first().lineNumber - 1;
            if (!isHidden()) {
                update();
                return;
            }
            if (plain_) plain_->setAnnotationArea(this);
            else qobject_cast<QBoxLayout *>(parentWidget()->layout())->insertWidget(0, this);
            show();
        }, unsaved.toUtf8());
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Paint) update();
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), Theme::color("panel"));
        const auto muted = Theme::color("textDim");
        const auto normal = Theme::color("text");
        const auto hover = Theme::color("accentSoft");
        const auto alternate = Theme::color("panelAlt");
        QString previous;
        const int top = mapFromGlobal(editor_->viewport()->mapToGlobal(QPoint())).y();
        for (auto block = blockAt(0); block.isValid(); block = block.next()) {
            if (!block.isVisible()) continue;
            const QTextCursor cursor(block);
            const auto lineRect = plain_ ? plain_->cursorRect(cursor) : rich_->cursorRect(cursor);
            const int y = top + lineRect.top();
            if (y >= height()) break;
            const int index = offset_ + block.blockNumber();
            if (index < 0 || index >= lines_.size()) continue;
            const auto &line = lines_.at(index);
            const bool hovered = line.hash == hoveredHash_;
            if (hovered || (!line.uncommitted && qHash(line.hash) % 2)) {
                painter.fillRect(0, y, width() - 1, lineRect.height(), hovered ? hover : alternate);
            }
            if (line.hash == previous) continue;
            previous = line.hash;
            const auto label = line.uncommitted ? line.author : line.date + "  " + line.author;
            painter.setPen(hovered ? normal : muted);
            painter.drawText(6, y, width() - 14, lineRect.height(), Qt::AlignLeft | Qt::AlignVCenter,
                             fontMetrics().elidedText(label, Qt::ElideRight, width() - 14));
        }
        painter.setPen(Theme::color("border"));
        painter.drawLine(width() - 1, 0, width() - 1, height());
    }

    void mouseMoveEvent(QMouseEvent *event) override {
        const auto line = lineAt(event->pos().y());
        const auto hash = line.uncommitted ? QString() : line.hash;
        if (hoveredHash_ != hash) {
            hoveredHash_ = hash;
            update();
        }
        setCursor(hash.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        setToolTip(hash.isEmpty() ? line.author : QCoreApplication::translate("GitMenu", "提交：%1\n作者：%2\n日期：%3\n%4\n\n点击查看此次提交")
                                                 .arg(line.shortHash, line.author, line.dateTime, line.summary));
    }

    void leaveEvent(QEvent *) override {
        hoveredHash_.clear();
        unsetCursor();
        update();
    }

    void mouseReleaseEvent(QMouseEvent *event) override {
        const auto line = lineAt(event->pos().y());
        if (event->button() == Qt::LeftButton && !line.hash.isEmpty() && !line.uncommitted) {
            GitDiffDialog::openCommit(window(), root_, path_, line.hash);
        }
    }

    void contextMenuEvent(QContextMenuEvent *event) override {
        const auto line = lineAt(event->pos().y());
        QMenu menu(this);
        if (!line.hash.isEmpty() && !line.uncommitted) {
            menu.addAction(QCoreApplication::translate("GitMenu", "查看提交"), this, [this, hash = line.hash] {
                GitDiffDialog::openCommit(window(), root_, path_, hash);
            });
            menu.addAction(QCoreApplication::translate("GitMenu", "复制提交哈希"), this, [hash = line.hash] {
                QApplication::clipboard()->setText(hash);
            });
            menu.addSeparator();
        }
        menu.addAction(QCoreApplication::translate("GitMenu", "关闭标注"), this, &BlameArea::dismiss);
        menu.exec(event->globalPos());
    }

private:
    [[nodiscard]] GitBlameLine lineAt(int y) const {
        const auto block = blockAt(y);
        if (!block.isValid()) return {};
        if (!block.next().isValid()) {
            QTextCursor end(block);
            end.movePosition(QTextCursor::EndOfBlock);
            const auto rect = plain_ ? plain_->cursorRect(end) : rich_->cursorRect(end);
            if (y > mapFromGlobal(editor_->viewport()->mapToGlobal(rect.bottomLeft())).y()) return {};
        }
        return lines_.value(offset_ + block.blockNumber());
    }

    [[nodiscard]] QTextBlock blockAt(int y) const {
        const auto point = editor_->viewport()->mapFromGlobal(mapToGlobal(QPoint(0, y)));
        return (plain_ ? plain_->cursorForPosition(point) : rich_->cursorForPosition(point)).block();
    }

    QAbstractScrollArea *editor_;
    PlainTextEditor *plain_;
    QTextEdit *rich_;
    QString root_;
    QString path_;
    int offset_;
    QString hoveredHash_;
    quint64 request_ = 0;
    QList<GitBlameLine> lines_;
};

QMenu *addMenu(QMenu *menu, QWidget *parent, const QString &root, const QStringList &paths, const std::function<bool()> &save) {
    auto *git = menu->addMenu("Git");
    git->addAction(QCoreApplication::translate("GitMenu", "提交…"), parent, [parent, root, paths, save] {
        auto *window = parent->window();
        if (!save()) return;
        auto *dialog = new GitCommitDialog(window, root, paths);
        QObject::connect(dialog, &QDialog::accepted, window, [window, root] {
            for (auto *area : window->findChildren<QWidget *>("blameArea")) {
                if (auto *blame = dynamic_cast<BlameArea *>(area)) blame->refresh(root);
            }
        });
        dialog->show();
    });
    return git;
}

void addHistory(QMenu *menu, QWidget *parent, const QString &root, const QString &path, bool enabled) {
    menu->addAction(QCoreApplication::translate("GitMenu", "显示历史记录"), parent, [parent, root, path] {
        (new GitHistoryDialog(parent->window(), root, path))->show();
    })->setEnabled(enabled);
}
} // namespace

void GitMenu::addTree(QMenu *menu, QWidget *parent, const QStringList &paths, const std::function<bool()> &save) {
    if (paths.isEmpty()) return;
    const auto root = repository(paths.first());
    if (root.isEmpty() || QStandardPaths::findExecutable("git").isEmpty()) return;
    QStringList relative;
    for (const auto &path : paths) {
        if (repository(path) != root) return;
        const auto rel = QDir(root).relativeFilePath(path);
        relative.append(rel == "." ? QString() : rel);
    }
    auto *git = addMenu(menu, parent, root, relative, save);
    addHistory(git, parent, root, relative.first(), relative.size() == 1);
    menu->addSeparator();
}

void GitMenu::addEditor(QMenu *menu, QAbstractScrollArea *editor, const QString &path, int lineOffset,
                        const std::function<QString()> &unsavedText, const std::function<bool()> &save) {
    const auto root = repository(path);
    if (root.isEmpty() || QStandardPaths::findExecutable("git").isEmpty()) return;
    const auto relative = QDir(root).relativeFilePath(path);
    auto *plain = qobject_cast<PlainTextEditor *>(editor);
    auto *large = qobject_cast<LargeTextEditor *>(editor);
    const auto cursor = plain ? plain->textCursor() : qobject_cast<QTextEdit *>(editor)->textCursor();
    menu->addSeparator();
    auto *git = addMenu(menu, editor, root, {relative}, save);
    git->addSeparator();
    git->addAction(QCoreApplication::translate("GitMenu", "显示差异"), editor, [editor, large, root, relative, save, unsavedText] {
        // A paged editor only holds a window of the file in its QTextDocument.
        if (large && !save()) return;
        (new GitDiffDialog(editor->window(), root, relative, {}, unsavedText()))->show();
    });
    addHistory(git, editor, root, relative, true);
    auto *selection = git->addAction(QCoreApplication::translate("GitMenu", "显示选中区域历史记录"), editor,
                                     [editor, large, root, relative, cursor, lineOffset] {
        int first = 0;
        int last = 0;
        if (large) {
            first = static_cast<int>(large->buffer().lineAt(qMin(large->position(), large->anchor())));
            last = static_cast<int>(large->buffer().lineAt(qMax(large->position(), large->anchor()) - 1));
        } else {
            first = cursor.document()->findBlock(cursor.selectionStart()).blockNumber();
            last = cursor.document()->findBlock(cursor.selectionEnd() - 1).blockNumber();
        }
        (new GitHistoryDialog(editor->window(), root, relative, first + 1 + lineOffset, last + 1 + lineOffset))->show();
    });
    selection->setEnabled(large ? large->position() != large->anchor() : cursor.hasSelection());

    auto *container = plain ? editor : editor->parentWidget();
    QPointer<BlameArea> area = dynamic_cast<BlameArea *>(container->findChild<QWidget *>("blameArea", Qt::FindDirectChildrenOnly));
    auto *blame = git->addAction(QCoreApplication::translate("GitMenu", "使用 Git Blame 标注"), editor,
                                 [editor, area, large, root, relative, lineOffset, save, unsavedText] {
        if (area) area->dismiss();
        else if (!large || save()) new BlameArea(editor, root, relative, lineOffset, unsavedText());
    });
    blame->setCheckable(true);
    blame->setChecked(area);
}
