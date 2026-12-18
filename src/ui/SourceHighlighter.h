#ifndef QSNOTE_SOURCEHIGHLIGHTER_H
#define QSNOTE_SOURCEHIGHLIGHTER_H

#include <QFutureWatcher>
#include <QHash>
#include <QTimer>
#include <SyntaxHighlighter>
#include <memory>
#include <tree_sitter/api.h>

// Keep KSyntaxHighlighting's lexical rules and supplement identifier roles with the AST.
class SourceHighlighter : public KSyntaxHighlighting::SyntaxHighlighter {
public:
    SourceHighlighter(QTextDocument *document, const QString &fileName, bool dark);

protected:
    void highlightBlock(const QString &text) override;
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &style) override;

private:
    struct Span {
        int start;
        int length;
        QColor color;
    };
    void updateSymbols();
    using Spans = QHash<int, QVector<Span>>;
    static Spans parseSymbols(const QString &source, const TSLanguage *grammar, const TSQuery *query, bool dark);
    static QColor colorFor(const QByteArray &capture, bool dark);

    bool dark_;
    QTimer timer_;
    Spans spans_;
    QFutureWatcher<Spans> watcher_;
    const TSLanguage *grammar_ = nullptr;
    std::shared_ptr<TSQuery> query_;
};

#endif
