#include "EditorWorkspace.h"
#include "EbookReader.h"
#include "FlowLayout.h"
#include "git/GitMenu.h"
#include "FindReplaceDialog.h"
#include "SearchResultsDock.h"
#include <QMainWindow>
#include "MarkdownEditor.h"
#include "MarkdownPreview.h"
#include "PlainTextEditor.h"
#include "LargeTextEditor.h"
#include "RoundedTreeWidget.h"
#include "SourceHighlighter.h"
#include "Theme.h"
#include "UiStyle.h"
#include "core/FrontMatter.h"
#include "core/StaticSite.h"
#include "core/SourceLanguage.h"
#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProxyStyle>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QSpinBox>
#include <QToolButton>
#include <QStackedWidget>
#include <QStyleOptionTab>
#include <QTabBar>
#include <QTextBlock>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QWheelEvent>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <iterator>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <vtextedit/previewmgr.h>
#include <vtextedit/vmarkdowneditor.h>
#include <vtextedit/vtextedit.h>

namespace {
QIcon icon(const QString &name) {
    return name == QLatin1String("dirty") ? Theme::icon(name, QStringLiteral("accent")) : Theme::icon(name);
}
// QPlainTextEdit::firstVisibleBlock() is protected, so read the top line from the viewport instead.
int topVisibleLine(const QPlainTextEdit *editor) { return editor->cursorForPosition(QPoint(0, 0)).blockNumber(); }

bool supportsSourceOutline(const QString &path) {
    return SourceLanguage::forFile(path).grammar || path.endsWith(".ini", Qt::CaseInsensitive);
}

// Some styles (macOS) center the tabs inside the tab bar; force the same
// left-aligned layout every other platform uses.
class LeftAlignedTabBarStyle : public QProxyStyle {
public:
    [[nodiscard]] int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                                QStyleHintReturn *returnData) const override {
        if (hint == SH_TabBar_Alignment) return Qt::AlignLeft;
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }
};

class NoteTabBar : public QTabBar {
public:
    explicit NoteTabBar(QWidget *parent = nullptr) : QTabBar(parent) {
        auto *alignment = new LeftAlignedTabBarStyle;
        alignment->setParent(this);
        setStyle(alignment);
        connect(this, &QTabBar::tabMoved, this, [this] { placeCloseButtons(); });
    }
    [[nodiscard]] QSize tabSizeHint(int index) const override {
        // Keep the tab as narrow as its contents. The 44px covers the QSS box
        // of #noteTabs::tab (12px left padding, no right padding), the tab
        // margins and border, and the 4px gap before the 20px close button.
        const int text = fontMetrics().horizontalAdvance(tabText(index));
        return {qBound(64, text + 44 + (tabIcon(index).isNull() ? 0 : 20), 200), 32};
    }

protected:
    void tabLayoutChange() override {
        QTabBar::tabLayoutChange();
        placeCloseButtons();
    }

    void tabInserted(int index) override {
        QTabBar::tabInserted(index);
        auto *close = button(QString(), "noteTabClose", this);
        close->setProperty("iconButton", true);
        close->setIcon(Theme::icon("close"));
        close->setIconSize(QSize(12, 12));
        close->setFixedSize(20, 20);
        close->setFocusPolicy(Qt::NoFocus);
        close->setToolTip(QCoreApplication::translate("MainWindow", "关闭标签"));
        close->setAccessibleName(close->toolTip());
        setTabButton(index, QTabBar::RightSide, close);
        connect(close, &QPushButton::clicked, this, [this, close] {
            for (int tab = 0; tab < count(); ++tab) {
                if (tabButton(tab, QTabBar::RightSide) != close) continue;
                emit tabCloseRequested(tab);
                return;
            }
        });
    }

private:
    // Qt places tab buttons against the raw tab rect, ignoring the stylesheet
    // box of ::tab, which leaves a wide empty band before the title. Pin each
    // close button right after the text area instead.
    void placeCloseButtons() {
        for (int tab = 0; tab < count(); ++tab) {
            auto *close = tabButton(tab, QTabBar::RightSide);
            if (!close) continue;
            QStyleOptionTab option;
            initStyleOption(&option, tab);
            const QRect text = style()->subElementRect(QStyle::SE_TabBarTabText, &option, this);
            const QRect tabRect = this->tabRect(tab);
            close->move(text.right() + 4, tabRect.top() + (tabRect.height() - close->height()) / 2);
        }
    }
};

}// namespace

EditorWorkspace::EditorWorkspace(NotebookStore &store, std::function<bool()> save, QWidget *parent)
    : QWidget(parent), store_(store), save_(std::move(save)) {
    auto *searchResults = new SearchResultsDock(qobject_cast<QMainWindow *>(window()));
    connect(searchResults, &SearchResultsDock::matchActivated, this, [this](QTextDocument *document, int start, int end) {
        for (auto it = textEditors_.cbegin(); it != textEditors_.cend(); ++it) {
            if (it.value()->document() != document) continue;
            openNote(it.key(), true);
            if (auto *large = qobject_cast<LargeTextEditor *>(it.value())) {
                large->selectRange(start, end);
                large->setFocus();
                return;
            }
            QTextCursor cursor(document);
            cursor.setPosition(start);
            cursor.setPosition(end, QTextCursor::KeepAnchor);
            it.value()->setTextCursor(cursor);
            it.value()->ensureCursorVisible();
            it.value()->setFocus();
            return;
        }
        for (auto it = editorSessions_.cbegin(); it != editorSessions_.cend(); ++it) {
            if (!it.value().editor) continue;
            auto *editor = it.value().editor->getTextEdit();
            if (editor->document() != document) continue;
            openNote(it.key(), true);
            QTextCursor cursor(document);
            cursor.setPosition(start);
            cursor.setPosition(end, QTextCursor::KeepAnchor);
            editor->setTextCursor(cursor);
            editor->ensureCursorVisible();
            editor->setFocus();
            return;
        }
    });
    auto *center = this;
    center->setObjectName("center");
    center->setMinimumWidth(0);
    // Provide the themed background while child views are loading or hidden.
    center->setAttribute(Qt::WA_StyledBackground, true);
    auto *centerLayout = column(center);
    auto *strip = new QWidget(center);
    strip->setObjectName("tabStrip");
    auto *stripLayout = row(strip, 8, 7, 0);
    tabs_ = new NoteTabBar(strip);
    tabs_->setObjectName("noteTabs");
    tabs_->setDocumentMode(true);
    tabs_->setMovable(true);
    tabs_->setExpanding(false);
    tabs_->setElideMode(Qt::ElideRight);
    tabs_->setUsesScrollButtons(true);
    tabs_->setDrawBase(false);
    tabs_->setContextMenuPolicy(Qt::CustomContextMenu);
    strip->setMinimumHeight(46);
    stripLayout->addWidget(tabs_);
    centerLayout->addWidget(strip);
    toolbar_ = new QWidget(center);
    toolbar_->setObjectName("toolbar");
    buildToolbar();
    centerLayout->addWidget(toolbar_);
    pages_ = new QStackedWidget(center);
    pages_->setObjectName("editorPages");
    pages_->setAcceptDrops(true);
    qApp->installEventFilter(this);
    pages_->setMinimumSize(0, 0);
    auto *empty = new QWidget(pages_);
    empty->setObjectName("emptyState");
    auto *emptyLayout = column(empty, 12, 6);
    emptyLayout->addStretch();
    emptyIcon_ = label({}, empty);
    emptyIcon_->setPixmap(icon("ebook").pixmap(QSize(48, 48)));
    emptyIcon_->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyIcon_);
    const QList<QPair<QString, QString>> emptyLabels = {
            {"emptyTitle", QCoreApplication::translate("MainWindow", "开始记录")},
            {"emptyDescription", QCoreApplication::translate("MainWindow", "从左侧选择一篇笔记开始，或新建一个笔记本")},
            {"emptyShortcut", QCoreApplication::translate("MainWindow", "普通笔记 · 静态站点 · 电子书 · 待办事项")}};
    for (const auto &entry: emptyLabels) {
        auto *hint = label(entry.second, empty, true);
        hint->setObjectName(entry.first);
        hint->setAlignment(Qt::AlignCenter);
        emptyLayout->addWidget(hint);
    }
    emptyLayout->addStretch();
    pages_->addWidget(empty);
    editorSplitter_ = new QSplitter(Qt::Horizontal, pages_);
    editorSplitter_->setObjectName("editorSplitter");
    editorSplitter_->setHandleWidth(1);
    editorSplitter_->setChildrenCollapsible(false);
    pages_->addWidget(editorSplitter_);
    editors_ = new QStackedWidget(editorSplitter_);
    editors_->setObjectName("noteEditors");
    editors_->setMinimumSize(0, 0);
    editorSplitter_->addWidget(editors_);
    imageView_ = new QScrollArea(pages_);
    imageView_->setObjectName("imageView");
    imageView_->setAlignment(Qt::AlignCenter);
    image_ = new QWidget(imageView_);
    imageView_->setWidget(image_);
    pages_->addWidget(imageView_);
    previewTimer_ = new QTimer(this);
    previewTimer_->setSingleShot(true);
    previewTimer_->setInterval(180);
    connect(previewTimer_, &QTimer::timeout, this, [this] {
        if (const auto *note = documentNote(currentNoteId()); note && note->kind == Note::Kind::Markdown) {
            preview_->setMarkdown(note->content, note->id, noteDirectory(note->id), pyplotRoot(note->id));
            if (syncPreviewHeadings(note->id)) refreshOutline();
        }
    });
#if defined(__GLIBC__)
    heapTrimTimer_ = new QTimer(this);
    heapTrimTimer_->setSingleShot(true);
    heapTrimTimer_->setInterval(50);
    connect(heapTrimTimer_, &QTimer::timeout, this, [] { malloc_trim(0); });
