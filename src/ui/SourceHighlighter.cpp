#include "SourceHighlighter.h"
#include "core/CodeSyntaxHighlighter.h"
#include "core/SourceLanguage.h"
#include "core/SourceTree.h"
#include <Definition>
#include <Format>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QTextBlock>
#include <QTextDocument>
#include <Repository>
#include <Theme>
#include <QtConcurrentRun>

namespace {
QByteArray querySource(const QString &name) {
    QFile file(":/syntax/" + name + ".scm");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
}// namespace

SourceHighlighter::SourceHighlighter(QTextDocument *document, const QString &fileName, bool dark)
    : KSyntaxHighlighting::SyntaxHighlighter(document), dark_(dark) {
    auto &repository = CodeSyntaxHighlighter::repository();
    setTheme(repository.defaultTheme(dark ? KSyntaxHighlighting::Repository::DarkTheme : KSyntaxHighlighting::Repository::LightTheme));
    const auto language = SourceLanguage::forFile(fileName);
    auto definition = repository.definitionForFileName(fileName);
    if (!definition.isValid() && language.grammar) {
        static const QHash<QString, QString> extensions = {{"python", "py"}, {"javascript", "js"}, {"typescript", "ts"}, {"bash", "sh"}};
        definition = repository.definitionForFileName("source." + extensions.value(language.name, language.name));
    }
    setDefinition(definition);

    if (!language.grammar) {
        if (!definition.isValid()) setDocument(nullptr);
        return;
    }
    auto source = querySource(language.name);
    if (language.name == "cpp") source.prepend(querySource("c") + '\n');
    if (language.name == "typescript" || language.name == "tsx") source.prepend(querySource("javascript") + '\n');
    uint32_t errorOffset = 0;
    TSQueryError error = TSQueryErrorNone;
    query_.reset(ts_query_new(language.grammar, source.constData(), static_cast<uint32_t>(source.size()), &errorOffset, &error), ts_query_delete);
    if (!query_ || source.isEmpty()) {
        qWarning() << "Cannot load source highlighting query" << language.name << errorOffset << error;
        return;
    }
    grammar_ = language.grammar;
    tree_ = std::make_shared<SourceTree>(grammar_);
    connect(&watcher_, &QFutureWatcher<Analysis>::finished, this, [this, document] {
        if (timer_.isActive()) return; // A newer edit is waiting to be parsed.
        auto analysis = watcher_.future().takeResult();
        const auto previous = std::move(spans_);
        spans_ = std::move(analysis.spans);
        outline_ = std::move(analysis.outline);
        const int count = document->blockCount();
        // Apply from the top down to preserve lexical state across lines.
        for (int line = count - 1; line >= 0; --line) {
            if (!blockCount_ || (line >= firstDirty_ && line <= lastDirty_) || previous.value(line) != spans_.value(line))
                pendingLines_.append(line);
        }
        blockCount_ = count;
        firstDirty_ = count;
        lastDirty_ = -1;
        applyPendingFormats();
        emit outlineReady();
    });
    formatTimer_.setSingleShot(true);
    connect(&formatTimer_, &QTimer::timeout, this, &SourceHighlighter::applyPendingFormats);
    timer_.setSingleShot(true);
    timer_.setInterval(100);
    connect(&timer_, &QTimer::timeout, this, &SourceHighlighter::updateSymbols);
    connect(document, &QTextDocument::contentsChange, this, [this, document](int position, int removed, int added) {
        if (removed == 0 && added == 0) return;
        if (!pendingLines_.isEmpty()) {
            // Queued block numbers can shift. Include unfinished lines in the next parse.
            firstDirty_ = qMin(firstDirty_, pendingLines_.last());
            lastDirty_ = document->blockCount() - 1;
            pendingLines_.clear();
            formatTimer_.stop();
        }
        const int first = document->findBlock(position).blockNumber();
        firstDirty_ = qMin(firstDirty_, qMax(0, first));
        const int last = document->findBlock(position + added).blockNumber();
        if (document->blockCount() != blockCount_ || last < 0) lastDirty_ = document->blockCount() - 1;
        else lastDirty_ = qMax(lastDirty_, last);
        outline_ = {};
        timer_.start();
    });
    timer_.start();
}

void SourceHighlighter::applyPendingFormats() {
    QElapsedTimer slice;
    slice.start();
    while (!pendingLines_.isEmpty()) {
        rehighlightBlock(document()->findBlockByNumber(pendingLines_.takeLast()));
        if (slice.hasExpired(6)) {
            formatTimer_.start(1);
            break;
        }
    }
}

void SourceHighlighter::setDark(bool dark) {
    if (dark_ == dark || !document()) return;
    dark_ = dark;
    setTheme(CodeSyntaxHighlighter::repository().defaultTheme(dark ? KSyntaxHighlighting::Repository::DarkTheme : KSyntaxHighlighting::Repository::LightTheme));
    formatTimer_.stop();
    pendingLines_.clear();
    spans_.clear();
    if (tree_) {
        blockCount_ = 0;
        timer_.start();
    } else {
        rehighlight();
    }
}

bool SourceHighlighter::providesOutline(const QString &path) const {
    return grammar_ && grammar_ == SourceLanguage::forFile(path).grammar;
}

QColor SourceHighlighter::colorFor(const QByteArray &capture, bool dark) {
    if (capture == "type") return {dark ? "#4ec9b0" : "#267f99"};
    if (capture == "function") return {dark ? "#dcdcaa" : "#795e26"};
    if (capture == "property") return {dark ? "#9cdcfe" : "#0057ae"};
    return {dark ? "#c586c0" : "#af00db"};
}

void SourceHighlighter::updateSymbols() {
    // Parse one snapshot after a burst of edits, never once per highlighted line.
    if (watcher_.isRunning()) {
        timer_.start();
        return;
    }
    watcher_.setFuture(QtConcurrent::run([source = document()->toPlainText(), tree = tree_, query = query_, dark = dark_] {
        const auto *parsed = tree->parse(source);
        return Analysis{parseSymbols(parsed, query.get(), dark), SourceOutline::fromTree(parsed, source)};
    }));
}

SourceHighlighter::Spans SourceHighlighter::parseSymbols(const TSTree *tree, const TSQuery *query, bool dark) {
    Spans spans;
    if (tree) {
        const std::unique_ptr<TSQueryCursor, decltype(&ts_query_cursor_delete)> cursor(ts_query_cursor_new(), ts_query_cursor_delete);
        ts_query_cursor_exec(cursor.get(), query, ts_tree_root_node(tree));
        TSQueryMatch match;
        uint32_t index = 0;
        while (ts_query_cursor_next_capture(cursor.get(), &match, &index)) {
            const auto &capture = match.captures[index];
            const auto start = ts_node_start_point(capture.node);
            const auto end = ts_node_end_point(capture.node);
            if (start.row != end.row) continue;
            uint32_t length = 0;
            const auto *name = ts_query_capture_name_for_id(query, capture.index, &length);
            spans[static_cast<int>(start.row)].append({static_cast<int>(start.column / sizeof(char16_t)),
                                                       static_cast<int>((end.column - start.column) / sizeof(char16_t)),
                                                       colorFor(QByteArray(name, static_cast<int>(length)), dark)});
        }
    }
    return spans;
}

void SourceHighlighter::highlightBlock(const QString &text) {
    // For large sources, color the first screen immediately and combine the
    // remaining lexical work with the first semantic pass.
    if (tree_ && !blockCount_ && document()->blockCount() > 1000 && currentBlock().blockNumber() >= 128) return;
    if (definition().isValid()) KSyntaxHighlighting::SyntaxHighlighter::highlightBlock(text);
    const auto spans = spans_.constFind(currentBlock().blockNumber());
    if (spans == spans_.cend()) return;
    for (const auto &span: *spans) {
        auto style = format(span.start);
        style.setForeground(span.color);
        setFormat(span.start, span.length, style);
    }
}

void SourceHighlighter::applyFormat(int offset, int length, const KSyntaxHighlighting::Format &style) {
    KSyntaxHighlighting::SyntaxHighlighter::applyFormat(offset, length, style);
    if (style.textStyle() == KSyntaxHighlighting::Theme::Keyword || style.textStyle() == KSyntaxHighlighting::Theme::ControlFlow) {
        auto colored = format(offset);
        colored.setForeground(colorFor("keyword", dark_));
        setFormat(offset, length, colored);
    }
}
