#include "FindReplaceDialog.h"
#include "FlowLayout.h"
#include "LargeTextEditor.h"
#include "SearchResultsDock.h"
#include "UiStyle.h"
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QTabBar>
#include <QTextBlock>
#include <QTextEdit>
#include <QVBoxLayout>
#include <algorithm>

FindReplaceDialog::FindReplaceDialog(QWidget *preview, QTextCursor &cursor, std::function<void(int, int)> select)
    : FindReplaceDialog(preview, cursor.document(), [&cursor] { return cursor; }, [&cursor, select = std::move(select)](const QTextCursor &match) {
        cursor = match;
        select(match.selectionStart(), match.selectionEnd());
    }) {
    tabs_->setTabEnabled(1, false);
    connect(document_, &QTextDocument::contentsChanged, this, [this] {
        selectionOnly_->setChecked(false);
        selectionOnly_->setEnabled(false);
    });
    if (auto *results = preview->window()->findChild<SearchResultsDock *>()) {
        connect(results, &SearchResultsDock::matchActivated, this, [this](QTextDocument *document, int start, int end) {
            if (document != document_) return;
            selectMatch(start, end);
            editor_->setFocus();
        });
    }
}

FindReplaceDialog::FindReplaceDialog(QWidget *editor, QTextDocument *document, std::function<QTextCursor()> cursor, std::function<void(const QTextCursor &)> select)
    : QDialog(editor), large_(qobject_cast<LargeTextEditor *>(editor)), editor_(editor), document_(document), cursor_(std::move(cursor)), select_(std::move(select)) {
    setObjectName("findReplace");
    setWindowTitle(tr("查找和替换"));
    setWindowFlag(Qt::Tool);
    setMinimumWidth(560);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(12);
    tabs_ = new QTabBar(this);
    tabs_->setDrawBase(false);
    tabs_->addTab(tr("查找"));
    tabs_->addTab(tr("替换"));
    layout->addWidget(tabs_);
    auto *fields = new QFormLayout;
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setHorizontalSpacing(14);
    fields->setVerticalSpacing(10);
    fields->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    query_ = new QComboBox(this);
    replacement_ = new QComboBox(this);
    query_->setEditable(true);
    replacement_->setEditable(true);
    query_->setObjectName("findText");
    replacement_->setObjectName("replaceText");
    fields->addRow(tr("查找内容"), query_);
    fields->addRow(tr("替换为"), replacement_);
    layout->addLayout(fields);
    auto *optionsRow = new QWidget(this);
    auto *optionsLayout = new FlowLayout(optionsRow, 0, 12);
    case_ = new QCheckBox(tr("区分大小写"), optionsRow);
    whole_ = new QCheckBox(tr("全词匹配"), optionsRow);
    wrap_ = new QCheckBox(tr("循环查找"), optionsRow);
    selectionOnly_ = new QCheckBox(tr("仅在选区内"), optionsRow);
    case_->setObjectName("matchCase");
    whole_->setObjectName("wholeWord");
    wrap_->setObjectName("wrapAround");
    selectionOnly_->setObjectName("inSelection");
    wrap_->setChecked(true);
    for (auto *option: {case_, whole_, wrap_, selectionOnly_}) optionsLayout->addWidget(option);
    layout->addWidget(optionsRow);
    auto *modes = new QHBoxLayout;
    modes->setContentsMargins(0, 0, 0, 0);
    modes->setSpacing(10);
    mode_ = new QComboBox(this);
    mode_->setObjectName("searchMode");
    mode_->addItems({tr("普通"), tr("扩展（\\n、\\r、\\t、\\0、\\\\）"), tr("正则表达式")});
    modes->addWidget(new QLabel(tr("搜索模式"), this));
    modes->addWidget(mode_, 1);
    dot_ = new QCheckBox(tr(". 匹配换行"), this);
    dot_->setObjectName("dotMatchesNewline");
    dot_->setEnabled(false);
    modes->addWidget(dot_);
    layout->addLayout(modes);
    auto *hint = label(tr("正则替换支持 $1、\\1、${name} 捕获组；扩展模式支持转义字符。"), this, true);
    layout->addWidget(hint);
    auto *actionsRow = new QWidget(this);
    auto *actions = new FlowLayout(actionsRow, 0, 8);
    const QStringList labels = {tr("上一个"), tr("下一个"), tr("计数"), tr("在当前文档中查找全部"), tr("替换"), tr("全部替换")};
    QList<QPushButton *> buttons;
    for (int index = 0; index < labels.size(); ++index) {
        auto *actionButton = new QPushButton(labels[index], actionsRow);
        actionButton->setObjectName(QStringLiteral("findAction%1").arg(index));
        actionButton->setAutoDefault(false);
        actionButton->setCursor(Qt::PointingHandCursor);
        if (index == 1) setPrimaryButton(actionButton);
        actions->addWidget(actionButton);
        buttons.append(actionButton);
    }
    connect(buttons[0], &QPushButton::clicked, this, [this] { find(true); });
    connect(buttons[1], &QPushButton::clicked, this, [this] { find(false); });
    connect(buttons[2], &QPushButton::clicked, this, [this] {
        if (collect()) status_->setText(tr("%1 个匹配").arg(matches_.size()));
    });
    connect(buttons[3], &QPushButton::clicked, this, &FindReplaceDialog::showMatches);
    connect(buttons[4], &QPushButton::clicked, this, [this] { replace(false); });
    connect(buttons[5], &QPushButton::clicked, this, [this] { replace(true); });
    connect(query_->lineEdit(), &QLineEdit::returnPressed, this, [this] { find(false); });
    connect(replacement_->lineEdit(), &QLineEdit::returnPressed, this, [this] { replace(false); });
    connect(tabs_, &QTabBar::currentChanged, this, [this, fields, buttons](int index) {
        fields->setRowVisible(replacement_, index == 1);
        buttons[4]->setVisible(index == 1);
        buttons[5]->setVisible(index == 1);
        adjustSize();
    });
    fields->setRowVisible(replacement_, false);
    buttons[4]->hide();
    buttons[5]->hide();
    layout->addWidget(actionsRow);
    status_ = label({}, this, true);
    status_->setObjectName("findResult");
    status_->setMinimumHeight(20);
    layout->addWidget(status_);
    layout->addStretch();
    resize(600, sizeHint().height());
    connect(query_, &QComboBox::editTextChanged, this, &FindReplaceDialog::invalidate);
    for (auto *option: {case_, whole_, selectionOnly_, dot_}) connect(option, &QCheckBox::toggled, this, &FindReplaceDialog::invalidate);
    connect(mode_, &QComboBox::currentIndexChanged, this, [this](int index) {
        dot_->setEnabled(index == 2);
        invalidate();
    });
    if (large_) connect(large_, &LargeTextEditor::edited, this, &FindReplaceDialog::invalidate);
    else connect(document_, &QTextDocument::contentsChange, this, [this](int, int removed, int added) {
        if (removed || added) invalidate();
    });
    for (const bool replace: {false, true}) {
        auto *shortcut = new QShortcut(replace ? QKeySequence::Replace : QKeySequence::Find, this);
        connect(shortcut, &QShortcut::activated, this, [this, replace] { present(replace); });
    }
    for (auto *parent: {editor_, static_cast<QWidget *>(this)}) {
        for (const bool backward: {false, true}) {
            auto *shortcut = new QShortcut(backward ? QKeySequence(Qt::SHIFT | Qt::Key_F3) : QKeySequence(Qt::Key_F3), parent);
            shortcut->setContext(Qt::WidgetWithChildrenShortcut);
            connect(shortcut, &QShortcut::activated, this, [this, backward] { find(backward); });
        }
    }
    const auto history = QSettings().value("search/history").toStringList();
    for (const auto &entry : history) query_->addItem(entry);
    editor_->installEventFilter(this);
}