#endif
    centerLayout->addWidget(pages_, 1);
    auto *statusBar = new QWidget(center);
    statusBar->setObjectName("statusBar");
    auto *statusLayout = row(statusBar, 20, 3, 12);
    status_ = label({}, statusBar, true);
    status_->setObjectName("status");
    statusLayout->addWidget(status_, 1);
    encoding_ = button({}, "encoding", statusBar);
    encoding_->setToolTip(tr("文本编码：点击重新打开或切换保存编码"));
    encoding_->setAccessibleName(tr("文本编码"));
    encoding_->hide();
    statusLayout->addWidget(encoding_);
    connect(encoding_, &QPushButton::clicked, this, &EditorWorkspace::showEncodingMenu);
    lineEnding_ = button({}, "lineEnding", statusBar);
    lineEnding_->setToolTip(tr("换行符：点击切换"));
    lineEnding_->setAccessibleName(tr("换行符"));
    lineEnding_->hide();
    statusLayout->addWidget(lineEnding_);
    connect(lineEnding_, &QPushButton::clicked, this, &EditorWorkspace::showLineEndingMenu);
    centerLayout->addWidget(statusBar);

    outlinePanel_ = new QWidget(this);
    outlinePanel_->setObjectName("outlinePanel");
    auto *rightLayout = column(outlinePanel_);
    auto *rightHeader = new QWidget(outlinePanel_);
    rightHeader->setObjectName("panelHeader");
    auto *rightHeaderLayout = row(rightHeader, 14, 12, 6);
    outlineTitle_ = label(QCoreApplication::translate("MainWindow", "大纲"), rightHeader, true);
    outlineTitle_->setObjectName("sectionTitle");
    rightHeaderLayout->addWidget(outlineTitle_);
    pageNumber_ = new QSpinBox(rightHeader);
    pageNumber_->setAccessibleName(tr("页码"));
    pageNumber_->setKeyboardTracking(false);
    rightHeaderLayout->addWidget(pageNumber_);
    pageNumber_->hide();

    zoomControls_ = new QWidget(rightHeader);
    auto *zoomLayout = row(zoomControls_, 0, 0, 4);
    zoomPercent_ = new QLabel(zoomControls_);
    zoomPercent_->setProperty("dim", true);
    zoomPercent_->setAlignment(Qt::AlignCenter);
    zoomPercent_->setMinimumWidth(40);
    for (const bool increase: {false, true}) {
        auto *control = new QToolButton(zoomControls_);
        control->setAutoRaise(true);
        control->setFixedSize(24, 24);
        control->setCursor(Qt::PointingHandCursor);
        control->setText(increase ? "+" : "−");
        control->setToolTip(increase ? tr("放大") : tr("缩小"));
        control->setAccessibleName(control->toolTip());
        if (increase) zoomLayout->addWidget(zoomPercent_);
        zoomLayout->addWidget(control);
        connect(control, &QToolButton::clicked, this, [this, increase] {
            if (auto *reader = readers_.value(currentNoteId())) reader->changeZoom(increase);
        });
    }
    rightHeaderLayout->addWidget(zoomControls_);
    rightHeaderLayout->addStretch();
    zoomControls_->hide();
    rightLayout->addWidget(rightHeader);
    connect(pageNumber_, &QSpinBox::valueChanged, this, [this](int value) {
        if (auto *reader = readers_.value(currentNoteId())) reader->goToPage(value - 1);
    });
    auto *filterRow = new QWidget(outlinePanel_);
    auto *filterLayout = row(filterRow, 14, 0, 0);
    outlineFilter_ = new QLineEdit(filterRow);
    outlineFilter_->setObjectName("outlineFilter");
    outlineFilter_->setPlaceholderText(QCoreApplication::translate("MainWindow", "筛选大纲"));
    outlineFilter_->setAccessibleName(QCoreApplication::translate("MainWindow", "筛选大纲"));
    outlineFilter_->setClearButtonEnabled(true);
    Theme::addLeadingIcon(outlineFilter_, QStringLiteral("search"));
    filterLayout->addWidget(outlineFilter_);
    rightLayout->addWidget(filterRow);
    rightLayout->addSpacing(8);
    connect(outlineFilter_, &QLineEdit::textChanged, this, &EditorWorkspace::applyOutlineFilter);
    outlineHint_ = label(QCoreApplication::translate("MainWindow", "打开一篇笔记后自动生成大纲"), outlinePanel_, true);
    outlineHint_->setContentsMargins(14, 16, 14, 0);
    rightLayout->addWidget(outlineHint_);
    outline_ = new RoundedTreeWidget(outlinePanel_);
    outline_->setObjectName("outline");
    outline_->setHeaderHidden(true);
    outline_->setUniformRowHeights(true);
    outline_->setRootIsDecorated(true);
    setTreeBranchWidth(outline_, 14);
    outline_->setContentsMargins(8, 0, 8, 12);
    outline_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outline_->setMinimumSize(0, 0);
    rightLayout->addWidget(outline_, 1);
    connect(outline_, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *item) {
        const auto key = item->data(0, Qt::UserRole + 1).toString();
        if (!key.isEmpty()) collapsedOutlineItems_[currentNoteId()].insert(key);
    });
    connect(outline_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *item) {
        const auto key = item->data(0, Qt::UserRole + 1).toString();
        if (!key.isEmpty()) collapsedOutlineItems_[currentNoteId()].remove(key);
    });
    connect(outline_, &QTreeWidget::itemClicked, this, &EditorWorkspace::revealOutlineItem);
    connect(outline_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *current) {
        // Keyboard navigation in the outline drives the body; programmatic sync does not.
        if (current && !syncingOutline_ && outline_->hasFocus()) revealOutlineItem(current);
    });
    outlineTimer_ = new QTimer(this);
    outlineTimer_->setSingleShot(true);
    outlineTimer_->setInterval(250);
    connect(outlineTimer_, &QTimer::timeout, this, &EditorWorkspace::refreshOutline);
    sourceOutlineWatcher_ = new QFutureWatcher<SourceOutline::Result>(this);
    connect(sourceOutlineWatcher_, &QFutureWatcher<SourceOutline::Result>::finished, this, [this] {
        if (suspended_) return;
        const auto *note = documentNote(currentNoteId());
        if (!note || note->kind != Note::Kind::Text) return;
        if (note->id == sourceOutlineId_ && note->path == sourceOutlinePath_ && note->content == sourceOutlineContent_) showSourceOutline(sourceOutlineWatcher_->result());
        else
            outlineTimer_->start();
    });
    auto openSearch = [this](bool replace) {
        if (auto *reader = readers_.value(currentNoteId())) {
            if (!replace) reader->showFind();
            return;
        }
        if (auto *editor = textEditors_.value(currentNoteId())) {
            FindReplaceDialog::openFor(editor, replace);
            return;
        }
        if (const auto *note = documentNote(currentNoteId()); note && note->kind == Note::Kind::Markdown) {
            auto *focus = QApplication::focusWidget();
            if (viewMode_ == ViewMode::Preview || (viewMode_ == ViewMode::Split && focus && (focus == preview_ || preview_->isAncestorOf(focus)))) {
                preview_->showFind();
                return;
            }
            if (editor_) FindReplaceDialog::openFor(editor_, replace);
            return;
        }
        if (!replace) emit searchRequested();
    };
    auto *find = new QShortcut(QKeySequence::Find, window());
    connect(find, &QShortcut::activated, this, [openSearch] { openSearch(false); });
    auto *replace = new QShortcut(QKeySequence::Replace, window());
    connect(replace, &QShortcut::activated, this, [openSearch] { openSearch(true); });
    auto *mode = new QShortcut(QKeySequence("Ctrl+E"), window());
    connect(mode, &QShortcut::activated, this, [this] { setPreview(viewMode_ != ViewMode::Preview); });
    auto *toggleLive = new QShortcut(QKeySequence("Ctrl+/"), window());
    connect(toggleLive, &QShortcut::activated, this, [this] {
        setFullScreenPreview(false);
        setViewMode(viewMode_ == ViewMode::LivePreview ? ViewMode::Edit : ViewMode::LivePreview);
    });
    auto *exitFullScreen = new QShortcut(QKeySequence(Qt::Key_Escape), window());
    exitFullScreen->setEnabled(false);
    connect(exitFullScreen, &QShortcut::activated, this, [this] { setFullScreenPreview(false); });
    connect(this, &EditorWorkspace::fullScreenPreviewChanged, exitFullScreen, &QShortcut::setEnabled);
    connect(tabs_, &QTabBar::currentChanged, this, [this] {
        emit currentDocumentChanged(false);
    });
    connect(tabs_, &QTabBar::tabCloseRequested, this, &EditorWorkspace::closeTab);
    connect(tabs_, &QTabBar::customContextMenuRequested, this, &EditorWorkspace::showTabMenu);
}

void EditorWorkspace::createPreview() {
    preview_ = new MarkdownPreview(editorSplitter_);
    connect(preview_, &MarkdownPreview::localLinkActivated, this, &EditorWorkspace::openLocalLink);
    editorSplitter_->addWidget(preview_);
    preview_->hide();
    connect(preview_, &MarkdownPreview::rendered, this, [this] {
        if (!activeEditorId_.isEmpty() && syncPreviewHeadings(activeEditorId_)) refreshOutline();
    });
    connect(preview_, &MarkdownPreview::sourceLineChanged, this, [this](int line) {
        const auto *note = documentNote(currentNoteId());
        if (activeEditorId_.isEmpty() || !note || !preview_->matchesDocument(note->content, note->id)) return;
        editorSessions_[activeEditorId_].previewLine = line;
        syncOutlineToLine(line);
        if (viewMode_ != ViewMode::Split || !markdownEditor_) return;
        markdownEditor_->clearScrollAnchor();
        const QScopedValueRollback<bool> guard(syncingPreviewScroll_, true);
        markdownEditor_->scrollToSourceLine(line);
    });
    connect(preview_, &MarkdownPreview::taskToggled, this, [this](int line, bool checked) {
        auto *note = documentNote(currentNoteId());
        if (activeEditorId_.isEmpty() || !note || !preview_->matchesDocument(note->content, note->id)) return;
        const QRegularExpression task(R"(^(?:\s*>)*\s*(?:[-*+]|\d+[.)])\s+\[([ xX])\])");
        if (editor_) {
            const auto block = editor_->document()->findBlockByNumber(line);
            const auto match = task.match(block.text());
            if (!match.hasMatch()) return;
            QTextCursor cursor(block);
            cursor.setPosition(block.position() + static_cast<int>(match.capturedStart(1)));
            cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
            cursor.insertText(checked ? "x" : " ");
            return;
        }
        qsizetype start = 0;
        for (int current = 0; current < line; ++current) {
            const qsizetype nl = note->content.indexOf('\n', start);
            if (nl < 0) return;
            start = nl + 1;
        }
        const qsizetype end = note->content.indexOf('\n', start);
        const auto lineText = note->content.mid(start, end < 0 ? -1 : end - start);
        const auto match = task.match(lineText);
        if (!match.hasMatch()) return;
        note->content.replace(start + match.capturedStart(1), 1, checked ? QStringLiteral("x") : QStringLiteral(" "));
        markEdited(note->id);
    });
}

