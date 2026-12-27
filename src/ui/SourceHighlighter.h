#ifndef QSNOTE_SOURCEHIGHLIGHTER_H
#define QSNOTE_SOURCEHIGHLIGHTER_H

#include "core/SourceOutline.h"
#include <QFutureWatcher>
#include <QHash>
#include <QTimer>
#include <SyntaxHighlighter>
#include <memory>
#include <tree_sitter/api.h>

class SourceTree;

// Keep KSyntaxHighlighting's lexical rules and supplement identifier roles with the AST.
class SourceHighlighter : public KSyntaxHighlighting::SyntaxHighlighter {
    Q_OBJECT
public:
    SourceHighlighter(QTextDocument *document, const QString &fileName, bool dark);

    void setDark(bool dark);
    bool providesOutline(const QString &path) const;
    const SourceOutline::Result &outline() const { return outline_; }

signals:
    void outlineReady();

protected:
    void highlightBlock(const QString &text) override;
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &style) override;

private:
    struct Span {
        int start;
        int length;
        QColor color;
        bool operator==(const Span &other) const {
            return start == other.start && length == other.length && color == other.color;
        }
    };
    void updateSymbols();
    void applyPendingFormats();
    using Spans = QHash<int, QVector<Span>>;
    static Spans parseSymbols(const TSTree *tree, const TSQuery *query, bool dark);
    static QColor colorFor(const QByteArray &capture, bool dark);

    bool dark_;
    QTimer timer_;
    QTimer formatTimer_;
    QVector<int> pendingLines_;
    Spans spans_;
    struct Analysis {
        Spans spans;
        SourceOutline::Result outline;
    };
    int blockCount_ = 0;
    int firstDirty_ = 0;
    int lastDirty_ = -1;
    QFutureWatcher<Analysis> watcher_;
    SourceOutline::Result outline_;
    const TSLanguage *grammar_ = nullptr;
    std::shared_ptr<SourceTree> tree_;
    std::shared_ptr<TSQuery> query_;
};

#endif