template<typename Editor> void FindReplaceDialog::openEditor(Editor *editor, bool replace) {
    auto *dialog = editor->template findChild<FindReplaceDialog *>(QString(), Qt::FindDirectChildrenOnly);
    if (!dialog) dialog = new FindReplaceDialog(editor, editor->document(), [editor] { return editor->textCursor(); }, [editor](const QTextCursor &cursor) {
        editor->setTextCursor(cursor);
        editor->ensureCursorVisible();
    });
    dialog->present(replace);
}

void FindReplaceDialog::openFor(QPlainTextEdit *editor, bool replace) { openEditor(editor, replace); }
void FindReplaceDialog::openFor(QTextEdit *editor, bool replace) { openEditor(editor, replace); }

QPair<int, int> FindReplaceDialog::selection() const {
    if (large_) return {static_cast<int>(qMin(large_->anchor(), large_->position())),
                        static_cast<int>(qMax(large_->anchor(), large_->position()))};
    const auto cursor = cursor_();
    return {cursor.selectionStart(), cursor.selectionEnd()};
}

void FindReplaceDialog::present(bool replace) {
    const auto cursor = cursor_();
    if (!isVisible()) {
        scope_ = cursor;
        const auto range = selection();
        scopeStart_ = range.first;
        scopeEnd_ = range.second;
        invalidate();
        selectionOnly_->setChecked(false);
        selectionOnly_->setEnabled(cursor.hasSelection());
        if (cursor.hasSelection() && !cursor.selectedText().contains(QChar::ParagraphSeparator)) query_->setEditText(cursor.selectedText());
    }
    tabs_->setCurrentIndex(replace && tabs_->isTabEnabled(1) ? 1 : 0);
    show();
    raise();
    activateWindow();
    query_->setFocus();
    query_->lineEdit()->selectAll();
}