void EditorWorkspace::buildToolbar() {
    auto *layout = new FlowLayout(toolbar_, 8, 3);
    layout->setContentsMargins(12, 5, 12, 5);
    using Type = vte::TypeAction;
    struct Tool {
        QString icon;
        QString tip;
        Type action = Type::TypeBold;
        QVariant data;
    };

    const auto addSeparator = [&] {
        auto *separator = new QFrame(toolbar_);
        separator->setFrameShape(QFrame::NoFrame);
        separator->setProperty("toolbarSeparator", true);
        separator->setFixedSize(1, 16);
        layout->addWidget(separator);
    };

    undo_ = button({}, "toolundo", toolbar_);
    redo_ = button({}, "toolredo", toolbar_);
    for (auto *action: {undo_, redo_}) {
        const bool undo = action == undo_;
        action->setProperty("tool", true);
        action->setIcon(icon(undo ? "undo" : "redo"));
        action->setIconSize(QSize(18, 18));
        action->setToolTip(undo ? QCoreApplication::translate("MainWindow", "撤销") : QCoreApplication::translate("MainWindow", "重做"));
        action->setFocusPolicy(Qt::NoFocus);
        action->setEnabled(false);
        layout->addWidget(action);
        connect(action, &QPushButton::clicked, this, [this, undo] {
            if (!documentNote(currentNoteId())) return;
            ensureEditable();
            if (undo) editor_->undo();
            else
                editor_->redo();
            editor_->setFocus();
        });
    }
    addSeparator();

    auto *heading = button({}, "heading", toolbar_);
    heading->setProperty("tool", true);
    heading->setIcon(icon("heading"));
    heading->setIconSize(QSize(18, 18));
    heading->setToolTip(QCoreApplication::translate("MainWindow", "标题"));
    heading->setFocusPolicy(Qt::NoFocus);
    auto *headingMenu = new QMenu(heading);
    for (int level = 1; level <= 5; ++level) {
        headingMenu->addAction(QString("H%1").arg(level), this, [this, level] {
            if (!documentNote(currentNoteId())) return;
            ensureEditable();
            markdownEditor_->type(Type::TypeHeading, level);
        });
    }
    heading->setMenu(headingMenu);
    layout->addWidget(heading);
    syntaxActions_.append(heading);

    const QList<Tool> tools = {
            {"bold", QCoreApplication::translate("MainWindow", "加粗"), Type::TypeBold},
            {"mark", QCoreApplication::translate("MainWindow", "高亮"), Type::TypeMark},
            {"link", QCoreApplication::translate("MainWindow", "链接"), Type::TypeLink},
            {"image", QCoreApplication::translate("MainWindow", "图片"), Type::TypeImage},
            {"list", QCoreApplication::translate("MainWindow", "无序列表"), Type::TypeUnorderedList},
            {"ordered", QCoreApplication::translate("MainWindow", "有序列表"), Type::TypeOrderedList},
            {"task", QCoreApplication::translate("MainWindow", "任务列表"), Type::TypeTodoList, false},
            {"quote", QCoreApplication::translate("MainWindow", "引用"), Type::TypeQuote},
            {"code", QCoreApplication::translate("MainWindow", "行内代码"), Type::TypeCode},
            {"codeblock", QCoreApplication::translate("MainWindow", "代码块"), Type::TypeCodeBlock},
            {"table", QCoreApplication::translate("MainWindow", "表格"), Type::TypeTable}};
    for (const auto &tool: tools) {
        if (tool.icon.isEmpty()) {
            addSeparator();
            continue;
        }
        auto *action = button({}, "tool" + tool.icon, toolbar_);
        action->setProperty("tool", true);
        action->setIcon(icon(tool.icon));
        action->setIconSize(QSize(18, 18));
        action->setToolTip(tool.tip);
        action->setFocusPolicy(Qt::NoFocus);
        layout->addWidget(action);
        syntaxActions_.append(action);
        connect(action, &QPushButton::clicked, this, [this, tool] {
            if (!documentNote(currentNoteId())) return;
            ensureEditable();
            markdownEditor_->type(tool.action, tool.data);
        });
    }
    auto *more = button({}, "editorOptions", toolbar_);
    more->setProperty("tool", true);
    more->setIcon(icon("more"));
    more->setIconSize(QSize(18, 18));
    more->setToolTip(QCoreApplication::translate("MainWindow", "更多 Markdown 语法"));
    more->setFocusPolicy(Qt::NoFocus);
    auto *diagramMenu = new QMenu(more);
    struct Diagram {
        QString title;
        QString source;
        QString language = "mermaid";
    };
    const QList<Diagram> diagrams = {
            {QCoreApplication::translate("MainWindow", "分层架构图"), R"arch(@title 分层架构图
@theme azure
# 应用层 @color(mint)
- Web 应用 | 浏览器
- 桌面应用 | Qt
-->
# 服务层 @color(blue)
## 业务服务 @cols(2)
- 用户服务
- 笔记服务
- 业务集群 @span(2) @cols(2) @border(dashed)
  - 同步服务
  - 搜索服务
## 基础服务 @fill(soft) @border(dashed)
- 身份认证
- 消息通知
-->
# 存储层 @color(purple)
- 数据库
- 缓存 @fill(none))arch",
             "layer-arch"},
            {QCoreApplication::translate("MainWindow", "流程图"), "flowchart TD\n    A[开始] --> B{是否完成？}\n    B -->|是| C[结束]\n    B -->|否| D[继续处理]\n    D --> B"},
            {QCoreApplication::translate("MainWindow", "时序图"), "sequenceDiagram\n    participant U as 用户\n    participant S as 系统\n    U->>S: 发送请求\n    S-->>U: 返回结果"},
            {QCoreApplication::translate("MainWindow", "类图"), "classDiagram\n    Animal <|-- Cat\n    class Animal {\n        +String name\n        +eat()\n    }\n    class Cat {\n        +meow()\n    }"},
            {QCoreApplication::translate("MainWindow", "甘特图"), "gantt\n    title 项目计划\n    dateFormat YYYY-MM-DD\n    section 开发\n    需求分析 :a, 2026-01-01, 2d\n    功能实现 :b, after a, 3d\n    测试验收 :after b, 2d"},
            {QCoreApplication::translate("MainWindow", "饼图"), "pie title 时间分配\n    \"工作\" : 8\n    \"休息\" : 8\n    \"其他\" : 8"},
            {QCoreApplication::translate("MainWindow", "脑图"), "mindmap\n    root((项目计划))\n        需求\n            用户调研\n            功能列表\n        开发\n            编码\n            测试"},
            {QCoreApplication::translate("MainWindow", "Markmap 思维导图"), "# 项目计划\n\n## 需求\n- 用户调研\n- 功能列表\n\n## 开发\n- 编码\n- 测试", "markmap"},
            {QCoreApplication::translate("MainWindow", "坐标轴图"), "xychart\n    title \"月度销售额\"\n    x-axis [\"一月\", \"二月\", \"三月\", \"四月\"]\n    y-axis \"销售额\" 0 --> 100\n    bar [30, 50, 70, 90]\n    line [20, 40, 60, 80]"},
            {QCoreApplication::translate("MainWindow", "数字时序图"), R"({
  "signal": [
    { "name": "clk",  "wave": "p........" },
    { "name": "addr", "wave": "x.====x.", "data": ["A0", "A1"] },
    { "name": "wr",   "wave": "0.1..0.." },
    { "name": "data", "wave": "x..===x.", "data": ["D0"] }
  ]
})",
             "wavedrom"}};
    for (const auto &diagram: diagrams) {
        diagramMenu->addAction(diagram.title, this, [this, diagram] {
            if (!documentNote(currentNoteId())) return;
            ensureEditable();
            auto cursor = editor_->textCursor();
            cursor.beginEditBlock();
            cursor.insertText("\n\n```" + diagram.language + "\n" + diagram.source + "\n```\n\n");
            cursor.endEditBlock();
            editor_->setTextCursor(cursor);
            editor_->setFocus();
        });
    }
    diagramMenu->addAction(QCoreApplication::translate("MainWindow", "步骤时间线"), this, [this] {
        if (!documentNote(currentNoteId())) return;
        ensureEditable();
        auto cursor = editor_->textCursor();
        cursor.beginEditBlock();
        cursor.insertText("\n\n::: steps\n1. **★准备环境**\n\n   安装依赖并确认版本，这一步最容易出错。\n\n2. **构建项目**\n\n   运行构建命令，等待编译完成。\n\n3. **验证结果**\n\n   启动应用，检查核心流程。\n:::\n\n");
        cursor.endEditBlock();
        editor_->setTextCursor(cursor);
        editor_->setFocus();
    });
    auto *alertMenu = diagramMenu->addMenu(QCoreApplication::translate("MainWindow", "提示块"));
    struct Alert {
        QString title;
        QString type;
    };
    const QList<Alert> alerts = {
            {QCoreApplication::translate("MainWindow", "注意"), "NOTE"},
            {QCoreApplication::translate("MainWindow", "提示"), "TIP"},
            {QCoreApplication::translate("MainWindow", "重要"), "IMPORTANT"},
            {QCoreApplication::translate("MainWindow", "警告"), "WARNING"},
            {QCoreApplication::translate("MainWindow", "危险"), "CAUTION"}};
    for (const auto &alert: alerts) {
        alertMenu->addAction(alert.title, this, [this, alert] {
            if (!documentNote(currentNoteId())) return;
            ensureEditable();
            auto cursor = editor_->textCursor();
            cursor.beginEditBlock();
            cursor.insertText("\n\n> [!" + alert.type + "]\n> ");
            cursor.endEditBlock();
            editor_->setTextCursor(cursor);
            editor_->setFocus();
        });
    }
    more->setMenu(diagramMenu);
    auto *mathMenu = diagramMenu->addMenu(QCoreApplication::translate("MainWindow", "公式"));
    mathMenu->addAction(QCoreApplication::translate("MainWindow", "行内公式"), this, [this] {
        if (!documentNote(currentNoteId())) return;
        ensureEditable();
        markdownEditor_->type(Type::TypeMath);
    });
    mathMenu->addAction(QCoreApplication::translate("MainWindow", "公式块"), this, [this] {
        if (!documentNote(currentNoteId())) return;
        ensureEditable();
        markdownEditor_->type(Type::TypeMathBlock);
    });
    auto *functionPlotMenu = diagramMenu->addMenu(QCoreApplication::translate("MainWindow", "函数绘图"));
    const QList<Diagram> functionPlots = {
            {QCoreApplication::translate("MainWindow", "plot"), R"plot(title: sin(x) / cos(x)
x: -2*pi..2*pi
y: -2..2
height: 300
sin(x) # sin(x)
cos(x) # cos(x))plot",
             "plot"},
            {QCoreApplication::translate("MainWindow", "function plot"), R"plot({
  grid: true,
  xAxis: { label: 'x', domain: [-6, 6] },
  yAxis: { label: 'y', domain: [-2, 2] },
  data: [
    { fn: 'sin(x)' },
    { fn: 'cos(x)' }
  ]
})plot",
             "function-plot"},
            {QCoreApplication::translate("MainWindow", "pyplot"), "import numpy as np\nimport matplotlib.pyplot as plt\n\nx = np.linspace(0, 2 * np.pi, 200)\nplt.plot(x, np.sin(x), label='sin(x)')\nplt.legend()\nplt.grid(True)\nplt.show()", "pyplot"}};
    for (const auto &diagram: functionPlots) {
        functionPlotMenu->addAction(diagram.title, this, [this, diagram] {
            if (!documentNote(currentNoteId())) return;
            ensureEditable();
            auto cursor = editor_->textCursor();
            cursor.beginEditBlock();
            cursor.insertText("\n\n```" + diagram.language + "\n" + diagram.source + "\n```\n\n");
            cursor.endEditBlock();
            editor_->setTextCursor(cursor);
            editor_->setFocus();
        });
    }
    layout->addWidget(more);
    syntaxActions_.append(more);
    auto *modes = new QWidget(toolbar_);
    modes->setProperty("alignRight", true);
    modes->setObjectName("viewModes");
    auto *modeLayout = row(modes, 0, 0, 8);
    editMode_ = button({}, "editMode", modes);
    editMode_->setIcon(icon("edit"));
    editMode_->setIconSize(QSize(18, 18));
    editMode_->setToolTip(QCoreApplication::translate("MainWindow", "源码编辑"));
    livePreviewMode_ = button({}, "livePreviewMode", modes);
    livePreviewMode_->setIcon(icon("live-preview"));
    livePreviewMode_->setIconSize(QSize(18, 18));
    livePreviewMode_->setToolTip(QCoreApplication::translate("MainWindow", "即写即看"));
    previewMode_ = button({}, "previewMode", modes);
    previewMode_->setIcon(icon("preview"));
    previewMode_->setIconSize(QSize(18, 18));
    previewMode_->setToolTip(QCoreApplication::translate("MainWindow", "预览"));
    splitMode_ = button({}, "splitMode", modes);
    splitMode_->setIcon(icon("split"));
    splitMode_->setIconSize(QSize(18, 18));
    splitMode_->setToolTip(QCoreApplication::translate("MainWindow", "分屏"));
    auto *group = new QButtonGroup(modes);
    for (auto *mode: {editMode_, livePreviewMode_, previewMode_, splitMode_}) {
        mode->setProperty("mode", true);
        mode->setCheckable(true);
        group->addButton(mode);
        modeLayout->addWidget(mode);
    }
    auto *fullScreen = button({}, "fullScreenPreview", modes);
    fullScreen->setProperty("mode", true);
    fullScreen->setIcon(icon("fullscreen"));
    fullScreen->setIconSize(QSize(18, 18));
    fullScreen->setToolTip(tr("全屏 (Esc 退出)"));
    fullScreen->setAccessibleName(tr("全屏"));
    modeLayout->addWidget(fullScreen);
    connect(fullScreen, &QPushButton::clicked, this, [this] { setFullScreenPreview(true); });
    layout->addWidget(modes);
    connect(editMode_, &QPushButton::clicked, this, [this] { setViewMode(ViewMode::Edit); });
    connect(livePreviewMode_, &QPushButton::clicked, this, [this] { setViewMode(ViewMode::LivePreview); });
    connect(previewMode_, &QPushButton::clicked, this, [this] { setPreview(true); });
    connect(splitMode_, &QPushButton::clicked, this, [this] { setViewMode(ViewMode::Split); });
}

QString EditorWorkspace::currentNoteId() const {
    return suspended_ ? QString() : tabs_->tabData(tabs_->currentIndex()).toString();
}

Note *EditorWorkspace::documentNote(const QString &id) {
    auto it = externalFiles_.find(id);
    return it == externalFiles_.end() ? store_.note(id) : &it.value();
}

void EditorWorkspace::openExternalFile(const QString &path) {
    const QFileInfo info(path);
    const auto canonicalPath = info.canonicalFilePath();
    if (!info.isFile()) return;
    for (auto &book: store_.notebooks) {
        if (book.type == "todo") continue;
        const auto relative = QDir(book.path).relativeFilePath(info.absoluteFilePath());
        // Restored tabs usually belong to a directory already enumerated at startup.
        for (const auto &note: book.notes) {
            if (!note.folder && note.path == relative) {
                openNote(note.id);
                return;
            }
        }
        if (book.type == "normal" && !QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../")) {
            QString error;
            if (!NotebookStore::loadDirectory(book, QFileInfo(relative).path(), &error)) {
                QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法打开文件"), error);
                return;
            }
            emit directoryLoaded();
        }
        for (const auto &note: book.notes) {
            if (!note.folder && QFileInfo(QDir(book.path).filePath(note.path)).canonicalFilePath() == canonicalPath) {
                openNote(note.id);
                return;
            }
        }
    }
    const auto id = QUrl::fromLocalFile(canonicalPath).toString();
    if (!externalFiles_.contains(id)) {
        Note note{id, {}, info.fileName(), {}, false, {}, canonicalPath};
        externalFiles_.insert(id, note);
    }
    openNote(id);
}

QString EditorWorkspace::noteDirectory(const QString &id) {
    if (externalFiles_.contains(id)) return QFileInfo(externalFiles_[id].path).absolutePath();
    const auto *note = store_.note(id);
    const auto *book = store_.owner(id);
    if (!note || !book) return {};
    return note->path.isEmpty() ? book->path : QFileInfo(book->path + '/' + note->path).absolutePath();
}

void EditorWorkspace::openLocalLink(const QUrl &url) {
    const QFileInfo target(url.toLocalFile());
    if (!target.exists()) {
        QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法打开链接"), QCoreApplication::translate("MainWindow", "链接目标不存在：%1").arg(target.filePath()));
        return;
    }
    const auto path = target.canonicalFilePath();
    if (NotebookStore::isEbook(path)) {
        openExternalFile(path);
        return;
    }
    for (auto &book: store_.notebooks) {
        if (book.type == "todo") continue;
        if (book.type == "normal" && target.isFile()) {
            const auto parent = QDir(book.path).relativeFilePath(QFileInfo(path).absolutePath());
            if (parent != "." && parent != ".." && !parent.startsWith("../") && !QDir::isAbsolutePath(parent)
                && !book.loadedDirectories.contains(parent)) {
                QString error;
                if (!NotebookStore::loadDirectory(book, parent, &error)) {
                    QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法打开文件"), error);
                    return;
                }
                emit directoryLoaded();
            }
        }
        for (const auto &note: book.notes) {
            if (note.folder || QFileInfo(book.path + '/' + note.path).canonicalFilePath() != path) continue;
            const auto bookId = book.id;
            const auto noteId = note.id;
            const auto mode = viewMode_;
            emit notebookRequested(bookId);
            openNote(noteId);
            setViewMode(mode);
            if (preview_) preview_->scrollToAnchor(url.fragment(QUrl::FullyDecoded));
            return;
        }
    }
    if (!QDesktopServices::openUrl(url)) {
        QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法打开链接"), QCoreApplication::translate("MainWindow", "无法打开链接目标：%1").arg(target.filePath()));
    }
}

void EditorWorkspace::openNote(const QString &id, bool edit) {
    const auto *owner = store_.owner(id);
    if (owner && owner->type == "todo") return;
    for (int index = 0; index < tabs_->count(); ++index) {
        if (tabs_->tabData(index).toString() == id) {
            tabs_->setCurrentIndex(index);
            if (edit) ensureEditable();
            return;
        }
    }
    auto *note = documentNote(id);
    if (!note || note->folder) return;
    if (restoringSession_ && !NotebookStore::isEbook(note->path)) {
        deferredTabs_.insert(id);
    } else if (!prepareDocument(id)) return;
    {
        const QSignalBlocker blocker(tabs_);
        const int index = tabs_->addTab(note->title);
        tabs_->setTabData(index, id);
        tabs_->setTabToolTip(index, note->title);
        tabs_->setCurrentIndex(index);
    }
    emit currentDocumentChanged(false);
    if (edit) ensureEditable();
}

bool EditorWorkspace::prepareDocument(const QString &id) {
    const auto *owner = store_.owner(id);
    auto *note = documentNote(id);
    if (!note) return false;
    const auto path = owner ? QDir(owner->path).filePath(note->path) : note->path;
    if (owner && owner->type == "ebook" && !note->contentLoaded) {
        QString error;
        if (!NotebookStore::readIndexedFile(*note, path, &error)) {
            QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法打开文件"), error);
            return false;
        }
    } else if ((owner && owner->type == "normal") || externalFiles_.contains(id)) {
        QString error;
        if (!note->contentDirty && !NotebookStore::readFile(*note, path, &error, {}, true)) {
            externalFiles_.remove(id);
            QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法打开文件"), error);
            return false;
        }
    }
    if (note->kind == Note::Kind::Ebook) {
        const auto canonical = QFileInfo(path).canonicalFilePath();
        for (int index = 0; index < tabs_->count(); ++index) {
            auto *reader = readers_.value(tabs_->tabData(index).toString());
            if (reader && reader->filePath() == canonical) {
                tabs_->setCurrentIndex(index);
                return false;
            }
        }
        auto *reader = new EbookReader(canonical, pages_);
        connect(reader, &EbookReader::outlineChanged, this, [this, id] {
            if (currentNoteId() == id) refreshOutline();
        });
        connect(reader, &EbookReader::viewChanged, this, [this, id] {
            if (currentNoteId() == id) updateBookPosition();
        });
        readers_.insert(id, reader);
        pages_->addWidget(reader);
    }
    if (note->kind == Note::Kind::Unsupported || (note->kind == Note::Kind::Image && !QImageReader(path).canRead())) {
        QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法打开文件"),
                             QCoreApplication::translate("MainWindow", "无法打开此类型的文件：%1").arg(note->title));
        return false;
    }
    return true;
}

void EditorWorkspace::showTabMenu(const QPoint &position) {
    const int index = tabs_->tabAt(position);
    if (index < 0) return;
    const auto id = tabs_->tabData(index).toString();
    const auto *note = documentNote(id);
    const auto *book = store_.owner(id);
    if (!note) return;
    const auto path = book ? (note->path.isEmpty() ? QString() : QDir(book->path).absoluteFilePath(note->path)) : note->path;
    const auto bookId = book ? book->id : QString();
    QMenu menu(this);
    auto *copyRelativePath = menu.addAction(QCoreApplication::translate("MainWindow", "复制相对路径"), this, [relativePath = note->path] {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(relativePath));
    });
    copyRelativePath->setEnabled(book && !path.isEmpty());
    auto *copyPath = menu.addAction(QCoreApplication::translate("MainWindow", "复制绝对路径"), this, [path] {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
    });
    copyPath->setEnabled(!path.isEmpty());
    auto *openPath = menu.addAction(QCoreApplication::translate("MainWindow", "打开路径"), this, [path] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    openPath->setEnabled(!path.isEmpty());
    auto *locate = menu.addAction(QCoreApplication::translate("MainWindow", "定位节点"), this, [this, index, id, bookId] {
        emit notebookRequested(bookId);
        tabs_->setCurrentIndex(index);
        emit locateRequested(id);
    });
    locate->setEnabled(book);
    menu.addSeparator();
    menu.addAction(QCoreApplication::translate("MainWindow", "全部保存"), this, [this] { if (resolveSaveConflicts()) save_(); });
    menu.addAction(QCoreApplication::translate("MainWindow", "关闭标签"), this, [this, index] { closeTab(index); });
    const auto closeTabs = [this, id](bool keepTarget) {
        const bool dirty = hasUnsavedDocuments();
        if (dirty && !save_()) return;
        {
            const QSignalBlocker blocker(tabs_);
            for (int tab = tabs_->count() - 1; tab >= 0; --tab) {
                const auto noteId = tabs_->tabData(tab).toString();
                if (keepTarget && noteId == id) continue;
                tabs_->removeTab(tab);
                removeEditor(noteId);
            }
        }
        emit currentDocumentChanged(dirty);
        scheduleHeapTrim();
    };
    auto *closeOthers = menu.addAction(QCoreApplication::translate("MainWindow", "关闭其他标签"), this, [closeTabs] { closeTabs(true); });
    closeOthers->setEnabled(tabs_->count() > 1);
    menu.addAction(QCoreApplication::translate("MainWindow", "关闭所有标签"), this, [closeTabs] { closeTabs(false); });
    menu.exec(tabs_->mapToGlobal(position));
}

bool EditorWorkspace::hasUnsavedDocuments() {
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto *note = documentNote(tabs_->tabData(index).toString());
        if (note && note->contentDirty) return true;
    }
    return false;
}

void EditorWorkspace::closeTab(int index) {
    const bool dirty = hasUnsavedDocuments();
    if (dirty && !save_()) return;
    const auto id = tabs_->tabData(index).toString();
    {
        const QSignalBlocker blocker(tabs_);
        tabs_->removeTab(index);
    }
    removeEditor(id);
    emit currentDocumentChanged(dirty);
    scheduleHeapTrim();
}

void EditorWorkspace::scheduleHeapTrim() {
#if defined(__GLIBC__)
    if (heapTrimTimer_) heapTrimTimer_->start();
#endif
}

void EditorWorkspace::deactivateEditor() {
    ++modeSwitchToken_;
    if (editorSessions_.contains(activeEditorId_)) {
        auto &previous = editorSessions_[activeEditorId_];
        if (markdownEditor_) {
            markdownEditor_->clearScrollAnchor();
            previous.verticalScroll = editor_->verticalScrollBar()->value();
            previous.horizontalScroll = editor_->horizontalScrollBar()->value();
            markdownEditor_->setRenderingActive(false);
            markdownEditor_->setPyplotContext({}, {});
            markdownEditor_->setObjectName("inactiveMarkdownEditor");
            editor_->setObjectName("inactiveEditor");
        }
    }
    previewTimer_->stop();
    if (preview_) preview_->cancelPyplot();
    activeEditorId_.clear();
    markdownEditor_ = nullptr;
    editor_ = nullptr;
}

void EditorWorkspace::trackEdits(const QString &id, QTextDocument *document) {
    connect(document, &QTextDocument::contentsChange, this, [this, id, document](int position, int removed, int added) {
        if (syncingDocument_ || (!removed && !added)) return;
        auto *note = documentNote(id);
        if (!note) return;
        auto &content = note->content;
        // Standalone text without an outline needs no second buffer for search or preview.
        // Keep the document authoritative until a save or encoding conversion needs a snapshot.
        if (note->kind == Note::Kind::Text && externalFiles_.contains(id) && note->format.lineEndings.isEmpty() &&
            (!note->contentLoaded || (added != removed && !supportsSourceOutline(note->path)))) {
            content.clear();
            note->contentLoaded = false;
        } else if (position + removed > content.size() || content.size() - removed + added != document->characterCount() - 1) {
            // A document reset may include the implicit final paragraph separator.
            const auto text = document->toPlainText();
            if (content == text) return;
            TextEncoding::updateText(content, text, note->format);
        } else {
            QTextCursor cursor(document);
            cursor.setPosition(position);
            cursor.setPosition(position + added, QTextCursor::KeepAnchor);
            auto inserted = cursor.selectedText();
            inserted.replace(QChar::ParagraphSeparator, '\n').replace(QChar::LineSeparator, '\n').replace(QChar::Nbsp, ' ');
            const auto previous = QStringView(content).mid(position, removed);
            if (previous == inserted) return;
            if (!note->format.lineEndings.isEmpty() && (previous.contains('\n') || inserted.contains('\n'))) {
                TextEncoding::updateText(content, document->toPlainText(), note->format);
            } else {
                content.replace(position, removed, inserted);
            }
        }
        markEdited(id);
    });
}

void EditorWorkspace::markEdited(const QString &id) {
    if (syncingDocument_) return;
    auto *note = documentNote(id);
    if (!note) return;
    if (!note->contentDirty) {
        note->contentDirty = true;
        for (int index = 0; index < tabs_->count(); ++index) {
            if (tabs_->tabData(index).toString() == id) tabs_->setTabIcon(index, icon("dirty"));
        }
    }
    if (currentNoteId() == id) {
        updateStatus();
        if (note->kind == Note::Kind::Text) {
            if (note->contentLoaded && !note->largeText) outlineTimer_->start();
        } else if (viewMode_ == ViewMode::Preview || viewMode_ == ViewMode::Split) {
            preview_->cancelPyplot();
            previewTimer_->start();
        }
    }
    emit saveRequested();
}