bool FindReplaceDialog::eventFilter(QObject *watched, QEvent *event) {
    if (watched == editor_ && event->type() == QEvent::Hide) hide();
    return QDialog::eventFilter(watched, event);
}

TextSearch::Options FindReplaceDialog::options() const {
    return {static_cast<TextSearch::Mode>(mode_->currentIndex()), case_->isChecked(), whole_->isChecked(), dot_->isEnabled() && dot_->isChecked()};
}

void FindReplaceDialog::remember(QComboBox *field) {
    const auto text = field->currentText();
    if (!text.isEmpty() && field->findText(text) < 0) field->addItem(text);
}

void FindReplaceDialog::saveHistory() {
    QStringList history;
    history.reserve(query_->count());
    for (int index = 0; index < query_->count(); ++index) history.append(query_->itemText(index));
    while (history.size() > 100) history.removeLast();
    QSettings().setValue("search/history", history);
}

void FindReplaceDialog::invalidate() {
    matchesValid_ = false;
    matches_.clear();
    status_->clear();
    lastStart_ = lastEnd_ = -1;
}

bool FindReplaceDialog::collect() {
    if (matchesValid_) return true;
    const auto query = query_->currentText();
    if (query.isEmpty()) {
        status_->setText(tr("请输入查找内容"));
        return false;
    }
    const auto regex = TextSearch::expression(query, options());
    if (!regex.isValid()) {
        status_->setText(tr("正则表达式无效：%1").arg(regex.errorString()));
        return false;
    }
    remember(query_);
    saveHistory();
    const auto settings = options();
    const bool chunked = large_ && settings.mode == TextSearch::Mode::Normal;
    const auto text = chunked ? QString() : large_ ? large_->buffer().text(0, large_->buffer().size()) : document_->toPlainText();
    const qsizetype size = chunked ? large_->buffer().size() : text.size();
    qsizetype start = selectionOnly_->isChecked() ? (large_ ? scopeStart_ : scope_.selectionStart()) : 0;
    const auto end = selectionOnly_->isChecked() ? (large_ ? scopeEnd_ : scope_.selectionEnd()) : size;
    const auto ascii = [](QChar c) { return c.unicode() < 128; };
    const bool plain = settings.mode == TextSearch::Mode::Normal && !settings.wholeWord;
    const auto cs = settings.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    do {
        // Own matches starting in this chunk. Include context for word boundaries
        // and a literal crossing the right edge, keeping surrogate pairs intact.
        const auto limit = chunked ? qMin(end, start + 1024 * 1024) : end;
        qsizetype base = chunked ? qMax<qsizetype>(0, start - 2) : 0;
        const auto stop = chunked ? qMin(size, limit + query.size() + 2) : size;
        auto part = chunked ? large_->buffer().text(base, stop - base) : text;
        if (part.size() != stop - base) {
            matches_.clear();
            status_->setText(large_->buffer().errorString());
            return false;
        }
        if (base && part.front().isLowSurrogate()) {
            part.remove(0, 1);
            ++base;
        }
        if (stop < size && part.back().isHighSurrogate()) part.chop(1);
        qsizetype offset = start - base;
        if (chunked && offset < part.size() && part.at(offset).isLowSurrogate()) ++offset;
        // Keep PCRE's Unicode folding and word boundary semantics for non-ASCII searches.
        if (plain && (settings.caseSensitive || (std::all_of(query.cbegin(), query.cend(), ascii) && std::all_of(part.cbegin(), part.cend(), ascii)))) {
            while ((offset = part.indexOf(query, offset, cs)) >= 0 && base + offset < limit && base + offset + query.size() <= end) {
                matches_.append({static_cast<int>(base + offset), static_cast<int>(base + offset + query.size()), std::nullopt});
                offset += query.size();
            }
        } else {
            auto iterator = regex.globalMatch(part, offset);
            while (iterator.hasNext()) {
                const auto match = iterator.next();
                if (base + match.capturedStart() > limit || (chunked && base + match.capturedStart() == limit)) break;
                if (base + match.capturedEnd() <= end)
                    matches_.append({static_cast<int>(base + match.capturedStart()), static_cast<int>(base + match.capturedEnd()),
                                     chunked ? std::nullopt : std::optional(match)});
            }
        }
        start = matches_.isEmpty() ? limit : qMax<qsizetype>(limit, matches_.last().end);
    } while (start < end);
    matchesValid_ = true;
    return true;
}