void EditorWorkspace::addGitMenu(QMenu *menu, const QString &id, QAbstractScrollArea *editor) {
    const auto *note = documentNote(id);
    if (!note || note->path.isEmpty()) return;
    const auto *book = store_.owner(id);
    const auto path = book ? QDir(book->path).absoluteFilePath(note->path) : note->path;
    const bool site = book && book->type == "site";
    // Site documents can have generated front matter above the editable body.
    const int offset = site ? static_cast<int>(StaticSite::postSource(*note).count('\n') - note->content.count('\n')) : 0;
    GitMenu::addEditor(menu, editor, path, offset, [this, id, site, editor] {
        const auto *current = documentNote(id);
        if (!current || !current->contentDirty) return QString();
        if (site) return QString::fromUtf8(StaticSite::postSource(*current));
        if (auto *plain = qobject_cast<PlainTextEditor *>(editor)) return plain->toPlainText();
        return qobject_cast<QTextEdit *>(editor)->toPlainText();
    }, [this, id] {
        const auto *current = documentNote(id);
        return current && (!current->contentDirty || save_());
    });
}

void EditorWorkspace::activatePlainText(const QString &id) {
    auto *editor = textEditors_.value(id);
    const auto *note = documentNote(id);
    if (!editor) {
        auto *large = note->largeText ? new LargeTextEditor(note->largeText, pages_) : nullptr;
        auto *plain = large ? large : new PlainTextEditor(pages_);
        connect(plain, &PlainTextEditor::preparingMenu, this, [this, id, plain](QMenu *menu) { addGitMenu(menu, id, plain); });
        editor = plain;
        editor->setObjectName("plainTextEditor");
        textEditors_.insert(id, editor);
        pages_->addWidget(editor);
        // Settle the viewport width before laying out a potentially large document.
        pages_->setCurrentWidget(editor);
        if (large) {
            connect(large, &LargeTextEditor::edited, this, [this, id] { markEdited(id); });
            connect(large, &LargeTextEditor::storageError, this, [this](const QString &error) {
                QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法保存笔记"), error);
            }, Qt::QueuedConnection);
        } else {
            auto *highlighter = new SourceHighlighter(editor->document(), note->path, Theme::isDark());
            connect(highlighter, &SourceHighlighter::outlineReady, this, [this, id] {
                if (currentNoteId() == id && !outlineTimer_->isActive()) refreshOutline();
            });
            editor->document()->setPlainText(note->content);
            editor->moveCursor(QTextCursor::Start);
            trackEdits(id, editor->document());
            connect(editor->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, id, editor] {
                if (currentNoteId() == id) syncOutlineToLine(topVisibleLine(editor));
            });
        }
    } else {
        pages_->setCurrentWidget(editor);
    }
    const auto *owner = store_.owner(id);
    editor->document()->setMetaInformation(QTextDocument::DocumentTitle, owner ? QDir(owner->path).filePath(note->path) : note->path);
}

MarkdownEditor *EditorWorkspace::ensureEditor(const QString &id) {
    auto it = editorSessions_.find(id);
    if (it == editorSessions_.end()) return nullptr;
    if (it->editor) return it->editor;
    const auto *note = documentNote(id);
    if (!note) return nullptr;
    auto *documentEditor = new MarkdownEditor(editors_);
    auto *textEdit = documentEditor->getTextEdit();
    textEdit->setPlaceholderText(QCoreApplication::translate("MainWindow", "开始书写 Markdown..."));
    textEdit->setProperty("noteId", id);
    connect(documentEditor, &MarkdownEditor::preparingMenu, this, [this, id, textEdit](QMenu *menu) { addGitMenu(menu, id, textEdit); });
    const auto *owner = store_.owner(id);
    textEdit->document()->setMetaInformation(QTextDocument::DocumentTitle, owner ? QDir(owner->path).filePath(note->path) : note->path);
    it->editor = documentEditor;
    editors_->addWidget(documentEditor);
    connect(documentEditor, &MarkdownEditor::imageDirectoryRequested, this, [this, id](QString *directory) {
        const auto *book = store_.owner(id);
        const auto *current = documentNote(id);
        if (!book || book->type != "site" || !current) return;
        auto source = QString::fromUtf8(StaticSite::postSource(*current));
        QJsonObject metadata;
        QString error;
        if (!FrontMatter::parse(source, metadata, &error)) metadata = current->metadata;
        auto slug = NotebookStore::sanitized(metadata["slug"].toString());
        if (slug.isEmpty()) slug = QFileInfo(current->path).completeBaseName();
        *directory = QDir(*directory).filePath(slug);
    });
    connect(textEdit, &QTextEdit::undoAvailable, this, [this, id](bool available) {
        if (activeEditorId_ == id) undo_->setEnabled(available && viewMode_ != ViewMode::Preview);
    });
    connect(textEdit, &QTextEdit::redoAvailable, this, [this, id](bool available) {
        if (activeEditorId_ == id) redo_->setEnabled(available && viewMode_ != ViewMode::Preview);
    });
    connect(documentEditor, &MarkdownEditor::settingsChanged, this, [this, documentEditor] {
        for (const auto &session: editorSessions_) {
            if (session.editor && session.editor != documentEditor) session.editor->reloadSettings();
        }
    });
    connect(documentEditor, &vte::VMarkdownEditor::headingsUpdated, this,
            [this, id, textEdit](const QVector<vte::md::HeadingInfo> &headings, bool) {
                if (!editorSessions_.contains(id)) return;
                auto &cached = editorSessions_[id].headings;
                cached.clear();
                for (const auto &heading: headings) {
                    cached.append({heading.m_title, heading.m_level, textEdit->document()->findBlock(heading.m_startPos).blockNumber()});
                }
                if (activeEditorId_ == id) refreshOutline();
            });
    connect(documentEditor, &MarkdownEditor::pyplotError, this, [this, id](const QString &error) {
        if (activeEditorId_ == id) showStatus(error);
    });
    documentEditor->setBasePath(noteDirectory(id));
    documentEditor->setText(note->content);
    trackEdits(id, textEdit->document());
    connect(textEdit->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, id, documentEditor] {
        if (activeEditorId_ != id || documentEditor->isRestoringScrollAnchor()) return;
        const int topLine = documentEditor->topSourceLine();
        syncOutlineToLine(topLine);
        if (viewMode_ == ViewMode::Split && !syncingPreviewScroll_ && !documentEditor->hasScrollAnchor()) {
            preview_->scrollToLine(topLine);
        }
    });
    if (activeEditorId_ == id) {
        markdownEditor_ = documentEditor;
        editor_ = textEdit;
        markdownEditor_->setPyplotContext(pyplotRoot(id), noteDirectory(id));
        markdownEditor_->setObjectName("markdownEditor");
        editor_->setObjectName("editor");
        editors_->setCurrentWidget(markdownEditor_);
    } else {
        documentEditor->setRenderingActive(false);
        documentEditor->setObjectName("inactiveMarkdownEditor");
        textEdit->setObjectName("inactiveEditor");
    }
    return documentEditor;
}

bool EditorWorkspace::syncPreviewHeadings(const QString &id) {
    if (!preview_ || id.isEmpty()) return false;
    auto it = editorSessions_.find(id);
    if (it == editorSessions_.end() || it->editor) return false;
    const auto *note = documentNote(id);
    if (!note || note->kind != Note::Kind::Markdown || !preview_->matchesDocument(note->content, note->id)) return false;
    const auto items = preview_->headings();
    QVector<Heading> parsed;
    parsed.reserve(items.size());
    for (const auto &entry: items) {
        const auto map = entry.toMap();
        parsed.append({map.value("title").toString(), map.value("level").toInt(), map.value("line").toInt()});
    }
    const bool same = it->headings.size() == parsed.size()
        && std::equal(it->headings.cbegin(), it->headings.cend(), parsed.cbegin(),
                      [](const Heading &a, const Heading &b) {
                          return a.title == b.title && a.level == b.level && a.line == b.line;
                      });
    if (same) return false;
    it->headings = std::move(parsed);
    return true;
}

void EditorWorkspace::activateEditor(const QString &id) {
    if (activeEditorId_ == id) return;
    deactivateEditor();
    if (!editorSessions_.contains(id)) editorSessions_.insert(id, EditorSession{});
    auto &session = editorSessions_[id];
    activeEditorId_ = id;
    ++modeSwitchToken_;
    if (session.mode != ViewMode::Preview && !session.editor) ensureEditor(id);
    markdownEditor_ = session.editor;
    editor_ = markdownEditor_ ? markdownEditor_->getTextEdit() : nullptr;
    if (markdownEditor_) {
        markdownEditor_->setPyplotContext(pyplotRoot(id), noteDirectory(id));
        undo_->setEnabled(editor_->document()->isUndoAvailable() && session.mode != ViewMode::Preview);
        redo_->setEnabled(editor_->document()->isRedoAvailable() && session.mode != ViewMode::Preview);
        markdownEditor_->setObjectName("markdownEditor");
        editor_->setObjectName("editor");
        editors_->setCurrentWidget(markdownEditor_);
    } else {
        undo_->setEnabled(false);
        redo_->setEnabled(false);
    }
    setViewMode(session.mode);
    // Layout changes on show can scroll QTextEdit to its caret. Restore the
    // viewport after that layout without moving the retained cursor/selection.
    QTimer::singleShot(0, this, [this, id, vertical = session.verticalScroll, horizontal = session.horizontalScroll] {
        if (activeEditorId_ != id) return;
        const QScopedValueRollback<bool> guard(syncingPreviewScroll_, true);
        if (editor_) {
            editor_->verticalScrollBar()->setValue(vertical);
            editor_->horizontalScrollBar()->setValue(horizontal);
        }
        if (preview_ && (viewMode_ == ViewMode::Preview || viewMode_ == ViewMode::Split)) {
            preview_->scrollToLine(viewMode_ == ViewMode::Split && markdownEditor_ ? markdownEditor_->topSourceLine() : editorSessions_[id].previewLine);
        }
        syncOutlineToLine(currentSourceLine());
    });
}

void EditorWorkspace::setSearchNotebook(const QString &id) {
    if (searchNotebookId_ == id) return;
    bool unloaded = false;
    // Keep buffers closed during a search available until its results are cleared.
    if (auto *book = store_.notebook(searchNotebookId_); book && (book->type == "normal" || book->type == "ebook")) {
        QSet<QString> open;
        for (int i = 0; i < tabs_->count(); ++i) open.insert(tabs_->tabData(i).toString());
        for (auto &note: book->notes) {
            if (note.contentLoaded && !note.path.isEmpty() && !open.contains(note.id)) {
                note.unloadText();
                unloaded = true;
            }
        }
    }
    searchNotebookId_ = id;
    if (unloaded) scheduleHeapTrim();
}

void EditorWorkspace::removeEditor(const QString &id) {
    deferredTabs_.remove(id);
    delete readers_.take(id);
    collapsedOutlineItems_.remove(id);
    if (imageId_ == id) {
        imageId_.clear();
        imagePixmap_ = {};
        imageScale_ = 0;
        updateImage();
    }
    if (auto *editor = textEditors_.take(id)) {
        pages_->removeWidget(editor);
        delete editor;
    }
    if (sourceOutlineId_ == id) {
        sourceOutlineId_.clear();
        sourceOutlinePath_.clear();
        sourceOutlineContent_.clear();
        sourceOutlineWatcher_->setFuture({});
    }
    if (const auto *book = store_.owner(id); book && (book->type == "normal" || book->type == "ebook") && book->id != searchNotebookId_) {
        if (auto *note = store_.note(id); !note->path.isEmpty()) note->unloadText();
    }
    externalFiles_.remove(id);
    if (!editorSessions_.contains(id)) return;
    auto session = editorSessions_.take(id);
    if (activeEditorId_ == id) {
        activeEditorId_.clear();
        markdownEditor_ = nullptr;
        editor_ = nullptr;
    }
    if (session.editor) {
        editors_->removeWidget(session.editor);
        disconnect(session.editor, nullptr, this, nullptr);
        disconnect(session.editor->getTextEdit(), nullptr, this, nullptr);
        disconnect(session.editor->getTextEdit()->verticalScrollBar(), nullptr, this, nullptr);
        delete session.editor;
    }
}

void EditorWorkspace::setPreview(bool enabled) {
    setFullScreenPreview(false);
    setViewMode(enabled ? ViewMode::Preview : lastEditMode_);
}

void EditorWorkspace::ensureEditable() {
    if (viewMode_ == ViewMode::Preview) setPreview(false);
    else if (!activeEditorId_.isEmpty() && !markdownEditor_)
        ensureEditor(activeEditorId_);
}

void EditorWorkspace::setFullScreenPreview(bool enabled) {
    if (fullScreenPreview_ == enabled) return;
    const auto *note = documentNote(currentNoteId());
    if (enabled && (!note || note->kind != Note::Kind::Markdown || activeEditorId_.isEmpty())) return;
    fullScreenPreview_ = enabled;
    tabs_->parentWidget()->setVisible(!enabled);
    toolbar_->setVisible(!enabled && note && note->kind == Note::Kind::Markdown);
    status_->parentWidget()->setVisible(!enabled);
    emit fullScreenPreviewChanged(enabled);
    if (viewMode_ == ViewMode::Preview && preview_) preview_->setFocus();
    else if (markdownEditor_)
        markdownEditor_->setFocus();
}

void EditorWorkspace::setViewMode(ViewMode mode) {
    const auto *note = documentNote(currentNoteId());
    if (!note || note->kind != Note::Kind::Markdown || activeEditorId_.isEmpty()) return;
    const auto oldMode = viewMode_;
    const auto sessionMode = editorSessions_[activeEditorId_].mode;
    const int line = (sessionMode == ViewMode::Preview || !markdownEditor_) ? editorSessions_[activeEditorId_].previewLine
                                                                            : markdownEditor_->topSourceLine();
    const bool modeChanged = mode != sessionMode;
    const quint64 switchToken = modeChanged ? ++modeSwitchToken_ : modeSwitchToken_;
    const QScopedValueRollback<bool> guard(syncingPreviewScroll_, true);
    bool queryingPreview = false;
    if (modeChanged && preview_ && (sessionMode == ViewMode::Preview || sessionMode == ViewMode::Split)
        && preview_->matchesDocument(note->content, note->id)) {
        queryingPreview = preview_->querySyncLine(sessionMode == ViewMode::Split,
                [this, id = activeEditorId_, mode, switchToken, initialLine = line](int liveLine) {
                    if (switchToken != modeSwitchToken_ || activeEditorId_ != id || viewMode_ != mode) return;
                    const int resolved = liveLine >= 0 ? liveLine : initialLine;
                    editorSessions_[id].previewLine = resolved;
                    const QScopedValueRollback<bool> syncGuard(syncingPreviewScroll_, true);
                    if (mode != ViewMode::Preview && markdownEditor_ && resolved != initialLine
                        && markdownEditor_->scrollAnchorLine() == initialLine) {
                        markdownEditor_->anchorScrollToLine(resolved);
                    }
                    if (preview_ && (mode == ViewMode::Preview || mode == ViewMode::Split)) {
                        preview_->scrollToLine(resolved);
                    }
                    syncOutlineToLine(resolved);
                });
    }
    viewMode_ = mode;
    const bool editing = mode != ViewMode::Preview;
    const bool showsPreview = mode == ViewMode::Preview || mode == ViewMode::Split;
    if (editing) {
        lastEditMode_ = mode;
        if (!markdownEditor_) ensureEditor(activeEditorId_);
    }
    for (auto *action: syntaxActions_) action->setEnabled(editing);
    undo_->setEnabled(editing && editor_ && editor_->document()->isUndoAvailable());
    redo_->setEnabled(editing && editor_ && editor_->document()->isRedoAvailable());
    if (markdownEditor_) {
        if (editing) {
            markdownEditor_->setViewModes(mode == ViewMode::Split, mode == ViewMode::LivePreview);
        } else {
            markdownEditor_->clearScrollAnchor();
        }
        markdownEditor_->setRenderingActive(editing);
    }
    editMode_->setChecked(mode == ViewMode::Edit);
    livePreviewMode_->setChecked(mode == ViewMode::LivePreview);
    previewMode_->setChecked(mode == ViewMode::Preview);
    splitMode_->setChecked(mode == ViewMode::Split);
    editors_->setVisible(editing);
    editorSessions_[activeEditorId_].mode = mode;
    if (showsPreview && !preview_) createPreview();
    if (preview_) preview_->setVisible(showsPreview);
    pages_->setCurrentIndex(1);
    if (mode == ViewMode::Split && oldMode != ViewMode::Split) {
        // Include the newly visible splitter handle before laying out the preview.
        editorSplitter_->refresh();
        editorSplitter_->setSizes({editorSplitter_->width() / 2, editorSplitter_->width() / 2});
    }
    if (showsPreview) {
        preview_->setMarkdown(note->content, note->id, noteDirectory(note->id), pyplotRoot(note->id));
        syncPreviewHeadings(activeEditorId_);
    } else {
        previewTimer_->stop();
    }
    if (modeChanged) {
        editorSessions_[activeEditorId_].previewLine = line;
        if (editing && markdownEditor_) markdownEditor_->anchorScrollToLine(line);
        if (showsPreview && !queryingPreview) preview_->scrollToLine(line);
        syncOutlineToLine(line);
    }
    updateStatus();
}

void EditorWorkspace::refreshOutline() {
    if (suspended_) return;
    outlineLines_.clear();
    outline_->clear();
    if (auto *reader = readers_.value(currentNoteId())) {
        reader->populateOutline(outline_);
        outlineHint_->setText(tr("本书暂无目录"));
        applyOutlineFilter();
        return;
    }
    outlineTitle_->show();
    pageNumber_->hide();
    zoomControls_->hide();
    const auto *note = documentNote(currentNoteId());
    if (note && note->kind == Note::Kind::Text) {
        if (!supportsSourceOutline(note->path)) {
            showSourceOutline({});
            return;
        }
        const auto *editor = textEditors_.value(note->id);
        const auto *highlighter = editor ? editor->document()->findChild<SourceHighlighter *>() : nullptr;
        const bool shared = highlighter && highlighter->providesOutline(note->path);
        if (shared && highlighter->outline().supported) {
            showSourceOutline(highlighter->outline());
            return;
        }
        const bool matches = note->id == sourceOutlineId_ && note->path == sourceOutlinePath_ && note->content == sourceOutlineContent_;
        if (!shared && matches && sourceOutlineWatcher_->isFinished()) {
            showSourceOutline(sourceOutlineWatcher_->result());
            return;
        }
        outlineHint_->setText(tr("正在解析源码..."));
        outlineHint_->show();
        if (shared) return;
        if (sourceOutlineWatcher_->isRunning()) {
            if (!matches) outlineTimer_->start();
            return;
        }
        sourceOutlineId_ = note->id;
        sourceOutlinePath_ = note->path;
        sourceOutlineContent_ = note->content;
        sourceOutlineWatcher_->setFuture(QtConcurrent::run(&SourceOutline::parse, sourceOutlinePath_, sourceOutlineContent_));
        return;
    }
    outlineHint_->setText(note ? QCoreApplication::translate("MainWindow", "本文暂无标题") : QCoreApplication::translate("MainWindow", "打开一篇笔记后自动生成大纲"));
    if (note && note->kind == Note::Kind::Markdown && editorSessions_.contains(note->id)) {
        QList<QPair<int, QTreeWidgetItem *>> parents;
        QHash<QString, int> headingOccurrences;
        for (const auto &heading: editorSessions_[note->id].headings) {
            while (!parents.isEmpty() && parents.last().first >= heading.level) parents.removeLast();
            auto *item = new QTreeWidgetItem;
            item->setText(0, heading.title);
            item->setData(0, Qt::UserRole, heading.line);
            outlineLines_.insert(heading.line, item);
            const auto key = QString::number(heading.level) + ':' + heading.title;
            item->setData(0, Qt::UserRole + 1, "heading:" + key + ':' + QString::number(headingOccurrences[key]++));
            if (parents.isEmpty()) outline_->addTopLevelItem(item);
            else
                parents.last().second->addChild(item);
            parents.append({heading.level, item});
        }
    }
    applyOutlineFilter();
}

void EditorWorkspace::applyOutlineFilter() {
    const auto query = outlineFilter_->text().trimmed().toCaseFolded();
    const auto matches = [&query](const QString &text) {
        if (query.isEmpty()) return true;
        const auto candidate = text.toCaseFolded();
        int matched = 0;
        for (const auto ch: candidate) {
            if (matched < query.size() && ch == query.at(matched)) ++matched;
        }
        return matched == query.size();
    };
    const auto collapsed = collapsedOutlineItems_.value(currentNoteId());
    const QSignalBlocker blocker(outline_);
    std::function<bool(QTreeWidgetItem *)> filterItem = [&](QTreeWidgetItem *item) {
        bool childVisible = false;
        for (int index = 0; index < item->childCount(); ++index) {
            const bool visible = filterItem(item->child(index));
            childVisible = childVisible || visible;
        }
        const bool visible = matches(item->text(0)) || childVisible;
        item->setHidden(!visible);
        if (item->childCount()) item->setExpanded(query.isEmpty() ? !collapsed.contains(item->data(0, Qt::UserRole + 1).toString()) : childVisible);
        return visible;
    };
    bool anyVisible = false;
    for (int index = 0; index < outline_->topLevelItemCount(); ++index) {
        const bool visible = filterItem(outline_->topLevelItem(index));
        anyVisible = anyVisible || visible;
    }
    if (!query.isEmpty() && outline_->topLevelItemCount() > 0) outlineHint_->setText(QCoreApplication::translate("MainWindow", "没有匹配的大纲"));
    outlineHint_->setVisible(outline_->topLevelItemCount() == 0 || (!query.isEmpty() && !anyVisible));
    // Rebuilding the outline drops its current item, so restore it from the body position.
    outlineSyncLine_ = -1;
    if (readers_.contains(currentNoteId())) updateBookPosition();
    else syncOutlineToLine(currentSourceLine());
}

void EditorWorkspace::updateBookPosition() {
    const auto *reader = readers_.value(currentNoteId());
    if (!reader) return;
    const int count = reader->pageCount();
    outlineTitle_->setVisible(count == 0);
    pageNumber_->setVisible(count > 0);
    const auto zoom = reader->zoomFactor();
    zoomControls_->setVisible(zoom > 0);
    zoomPercent_->setText(QStringLiteral("%1%").arg(qRound(zoom * 100)));
    const int position = reader->outlinePosition();
    if (count > 0) {
        const QSignalBlocker blocker(pageNumber_);
        pageNumber_->setRange(1, count);
        pageNumber_->setSuffix(QStringLiteral(" / %1").arg(count));
        pageNumber_->setValue(position + 1);
    }
    syncOutlineToLine(position);
}

int EditorWorkspace::currentSourceLine() const {
    if (auto *textEditor = textEditors_.value(currentNoteId())) return topVisibleLine(textEditor);
    if (activeEditorId_.isEmpty()) return -1;
    if (viewMode_ == ViewMode::Preview || !markdownEditor_) return editorSessions_.value(activeEditorId_).previewLine;
    return markdownEditor_->topSourceLine();
}