void FindReplaceDialog::selectMatch(int start, int end) {
    lastStart_ = start;
    lastEnd_ = end;
    if (large_) return large_->selectRange(start, end);
    QTextCursor cursor(document_);
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    select_(cursor);
}

void FindReplaceDialog::find(bool backward) {
    if (!collect()) return;
    const auto range = selection();
    const int position = backward ? range.first : range.second;
    const auto begin = matches_.cbegin(), end = matches_.cend();
    const auto it = backward
            ? std::upper_bound(begin, end, position, [](int pos, const auto &match) { return pos < match.end; })
            : std::lower_bound(begin, end, position, [](const auto &match, int pos) { return match.start < pos; });
    int chosen = static_cast<int>(it - begin) - (backward ? 1 : 0);
    if (chosen >= 0 && chosen < matches_.size() && lastStart_ == position && lastEnd_ == position &&
        matches_.at(chosen).start == position && matches_.at(chosen).end == position)
        chosen += backward ? -1 : 1;
    if (chosen >= matches_.size()) chosen = -1;
    const bool wrapped = chosen < 0 && wrap_->isChecked() && !matches_.isEmpty();
    if (wrapped) chosen = backward ? static_cast<int>(matches_.size()) - 1 : 0;
    if (chosen < 0) {
        status_->setText(matches_.isEmpty() ? tr("未找到匹配内容") : tr("已到达搜索范围边界"));
        return;
    }
    selectMatch(matches_.at(chosen).start, matches_.at(chosen).end);
    status_->setText(tr("第 %1 / %2 个匹配%3").arg(chosen + 1).arg(matches_.size()).arg(wrapped ? tr("（已循环）") : QString()));
}

void FindReplaceDialog::replace(bool all) {
    if (!tabs_->isTabEnabled(1) || !collect()) return;
    remember(replacement_);
    auto matches = matches_;
    if (!all) {
        const auto range = selection();
        matches.clear();
        for (const auto &match: matches_) {
            if (match.start == range.first && match.end == range.second
                && (range.first != range.second || (lastStart_ == range.first && lastEnd_ == range.second))) {
                matches.append(match);
                break;
            }
        }
        if (matches.isEmpty()) {
            find(false);
            return;
        }
    }
    const auto replacement = replacement_->currentText();
    const auto mode = options().mode;
    if (large_ && !matches.isEmpty()) {
        const auto start = matches.first().start;
        const auto length = matches.last().end - start;
        const auto original = large_->buffer().text(start, length);
        if (original.size() != length) {
            status_->setText(large_->buffer().errorString());
            return;
        }
        QString updated;
        int offset = start;
        for (const auto &match : std::as_const(matches)) {
            updated += QStringView(original).mid(offset - start, match.start - offset);
            updated += match.captures ? TextSearch::replacement(replacement, mode, *match.captures) : replacement;
            offset = match.end;
        }
        if (!large_->replaceRange(start, length, updated)) return;
        if (selectionOnly_->isChecked()) scopeEnd_ += static_cast<int>(updated.size()) - length;
        if (!all) {
            lastStart_ = lastEnd_ = static_cast<int>(large_->position());
            find(false);
        }
        status_->setText(tr("已替换 %1 处").arg(matches.size()));
        return;
    }
    const int scopeStart = scope_.selectionStart();
    const int scopeEnd = scope_.selectionEnd();
    const int oldLength = document_->characterCount();
    QTextCursor edit(document_);
    edit.beginEditBlock();
    for (auto it = matches.crbegin(); it != matches.crend(); ++it) {
        edit.setPosition(it->start);
        edit.setPosition(it->end, QTextCursor::KeepAnchor);
        edit.insertText(it->captures ? TextSearch::replacement(replacement, mode, *it->captures) : replacement);
    }
    edit.endEditBlock();
    if (selectionOnly_->isChecked()) {
        scope_.setPosition(scopeStart);
        scope_.setPosition(scopeEnd + document_->characterCount() - oldLength, QTextCursor::KeepAnchor);
    }
    if (!all && !matches.isEmpty()) {
        select_(edit);
        // Skip the same empty match when the replacement inserts no characters.
        lastStart_ = lastEnd_ = edit.position();
        find(false);
    }
    status_->setText(tr("已替换 %1 处").arg(matches.size()));
}

void FindReplaceDialog::showMatches() {
    if (!collect()) return;
    auto *results = editor_->window()->findChild<SearchResultsDock *>();
    if (!results) return;
    const auto file = document_->metaInformation(QTextDocument::DocumentTitle);
    results->showResults(query_->currentText(), file.isEmpty() ? tr("当前文档") : file, document_, matches_, large_);
    status_->setText(tr("%1 个匹配").arg(matches_.size()));
    hide();
}