void EditorWorkspace::syncOutlineToLine(int line) {
    if (line < 0 || syncingOutline_ || line == outlineSyncLine_) return;
    outlineSyncLine_ = line;
    auto it = outlineLines_.upperBound(line);
    auto *target = it == outlineLines_.begin() ? nullptr : std::prev(it).value();
    while (target && target->isHidden()) target = target->parent();
    for (auto *parent = target ? target->parent() : nullptr; parent; parent = parent->parent()) {
        if (parent->isHidden() || !parent->isExpanded()) target = parent;
    }
    if (target == outline_->currentItem()) return;
    const QScopedValueRollback<bool> guard(syncingOutline_, true);
    outline_->setCurrentItem(target);
    if (target) outline_->scrollToItem(target, QAbstractItemView::EnsureVisible);
}

void EditorWorkspace::revealOutlineItem(QTreeWidgetItem *item) {
    if (auto *reader = readers_.value(currentNoteId())) {
        reader->openOutlineTarget(item->data(0, Qt::UserRole + 2));
        return;
    }
    const int line = item->data(0, Qt::UserRole).toInt();
    // Keep the focus on the clicked entry: the scroll below must not move the highlight.
    const QScopedValueRollback<bool> guard(syncingOutline_, true);
    if (auto *textEditor = textEditors_.value(currentNoteId())) {
        const auto block = textEditor->document()->findBlockByNumber(line);
        if (!block.isValid()) return;
        textEditor->setTextCursor(QTextCursor(block));
        textEditor->setFocus();
        textEditor->centerCursor();
        return;
    }
    if (activeEditorId_.isEmpty()) return;
    ++modeSwitchToken_;
    if (markdownEditor_) markdownEditor_->clearScrollAnchor();
    editorSessions_[activeEditorId_].previewLine = line;
    const QScopedValueRollback<bool> scrollGuard(syncingPreviewScroll_, true);
    if (viewMode_ == ViewMode::Preview) {
        if (preview_) preview_->scrollToLine(line);
    } else if (editor_ && markdownEditor_) {
        editor_->setTextCursor(QTextCursor(editor_->document()->findBlockByNumber(line)));
        editor_->setFocus();
        markdownEditor_->scrollToSourceLine(line);
        if (viewMode_ == ViewMode::Split && preview_) preview_->scrollToLine(line);
    }
}

void EditorWorkspace::showSourceOutline(const SourceOutline::Result &result) {
    const QSignalBlocker blocker(outline_);
    outlineLines_.clear();
    outline_->clear();
    QVector<QTreeWidgetItem *> items;
    items.reserve(result.symbols.size());
    const bool dark = Theme::isDark();
    for (const auto &symbol: result.symbols) {
        auto *item = new QTreeWidgetItem;
        const auto kind = SourceOutline::kindName(symbol.kind);
        item->setText(0, symbol.name);
        switch (symbol.kind) {
            case SourceOutline::Kind::Class:
            case SourceOutline::Kind::Type:
                item->setForeground(0, QColor(dark ? "#c084fc" : "#8656b8"));
                break;
            case SourceOutline::Kind::Function:
            case SourceOutline::Kind::Method:
                item->setForeground(0, QColor(dark ? "#60a5fa" : "#2563b5"));
                break;
            case SourceOutline::Kind::Variable:
            case SourceOutline::Kind::Field:
                item->setForeground(0, QColor(dark ? "#34d399" : "#167863"));
                break;
            case SourceOutline::Kind::Section:
            case SourceOutline::Kind::Namespace:
                item->setForeground(0, QColor(dark ? "#94a3b8" : "#63748b"));
                break;
            case SourceOutline::Kind::Enum:
                item->setForeground(0, QColor(dark ? "#fbbf24" : "#a25f1b"));
                break;
        }
        item->setToolTip(0, symbol.name + '\n' + kind + " · " + tr("第 %1 行").arg(symbol.line + 1));
        item->setData(0, Qt::UserRole, symbol.line);
        QStringList scope{symbol.name};
        for (int parent = symbol.parent; parent >= 0; parent = result.symbols[parent].parent) scope.prepend(result.symbols[parent].name);
        item->setData(0, Qt::UserRole + 1, QString::number(static_cast<int>(symbol.kind)) + ':' + scope.join("::"));
        items.append(item);
    }
    QList<QTreeWidgetItem *> roots;
    for (int index = 0; index < items.size(); ++index) {
        const int parent = result.symbols[index].parent;
        if (parent < 0) roots.append(items[index]);
        else
            items[parent]->addChild(items[index]);
    }
    outline_->addTopLevelItems(roots);
    // A synthesized scope and its first member can share a line. Prefer the last
    // entry in tree order, as in Markdown outlines.
    for (QTreeWidgetItemIterator it(outline_); *it; ++it) outlineLines_.insert((*it)->data(0, Qt::UserRole).toInt(), *it);
    outlineHint_->setText(result.supported ? tr("暂无可识别的源码符号") : tr("此文件类型暂不支持源码大纲"));
    applyOutlineFilter();
}

void EditorWorkspace::updateStatus() {
    const auto *note = documentNote(currentNoteId());
    const bool text = note && !note->folder && (note->kind == Note::Kind::Markdown || note->kind == Note::Kind::Text);
    encoding_->setVisible(text);
    lineEnding_->setVisible(text);
    if (!text) return;
    encoding_->setText(QString::fromLatin1(note->format.name) + (note->format.bom ? QStringLiteral(" BOM") : QString()));
    lineEnding_->setText(TextEncoding::hasMixedLineEndings(note->format) ? tr("混合") : note->format.lineEnding == TextEncoding::LineEnding::CRLF ? QStringLiteral("CRLF")
                                                                                : note->format.lineEnding == TextEncoding::LineEnding::CR         ? QStringLiteral("CR")
                                                                                                                                                  : QStringLiteral("LF"));
    const auto modeLabel = note->kind == Note::Kind::Text ? QCoreApplication::translate("MainWindow", "编辑中")
            : viewMode_ == ViewMode::Split                ? QCoreApplication::translate("MainWindow", "分屏")
            : viewMode_ == ViewMode::Preview              ? QCoreApplication::translate("MainWindow", "预览")
            : viewMode_ == ViewMode::LivePreview          ? QCoreApplication::translate("MainWindow", "即写即看")
                                                          : QCoreApplication::translate("MainWindow", "编辑中");
    const auto *plain = textEditors_.value(note->id);
    const auto *document = plain ? plain->document() : editor_ ? editor_->document() : nullptr;
    const auto lines = note->largeText ? note->largeText->lineCount() : document ? document->blockCount() : note->content.count('\n') + 1;
    const auto characters = note->largeText ? note->largeText->size() : document ? document->characterCount() - 1 : note->content.size();
    status_->setText(QCoreApplication::translate("MainWindow", "%1 字 · %2 行 · %3").arg(characters).arg(lines).arg(modeLabel));
}

void EditorWorkspace::showLineEndingMenu() {
    const auto id = currentNoteId();
    const auto *note = documentNote(id);
    if (!note) return;
    QMenu menu(this);
    for (const auto ending: {TextEncoding::LineEnding::LF, TextEncoding::LineEnding::CRLF, TextEncoding::LineEnding::CR}) {
        const auto name = ending == TextEncoding::LineEnding::LF ? QStringLiteral("LF") : ending == TextEncoding::LineEnding::CRLF ? QStringLiteral("CRLF")
                                                                                                                                   : QStringLiteral("CR");
        auto *action = menu.addAction(name, this, [this, id, ending] {
            auto *current = documentNote(id);
            if (!current || (current->format.lineEnding == ending && !TextEncoding::hasMixedLineEndings(current->format))) return;
            current->format.lineEnding = ending;
            current->format.lineEndings.clear();
            current->contentDirty = true;
            for (int index = 0; index < tabs_->count(); ++index) {
                if (tabs_->tabData(index).toString() == id) tabs_->setTabIcon(index, icon("dirty"));
            }
            updateStatus();
            emit saveRequested();
        });
        action->setCheckable(true);
        action->setChecked(note->format.lineEnding == ending && !TextEncoding::hasMixedLineEndings(note->format));
    }
    menu.exec(lineEnding_->mapToGlobal(QPoint(0, lineEnding_->height())));
}

void EditorWorkspace::showEncodingMenu() {
    const auto *note = documentNote(currentNoteId());
    if (!note) return;
    QMenu menu(this);
    auto *reload = menu.addMenu(tr("以指定编码重新打开"));
    auto *convert = menu.addMenu(tr("切换保存编码"));
    reload->setEnabled(!note->path.isEmpty());
    for (const auto &name: {"UTF-8", "GBK", "UTF-16LE", "UTF-16BE", "UTF-32LE", "UTF-32BE"}) {
        reload->addAction(QString::fromLatin1(name), this, [this, name] { changeEncoding(name, true); });
        auto *action = convert->addAction(QString::fromLatin1(name), this, [this, name] { changeEncoding(name, false); });
        action->setCheckable(true);
        action->setChecked(note->format.name == name);
    }
    menu.exec(encoding_->mapToGlobal(QPoint(0, encoding_->height())));
}

void EditorWorkspace::changeEncoding(const QByteArray &encoding, bool reload) {
    const auto id = currentNoteId();
    auto *note = documentNote(id);
    if (!note) return;
    if (reload && note->contentDirty) {
        QMessageBox::warning(this, tr("切换编码"), tr("当前文件有未保存的修改，请先保存，再以指定编码重新打开。"));
        return;
    }
    auto changed = *note;
    QString error;
    if (reload) {
        const auto *book = store_.owner(id);
        const auto path = book ? QDir(book->path).filePath(note->path) : note->path;
        if (!NotebookStore::readFile(changed, path, &error, encoding) || (changed.kind != Note::Kind::Markdown && changed.kind != Note::Kind::Text)) {
            QMessageBox::warning(this, tr("切换编码"), error.isEmpty() ? tr("无法重新读取当前文本文件。") : error);
            return;
        }
        if (book && book->type == "site") TextEncoding::updateText(changed.content, StaticSite::postBody(changed.content), changed.format);
    } else {
        if (encoding == note->format.name) return;
        changed.format.name = encoding;
        changed.format.bom = encoding.startsWith("UTF-16") || encoding.startsWith("UTF-32");
        QByteArray bytes;
        if (!encodeDocument(changed, bytes, &error)) {
            QMessageBox::warning(this, tr("切换编码"), error);
            return;
        }
        changed.contentDirty = true;
    }
    *note = changed;
    if (reload) {
        const QScopedValueRollback<bool> guard(syncingDocument_, true);
        if (auto *large = qobject_cast<LargeTextEditor *>(textEditors_.value(id))) {
            large->setBuffer(note->largeText);
        } else if (auto *editor = textEditors_.value(id)) {
            const QSignalBlocker blocker(editor);
            editor->setPlainText(note->content);
        }
        if (editorSessions_.contains(id) && editorSessions_[id].editor) editorSessions_[id].editor->setText(note->content);
        refresh(false);
    } else {
        tabs_->setTabIcon(tabs_->currentIndex(), icon("dirty"));
        emit saveRequested();
    }
    updateStatus();
}

bool EditorWorkspace::reloadSiteFiles(const QStringList &roots) {
    for (auto &note: externalFiles_) {
        for (const auto &root: roots) {
            if (!note.path.startsWith(root + "/source/")) continue;
            QString error;
            if (!NotebookStore::readFile(note, note.path, &error)) {
                QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法保存笔记"), error);
                return false;
            }
            break;
        }
    }
    return true;
}

bool EditorWorkspace::encodeDocument(Note note, QByteArray &bytes, QString *error) const {
    if (note.largeText) return note.largeText->encode(nullptr, note.format, error);
    if (!note.contentLoaded) note.content = textEditors_.value(note.id)->toPlainText();
    return NotebookStore::fileContents(note, bytes, error);
}

bool EditorWorkspace::resolveSaveConflicts() {
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto id = tabs_->tabData(index).toString();
        auto *note = documentNote(id);
        if (!note || !note->contentDirty) continue;
        const auto hash = note->largeText ? note->largeText->revision().conflict : note->revision.conflict;
        if (hash.isEmpty()) continue;
        const auto *book = store_.owner(id);
        const auto path = book ? QDir(book->path).filePath(note->path) : note->path;
        const auto backup = NotebookStore::uniqueDirectory(QFileInfo(path).absolutePath(), QFileInfo(path).fileName() + ".bak");
        if (QMessageBox::question(this, tr("文件冲突"), tr("将磁盘上的版本备份到 %1，然后用当前编辑覆盖 %2 吗？").arg(backup, path),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return false;
        // The file watcher can rebuild the notebook while the dialog runs.
        note = documentNote(id);
        if (!note || !note->contentDirty) return false;
        QFile file(path);
        if (!file.copy(backup)) {
            QMessageBox::warning(this, tr("文件冲突"), file.errorString());
            return false;
        }
        AtomicFile::Revision saved{hash, {}};
        QString error;
        if (!saved.verify(backup, &error)) {
            QMessageBox::warning(this, tr("文件冲突"), error);
            return false;
        }
        // The write still checks this exact version immediately before commit.
        auto &revision = note->largeText ? note->largeText->revision() : note->revision;
        revision.original = hash;
        revision.conflict.clear();
    }
    return true;
}

bool EditorWorkspace::saveExternalFilesAndSync() {
    for (auto &note: externalFiles_) {
        if (!note.contentDirty) continue;
        QByteArray bytes;
        QString error;
        if (note.largeText) {
            if (!note.largeText->save(note.path, note.format, &error)) {
                QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法保存笔记"), error);
                return false;
            }
            note.contentDirty = false;
            continue;
        }
        if (!encodeDocument(note, bytes, &error)) {
            QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法保存笔记"), error);
            return false;
        }
        if (!AtomicFile::write(note.path, bytes, &error, &note.revision)) {
            QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "无法保存笔记"), error);
            return false;
        }
        note.contentDirty = false;
    }
    for (auto it = textEditors_.cbegin(); it != textEditors_.cend(); ++it) {
        const auto *note = documentNote(it.key());
        if (!note || !note->contentLoaded) continue;
        if (auto *large = qobject_cast<LargeTextEditor *>(it.value())) {
            const QScopedValueRollback<bool> guard(syncingDocument_, true);
            large->setBuffer(note->largeText);
            continue;
        }
        if (it.value()->toPlainText() == note->content) continue;
        const QScopedValueRollback<bool> guard(syncingDocument_, true);
        const QSignalBlocker blocker(it.value());
        const auto cursor = it.value()->textCursor();
        it.value()->setPlainText(note->content);
        auto restored = it.value()->textCursor();
        const int end = it.value()->document()->characterCount() - 1;
        restored.setPosition(qMin(cursor.anchor(), end));
        restored.setPosition(qMin(cursor.position(), end), QTextCursor::KeepAnchor);
        it.value()->setTextCursor(restored);
        if (it.key() == currentNoteId()) outlineTimer_->start();
    }
    for (auto it = editorSessions_.cbegin(); it != editorSessions_.cend(); ++it) {
        if (!it->editor) continue;
        const auto directory = noteDirectory(it.key());
        const auto *note = documentNote(it.key());
        if (note && it->editor->getText() != note->content) {
            const auto previous = it->editor->getTextEdit()->textCursor();
            const int anchor = previous.anchor();
            const int position = previous.position();
            const QScopedValueRollback<bool> guard(syncingDocument_, true);
            it->editor->setText(note->content);
            auto cursor = it->editor->getTextEdit()->textCursor();
            const int end = it->editor->document()->characterCount() - 1;
            cursor.setPosition(qMin(anchor, end));
            cursor.setPosition(qMin(position, end), QTextCursor::KeepAnchor);
            it->editor->getTextEdit()->setTextCursor(cursor);
        }
        if (it.key() == activeEditorId_) it->editor->setPyplotContext(pyplotRoot(it.key()), directory);
        if (it->editor->getBasePath() == directory) continue;
        it->editor->setBasePath(directory);
        it->editor->getPreviewMgr()->refreshPreview();
    }
    if (preview_ && (viewMode_ == ViewMode::Preview || viewMode_ == ViewMode::Split)) {
        if (const auto *note = documentNote(currentNoteId()); note && note->kind == Note::Kind::Markdown) {
            preview_->setMarkdown(note->content, note->id, noteDirectory(note->id), pyplotRoot(note->id));
            if (syncPreviewHeadings(note->id)) refreshOutline();
        }
    }
    for (int index = 0; index < tabs_->count(); ++index) {
        if (const auto *note = documentNote(tabs_->tabData(index).toString())) {
            tabs_->setTabText(index, note->title);
            tabs_->setTabToolTip(index, note->title);
            tabs_->setTabIcon(index, note->contentDirty ? icon("dirty") : QIcon());
        }
    }
    return true;
}

void EditorWorkspace::updateImage() {
    if (imagePixmap_.isNull()) {
        image_->resize(0, 0);
        image_->update();
        return;
    }
    const auto available = imageView_->maximumViewportSize();
    const auto scale = imageScale_ > 0 ? imageScale_ : qMin(1.0, qMin(qreal(available.width()) / imagePixmap_.width(), qreal(available.height()) / imagePixmap_.height()));
    image_->resize(qMax(1, qRound(imagePixmap_.width() * scale)), qMax(1, qRound(imagePixmap_.height() * scale)));
    image_->update();
}

bool EditorWorkspace::eventFilter(QObject *watched, QEvent *event) {
    if (image_ && watched == image_ && event->type() == QEvent::Paint) {
        QPainter painter(image_);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(image_->rect(), imagePixmap_);
        return true;
    }
    if (imageView_ && watched == imageView_->viewport() && event->type() == QEvent::Resize) updateImage();
    if (imageView_ && (watched == image_ || watched == imageView_->viewport()) && event->type() == QEvent::Wheel && !imagePixmap_.isNull()) {
        auto *wheel = dynamic_cast<QWheelEvent *>(event);
        if (wheel && wheel->modifiers().testFlag(Qt::ControlModifier)) {
            const int delta = wheel->angleDelta().y() != 0 ? wheel->angleDelta().y() : wheel->pixelDelta().y();
            if (delta == 0) {
                wheel->accept();
                return true;
            }
            const auto point = image_->mapFromGlobal(wheel->globalPosition().toPoint());
            const auto anchor = imageView_->viewport()->mapFromGlobal(wheel->globalPosition().toPoint());
            const auto previousScale = qreal(image_->width()) / imagePixmap_.width();
            imageScale_ = qBound(0.01, previousScale * std::pow(1.2, delta / 120.0), 8.0);
            updateImage();
            const auto ratio = imageScale_ / previousScale;
            imageView_->horizontalScrollBar()->setValue(qRound(point.x() * ratio) - anchor.x());
            imageView_->verticalScrollBar()->setValue(qRound(point.y() * ratio) - anchor.y());
            wheel->accept();
            return true;
        }
    }
    if (!suspended_ && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove || event->type() == QEvent::Drop)) {
        auto *target = qobject_cast<QWidget *>(watched);
        if (!target || (target != pages_ && !pages_->isAncestorOf(target))) return false;
        auto *drop = dynamic_cast<QDropEvent *>(event);
        if (!drop) return QWidget::eventFilter(watched, event);
        QStringList paths;
        for (const auto &url: drop->mimeData()->urls()) {
            if (!url.isLocalFile()) continue;
            const QFileInfo info(url.toLocalFile());
            if (!info.isFile()) continue;
            const auto mime = QMimeDatabase().mimeTypeForFile(info);
            if (NotebookStore::isEbook(info.filePath()) || info.size() == 0 || (mime.inherits("text/plain") && !mime.name().startsWith("image/"))) paths.append(info.filePath());
        }
        if (!paths.isEmpty()) {
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
            if (event->type() == QEvent::Drop) {
                for (const auto &path: paths) openExternalFile(path);
            }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void EditorWorkspace::refresh(bool suspended) {
    const auto *current = documentNote(currentNoteId());
    if (fullScreenPreview_ && (suspended || !current || current->kind != Note::Kind::Markdown || currentNoteId() != activeEditorId_)) setFullScreenPreview(false);
    suspended_ = suspended;
    if (suspended_) {
        if (markdownEditor_) markdownEditor_->setRenderingActive(false);
        previewTimer_->stop();
        outlineTimer_->stop();
        return;
    }
    const auto id = currentNoteId();
    if (deferredTabs_.remove(id) && !prepareDocument(id)) {
        removeDocuments({id});
        emit currentDocumentChanged();
        return;
    }
    const auto *note = documentNote(id);
    toolbar_->setVisible(!fullScreenPreview_ && note && note->kind == Note::Kind::Markdown);
    if (note && note->kind == Note::Kind::Markdown) {
        if (activeEditorId_ == id) setViewMode(viewMode_);
        else activateEditor(id);
    } else {
        deactivateEditor();
        if (auto *reader = readers_.value(id)) {
            pages_->setCurrentWidget(reader);
            status_->clear();
        } else if (note && note->kind == Note::Kind::Text) {
            activatePlainText(id);
        } else if (note && note->kind == Note::Kind::Image) {
            const auto *book = store_.owner(id);
            const auto path = book ? QDir(book->path).filePath(note->path) : note->path;
            QImageReader reader(path);
            reader.setAutoTransform(true);
            imagePixmap_ = QPixmap::fromImage(reader.read());
            imagePixmap_.setDevicePixelRatio(1);
            if (imageId_ != id) imageScale_ = 0;
            imageId_ = id;
            pages_->setCurrentWidget(imageView_);
            updateImage();
            status_->setText(imagePixmap_.isNull() ? reader.errorString() : QStringLiteral("%1 × %2").arg(imagePixmap_.width()).arg(imagePixmap_.height()));
        } else {
            pages_->setCurrentIndex(0);
            status_->clear();
        }
        if (preview_ && preview_->revision() > 0) preview_->setMarkdown({}, {});
    }
    updateStatus();
    refreshOutline();
}

void EditorWorkspace::restoreSession(const QStringList &ids, const QString &currentId) {
    QSignalBlocker blocker(this);
    restoringSession_ = true;
    for (const auto &id: ids) {
        const QUrl url(id);
        if (url.isLocalFile() && QFileInfo::exists(url.toLocalFile())) openExternalFile(url.toLocalFile());
        else
            openNote(id);
    }
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto id = tabs_->tabData(index).toString();
        const auto *reader = readers_.value(id);
        if (id == currentId || (reader && reader->filePath() == QFileInfo(QUrl(currentId).toLocalFile()).canonicalFilePath())) {
            tabs_->setCurrentIndex(index);
            break;
        }
    }
    restoringSession_ = false;
    blocker.unblock();
    if (tabs_->count()) emit currentDocumentChanged();
}

QStringList EditorWorkspace::openDocuments() const {
    QStringList ids;
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto id = tabs_->tabData(index).toString();
        const auto *book = store_.owner(id);
        const auto *note = store_.note(id);
        ids << (book && book->type == "normal" && note ? QUrl::fromLocalFile(QDir(book->path).filePath(note->path)).toString() : id);
    }
    return ids;
}

void EditorWorkspace::removeDocuments(const QSet<QString> &ids) {
    bool removed = false;
    {
        const QSignalBlocker blocker(tabs_);
        for (int index = tabs_->count() - 1; index >= 0; --index) {
            const auto id = tabs_->tabData(index).toString();
            if (!ids.contains(id)) continue;
            tabs_->removeTab(index);
            removeEditor(id);
            removed = true;
        }
    }
    if (removed) scheduleHeapTrim();
}

void EditorWorkspace::reloadSettings() {
    for (auto *editor: std::as_const(textEditors_)) {
        if (auto *highlighter = editor->document()->findChild<SourceHighlighter *>()) {
            highlighter->setDark(Theme::isDark());
        }
    }
    for (const auto &session: editorSessions_) {
        if (session.editor) session.editor->reloadSettings();
    }
    if (emptyIcon_) emptyIcon_->setPixmap(icon("ebook").pixmap(QSize(48, 48)));
    if (preview_) preview_->applyReaderSettings();
    refreshOutline();
}

void EditorWorkspace::showStatus(const QString &text) {
    status_->setText(text);
}

QString EditorWorkspace::pyplotRoot(const QString &id) const {
    const auto *owner = store_.owner(id);
    return owner ? owner->path : QString();
}
