#include "ArticleParser.h"
#include "CodeSyntaxHighlighter.h"
#include "MarkmapRenderer.h"
#include "MathRenderer.h"
#include "../../third_party/vtextedit/src/markdowneditor/cmarkadapter.h"

#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <houdini.h>

namespace {
// Only consider complete marker lines parsed as text, never fenced code.
// Blank their bytes for the block pass so lists can start at any ordinal.
void collectContainers(ParsedArticle &article, cmark_node *root, const LineOffsetTable &offsets, QByteArray &bytes) {
    static const QRegularExpression marker(R"(^(:{3,})[ \t]*(steps|alert-\w+)?[ \t]*$)");
    auto *it = cmark_iter_new(root);
    int opening = -1, width = 0;
    QString kind;
    for (auto event = cmark_iter_next(it); event != CMARK_EVENT_DONE; event = cmark_iter_next(it)) {
        auto *node = cmark_iter_get_node(it);
        if (event != CMARK_EVENT_ENTER || cmark_node_get_type(node) != CMARK_NODE_TEXT) continue;
        const int line = cmark_node_get_start_line(node) - 1;
        int start = 0, length = 0;
        if (!offsets.lineByteRange(line, start, length) || bytes.at(start) != ':') continue;
        const auto match = marker.match(QString::fromUtf8(bytes.constData() + start, length));
        if (!match.hasMatch()) continue;
        if (!match.captured(2).isEmpty()) {
            opening = line;
            width = int(match.capturedLength(1));
            kind = match.captured(2);
        } else if (opening >= 0 && match.capturedLength(1) >= width) {
            article.containers.append({kind, {}, offsets.lineStartQCharOffset(opening), offsets.lineEndQCharOffset(line), {}});
            for (int fence : {opening, line}) {
                offsets.lineByteRange(fence, start, length);
                std::fill_n(bytes.data() + start, length, ' ');
            }
            opening = -1;
        }
    }
    cmark_iter_free(it);
}

void resolveContainers(ParsedArticle &article, const QString &source) {
    static const QRegularExpression alert(R"(^>\s*\[!(note|tip|important|warning|caution)\][ \t]*(?:\r?\n|$))",
                                          QRegularExpression::CaseInsensitiveOption);
    int current = 0;
    const int count = int(article.containers.size());
    for (int index : article.nodes.constFirst().children) {
        const auto &block = article.nodes.at(index);
        while (current < count && article.containers.at(current).end <= block.start) ++current;
        if (current < count && article.containers.at(current).start < block.start) {
            auto &container = article.containers[current];
            container.blocks.append(index);
            if (container.kind != "steps" || block.listStart < 0) continue;
            for (int item : block.children) {
                const auto &entry = article.nodes.at(item);
                if (entry.children.isEmpty()) continue;
                const auto &paragraph = article.nodes.at(entry.children.first());
                for (int child : paragraph.children) {
                    const auto &part = article.nodes.at(child);
                    if (part.type == CMARK_NODE_SOFTBREAK) break;
                    if (part.type != CMARK_NODE_STRONG || part.children.isEmpty()) continue;
                    if (article.nodes.at(part.children.first()).text.startsWith(u'★')) article.keySteps.append(item);
                    break;
                }
            }
        } else if (block.type == CMARK_NODE_BLOCK_QUOTE) {
            const auto match = alert.match(source.mid(block.start, block.end - block.start));
            if (!match.hasMatch()) continue;
            const auto type = match.captured(1).toLower();
            article.containers.append({"alert-" + type, type.left(1).toUpper() + type.mid(1), block.start, block.end, block.children});
        }
    }
    std::sort(article.containers.begin(), article.containers.end(), [](const auto &a, const auto &b) { return a.start < b.start; });
}

void setRange(ArticleNode &item, cmark_node *node, const LineOffsetTable &offsets, const QString &source) {
    if (item.type == CMARK_NODE_HTML_BLOCK || item.type == CMARK_NODE_HTML_INLINE) {
        if (!resolveHtmlNodeSpan(source, node, offsets, item.start, item.end)) item.start = item.end = -1;
        return;
    }
    if (!cmarkNodeSpan(node, offsets, item.start, item.end)) return;
    const int line = cmark_node_get_start_line(node) - 1;
    if (!cmark_node_get_end_column(node)) {
        item.end = offsets.lineEndQCharOffset(cmark_node_get_end_line(node) - 1);
    }
    // The fork includes cell padding in the first literal. Trim only that edge.
    if (item.type == CMARK_NODE_TEXT && !cmark_node_previous(node)
        && cmark_node_get_type(cmark_node_parent(node)) == CMARK_NODE_TABLE_CELL) {
        while (item.start < item.end && source.at(item.start).isSpace()) ++item.start;
        while (!item.text.isEmpty() && item.text.front().isSpace()) item.text.remove(0, 1);
    }
    if (item.type >= CMARK_NODE_FIRST_INLINE && line + 1 == cmark_node_get_end_line(node)) {
        const int start = offsets.lineStartQCharOffset(line);
        if (start < source.size() && source.at(start) == '\t') {
            // A list continuation can consume a tab as part of its indentation.
            auto *parent = cmark_node_parent(node);
            while (parent && cmark_node_get_type(parent) >= CMARK_NODE_FIRST_INLINE) parent = cmark_node_parent(parent);
            if (cmark_node_get_type(parent) == CMARK_NODE_PARAGRAPH && line + 1 > cmark_node_get_start_line(parent)) {
                const int delta = 2 - cmark_node_get_start_column(parent);
                item.start = offsets.toDocPosition(line + 1, cmark_node_get_start_column(node) + delta);
                item.end = offsets.toDocPosition(line + 1, cmark_node_get_end_column(node) + delta + 1);
            }
        }
    }
    item.end = qBound(item.start, item.end, int(source.size()));
}

bool isEscapedAt(const QString &src, int pos) {
    int slashes = 0;
    for (int i = pos - 1; i >= 0 && src.at(i) == '\\'; --i) ++slashes;
    return (slashes % 2) == 1;
}

QString decodeInlineText(QString text) {
    if (text.contains('&') && text.contains(';')) {
        const auto bytes = text.toUtf8();
        cmark_strbuf buffer = CMARK_BUF_INIT(cmark_get_default_mem_allocator());
        houdini_unescape_html_f(&buffer, reinterpret_cast<const uint8_t *>(bytes.constData()), int(bytes.size()));
        text = QString::fromUtf8(reinterpret_cast<const char *>(buffer.ptr), buffer.size);
        cmark_strbuf_free(&buffer);
    }
    static const QRegularExpression escRe(QStringLiteral(R"(\\([!"#$%&'()*+,\-./:;<=>?@\[\\\]^_`{|}~]))"));
    return text.replace(escRe, QStringLiteral("\\1"));
}

void expandInlineText(ParsedArticle &article, cmark_node *node, int parent, const QString &source) {
    const auto &text = article.nodes.constLast();
    static const QRegularExpression trigger("[:;@^~<)%]");
    if (!text.text.contains(trigger)) return;
    const auto raw = source.mid(text.start, text.end - text.start);
    if (raw != text.text && decodeInlineText(raw) != text.text) return;
    for (auto *p = cmark_node_parent(node); p; p = cmark_node_parent(p)) {
        const auto type = cmark_node_get_type(p);
        if (type == CMARK_NODE_LINK || type == CMARK_NODE_WIKILINK || type == CMARK_NODE_IMAGE) return;
    }
    static const auto emoji = [] {
        QFile file(":/emoji.json");
        file.open(QIODevice::ReadOnly);
        return QJsonDocument::fromJson(file.readAll()).object();
    }();
    static const QRegularExpression pattern = [] {
        QStringList shortcuts;
        for (const auto &key : emoji.keys()) {
            if (!key.endsWith(':')) shortcuts.append(QRegularExpression::escape(key));
        }
        shortcuts.sort();
        std::reverse(shortcuts.begin(), shortcuts.end());
        return QRegularExpression(QStringLiteral(
            R"((?:^|(?<=[\s(（：，。；、【]))((?i:https?|ftp)://[a-zA-Z0-9.-]+(?::[0-9]+)?(?:[/?#](?:&amp;|[a-zA-Z0-9._~%+&=?#/:-]|\([^()\s]*\))*)?|[a-zA-Z0-9._+-]+@[a-zA-Z0-9.-]+\.[a-zA-Z]{2,})(?=$|[\s),!?，。；：、！？）】]|\.(?![a-zA-Z0-9])))"
            R"(|(?<![\\^])\^((?:\\ |[^\s^\\])+)\^(?!\^)|(?<![\\~])~((?:\\ |[^\s~\\])+)~(?!~))"
            R"(|(:[a-z0-9_+-]+:|(?<![^\p{P}\p{Z}\p{Cc}])(?:%1)(?![^\p{P}\p{Z}\p{Cc}])))"
            R"(|!\[([^\[\]]*)\]\(([^\s()]+) +=(?=[0-9x%]*%)((?:[0-9]+%?)?)x((?:[0-9]+%?)?)\))").arg(shortcuts.join('|')));
    }();
    auto matches = pattern.globalMatch(raw);
    if (!matches.hasNext()) return;

    const auto original = article.nodes.takeLast();
    article.nodes[parent].children.removeLast();
    auto append = [&](int owner, int start, int end, cmark_node_type type) {
        const int index = int(article.nodes.size());
        article.nodes[owner].children.append(index);
        auto &part = article.nodes.emplaceBack();
        part.type = type;
        part.start = original.start + start;
        part.end = original.start + end;
        if (type == CMARK_NODE_TEXT) part.text = decodeInlineText(raw.mid(start, end - start));
        return index;
    };
    int cursor = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        const int start = int(match.capturedStart());
        int end = int(match.capturedEnd());
        if (isEscapedAt(raw, start)) continue;
        if (cursor < start) append(parent, cursor, start, CMARK_NODE_TEXT);
        if (match.capturedStart(5) >= 0) {
            // cmark recognizes pixel dimensions, but leaves percentage sizes as text.
            const int index = append(parent, start, end, CMARK_NODE_IMAGE);
            article.nodes[index].url = match.captured(6);
            article.resources.append(index);
            article.images.insert(index, {match.captured(5), match.captured(7), match.captured(8)});
            cursor = end;
            continue;
        }
        if (match.capturedStart(4) >= 0) {
            const auto glyph = emoji.value(match.captured(4)).toString();
            if (glyph.isEmpty()) append(parent, start, end, CMARK_NODE_TEXT);
            else article.nodes[append(parent, start, end, CMARK_NODE_CUSTOM_INLINE)].text = glyph;
            cursor = end;
            continue;
        }
        if (match.capturedStart(1) < 0) {
            const bool sup = match.capturedStart(2) >= 0;
            auto &script = article.nodes[append(parent, start, end, CMARK_NODE_CUSTOM_INLINE)];
            script.script = sup ? ArticleNode::Script::Superscript : ArticleNode::Script::Subscript;
            script.text = match.captured(sup ? 2 : 3).replace("\\ ", " ");
            cursor = end;
            continue;
        }
        while (raw.at(end - 1) == '.') --end;
        const int index = append(parent, start, end, CMARK_NODE_LINK);
        auto url = decodeInlineText(raw.mid(start, end - start));
        if (!url.contains("://")) url.prepend("mailto:");
        article.nodes[index].url = url;
        article.resources.append(index);
        append(index, start, end, CMARK_NODE_TEXT);
        cursor = end;
    }
    if (cursor < raw.size()) append(parent, cursor, int(raw.size()), CMARK_NODE_TEXT);
}

struct MathSpan {
    int start = 0;
    int end = 0;
    ArticleNode::MathKind kind = ArticleNode::MathKind::Inline;
    QString tex;
};

bool looksLikeBracketMath(const QString &inner) {
    if (inner.isEmpty() || !MathRenderer::validate(inner)) return false;
    static const QRegularExpression hanRe(QStringLiteral("[\\p{Han}]"));
    static const QRegularExpression mathTokenRe(QStringLiteral(R"([\\^_=+\-*/<>|{}])"));
    if (hanRe.match(inner).hasMatch() && !mathTokenRe.match(inner).hasMatch()) return false;
    return true;
}

QList<MathSpan> scanMathSpans(const QString &source, int rangeStart, int rangeEnd,
                              const QList<QPair<int, int>> &forbidden) {
    QList<MathSpan> spans;
    auto inForbidden = [&](int pos) -> int {
        for (const auto &[fs, fe] : forbidden) {
            if (pos >= fs && pos < fe) return fe;
        }
        return -1;
    };
    auto overlapsForbidden = [&](int s, int e) -> bool {
        for (const auto &[fs, fe] : forbidden) {
            if (s < fe && fs < e) return true;
        }
        return false;
    };

    static const QRegularExpression shellVarRe(R"(^\{[A-Za-z_][A-Za-z0-9_]*\})");
    int i = rangeStart;
    while (i < rangeEnd) {
        if (const int skipTo = inForbidden(i); skipTo > i) {
            i = skipTo;
            continue;
        }
        const QChar ch = source.at(i);
        // 1. Display $$...$$
        if (ch == '$' && i + 1 < rangeEnd && source.at(i + 1) == '$' && !isEscapedAt(source, i)) {
            int j = i + 2;
            int close = -1;
            while (j + 1 < rangeEnd) {
                if (source.at(j) == '$' && source.at(j + 1) == '$' && !isEscapedAt(source, j)) {
                    close = j;
                    break;
                }
                ++j;
            }
            if (close > i + 2 && !overlapsForbidden(i, close + 2)) {
                const auto inner = source.mid(i + 2, close - (i + 2)).trimmed();
                if (!inner.isEmpty()) {
                    spans.append({i, close + 2, ArticleNode::MathKind::Display, inner});
                    i = close + 2;
                    continue;
                }
            }
            i += 2;
            continue;
        }
        // 2. Display \[...\]
        if (ch == '\\' && i + 1 < rangeEnd && source.at(i + 1) == '[' && !isEscapedAt(source, i)) {
            int j = i + 2;
            int close = -1;
            while (j + 1 < rangeEnd) {
                if (source.at(j) == '\\' && source.at(j + 1) == ']' && !isEscapedAt(source, j)) {
                    close = j;
                    break;
                }
                ++j;
            }
            if (close > i + 2 && !overlapsForbidden(i, close + 2)) {
                const auto inner = source.mid(i + 2, close - (i + 2)).trimmed();
                if (looksLikeBracketMath(inner)) {
                    spans.append({i, close + 2, ArticleNode::MathKind::Display, inner});
                    i = close + 2;
                    continue;
                }
            }
            i += 2;
            continue;
        }
        // 3. Inline \(...\)
        if (ch == '\\' && i + 1 < rangeEnd && source.at(i + 1) == '(' && !isEscapedAt(source, i)) {
            int j = i + 2;
            int close = -1;
            while (j + 1 < rangeEnd) {
                if (source.at(j) == '\\' && source.at(j + 1) == ')' && !isEscapedAt(source, j)) {
                    close = j;
                    break;
                }
                ++j;
            }
            if (close > i + 2 && !overlapsForbidden(i, close + 2)) {
                const auto inner = source.mid(i + 2, close - (i + 2)).trimmed();
                if (looksLikeBracketMath(inner)) {
                    spans.append({i, close + 2, ArticleNode::MathKind::Inline, inner});
                    i = close + 2;
                    continue;
                }
            }
            i += 2;
            continue;
        }
        // 4. Inline $...$ with strict disambiguation (matches article.js + texmath)
        if (ch == '$' && !isEscapedAt(source, i) && i + 1 < rangeEnd && source.at(i + 1) != '$'
            && !source.at(i + 1).isSpace()) {
            int j = i + 1;
            int close = -1;
            while (j < rangeEnd) {
                if (source.at(j) == '$' && !isEscapedAt(source, j)) {
                    close = j;
                    break;
                }
                ++j;
            }
            if (close > i + 1 && !source.at(close - 1).isSpace() && !overlapsForbidden(i, close + 1)) {
                const bool followedByDigit = (close + 1 < rangeEnd && source.at(close + 1).isDigit());
                const bool followedByShellVar = shellVarRe.match(source.mid(close + 1, qMin(64, rangeEnd - (close + 1)))).hasMatch();
                if (!followedByDigit && !followedByShellVar) {
                    const auto inner = source.mid(i + 1, close - (i + 1));
                    if (MathRenderer::validate(inner)) {
                        spans.append({i, close + 1, ArticleNode::MathKind::Inline, inner});
                        i = close + 1;
                        continue;
                    }
                }
            }
        }
        ++i;
    }
    return spans;
}

void resolveMathInContainer(ParsedArticle &article, int containerIdx, const QString &source,
                            QList<int> &references) {
    const auto &container = article.nodes.at(containerIdx);
    if (container.start < 0 || container.end <= container.start || container.end > source.size()) return;
    const auto raw = source.mid(container.start, container.end - container.start);
    if (!raw.contains('$') && !raw.contains("\\(") && !raw.contains("\\[") && !raw.contains("\\begin{")) return;

    // Check standalone raw \begin{env}...\end{env} display paragraph
    if (container.type == CMARK_NODE_PARAGRAPH) {
        const auto trimmed = raw.trimmed();
        static const QRegularExpression rawEnvRe(R"(^\\begin\{([A-Za-z*]+)\}[\s\S]*\\end\{\1\}$)");
        if (rawEnvRe.match(trimmed).hasMatch()) {
            const int base = containerIdx + 1;
            article.nodes.resize(base);
            article.nodes[containerIdx].children = {base};
            auto &mathNode = article.nodes.emplaceBack();
            mathNode.type = CMARK_NODE_CUSTOM_INLINE;
            mathNode.math = ArticleNode::MathKind::Display;
            mathNode.start = container.start;
            mathNode.end = container.end;
            mathNode.text = trimmed;
            return;
        }
    }

    // Keep already parsed formulas and other atomic inline nodes intact.
    QList<QPair<int, int>> forbidden;
    for (int i = containerIdx + 1; i < article.nodes.size(); ++i) {
        const auto &n = article.nodes.at(i);
        if (n.start < 0 || n.end <= n.start) continue;
        if (n.type == CMARK_NODE_CODE || n.type == CMARK_NODE_IMAGE || n.type == CMARK_NODE_HTML_INLINE
            || n.type == CMARK_NODE_FORMULA_INLINE
            || (n.type == CMARK_NODE_LINK && (source.at(n.start) == '[' || source.at(n.start) == '<'))) {
            forbidden.append({n.start, n.end});
        }
    }

    const auto spans = scanMathSpans(source, container.start, container.end, forbidden);
    if (spans.isEmpty()) return;

    // Standalone display math paragraph (e.g. \[ ... \] spanning multiple lines).
    if (container.type == CMARK_NODE_PARAGRAPH && spans.size() == 1
        && spans.constFirst().kind == ArticleNode::MathKind::Display
        && source.mid(container.start, spans.constFirst().start - container.start).trimmed().isEmpty()
        && source.mid(spans.constFirst().end, container.end - spans.constFirst().end).trimmed().isEmpty()) {
        const int base = containerIdx + 1;
        article.nodes.resize(base);
        article.nodes[containerIdx].children = {base};
        auto &mathNode = article.nodes.emplaceBack();
        mathNode.type = CMARK_NODE_CUSTOM_INLINE;
        mathNode.math = ArticleNode::MathKind::Display;
        mathNode.start = spans.constFirst().start;
        mathNode.end = spans.constFirst().end;
        mathNode.text = spans.constFirst().tex;
        return;
    }

    // Snapshot original descendants [containerIdx + 1 .. end) and rebuild in strict DFS order.
    const int base = containerIdx + 1;
    const QList<ArticleNode> oldNodes = article.nodes.mid(base);
    const auto oldRootChildren = article.nodes.at(containerIdx).children;

    QList<ArticleNode> rebuilt;
    QHash<int, int> oldToNew;
    auto copySubtree = [&](int oldIdx) -> int {
        // Iterative DFS copy of an untouched subtree from oldNodes into rebuilt.
        struct Frame {
            int oldIdx;
            int newIdx;
            int nextChild;
        };
        const int rootNew = base + static_cast<int>(rebuilt.size());
        rebuilt.append(oldNodes.at(oldIdx - base));
        rebuilt.last().children.clear();
        oldToNew.insert(oldIdx, rootNew);
        QList<Frame> stack{{oldIdx, rootNew, 0}};
        while (!stack.isEmpty()) {
            auto &top = stack.last();
            const auto &origChildren = oldNodes.at(top.oldIdx - base).children;
            if (top.nextChild >= origChildren.size()) {
                stack.removeLast();
                continue;
            }
            const int childOld = origChildren.at(top.nextChild++);
            const int childNew = base + static_cast<int>(rebuilt.size());
            rebuilt.append(oldNodes.at(childOld - base));
            rebuilt.last().children.clear();
            oldToNew.insert(childOld, childNew);
            rebuilt[top.newIdx - base].children.append(childNew);
            stack.append({childOld, childNew, 0});
        }
        return rootNew;
    };

    auto appendTextNode = [&](int s, int e) -> int {
        if (e <= s) return -1;
        const int idx = base + static_cast<int>(rebuilt.size());
        auto &n = rebuilt.emplaceBack();
        n.type = CMARK_NODE_TEXT;
        n.start = s;
        n.end = e;
        n.text = decodeInlineText(source.mid(s, e - s));
        return idx;
    };

    auto appendMathNode = [&](const MathSpan &span) -> int {
        const int idx = base + static_cast<int>(rebuilt.size());
        auto &n = rebuilt.emplaceBack();
        n.type = CMARK_NODE_CUSTOM_INLINE;
        n.math = span.kind;
        n.start = span.start;
        n.end = span.end;
        n.text = span.tex;
        return idx;
    };

    QList<int> newRootChildren;
    int spanIdx = 0;
    int emittedUpTo = container.start;
    for (int childOld : oldRootChildren) {
        const auto &child = oldNodes.at(childOld - base);
        if (child.start < 0 || child.end <= child.start) {
            // Preserve softbreaks/linebreaks only if outside active math span.
            if (spanIdx < spans.size() && emittedUpTo > spans.at(spanIdx).start && emittedUpTo < spans.at(spanIdx).end) {
                continue;
            }
            newRootChildren.append(copySubtree(childOld));
            continue;
        }
        int curPos = qMax(child.start, emittedUpTo);
        if (curPos >= child.end) continue;

        // Advance past spans that already ended before this child.
        while (spanIdx < spans.size() && spans.at(spanIdx).end <= curPos) ++spanIdx;

        if (spanIdx >= spans.size() || spans.at(spanIdx).start >= child.end) {
            if (curPos == child.start) {
                newRootChildren.append(copySubtree(childOld));
            } else {
                if (const int t = appendTextNode(curPos, child.end); t >= 0) newRootChildren.append(t);
            }
            emittedUpTo = child.end;
            continue;
        }

        // One or more math spans intersect [curPos, child.end).
        while (curPos < child.end && spanIdx < spans.size() && spans.at(spanIdx).start < child.end) {
            const auto &sp = spans.at(spanIdx);
            if (sp.start > curPos) {
                if (const int t = appendTextNode(curPos, sp.start); t >= 0) newRootChildren.append(t);
            }
            if (emittedUpTo <= sp.start) {
                newRootChildren.append(appendMathNode(sp));
            }
            emittedUpTo = qMax(emittedUpTo, sp.end);
            curPos = emittedUpTo;
            if (sp.end <= child.end) ++spanIdx;
            else break;
        }
        if (curPos < child.end) {
            if (const int t = appendTextNode(curPos, child.end); t >= 0) newRootChildren.append(t);
            emittedUpTo = child.end;
        }
    }
    while (spanIdx < spans.size()) {
        if (emittedUpTo <= spans.at(spanIdx).start) {
            newRootChildren.append(appendMathNode(spans.at(spanIdx)));
            emittedUpTo = spans.at(spanIdx).end;
        }
        ++spanIdx;
    }

    article.nodes.resize(base);
    article.nodes.append(rebuilt);
    article.nodes[containerIdx].children = newRootChildren;

    auto remapList = [&](QList<int> &list) {
        QList<int> out;
        out.reserve(list.size());
        for (int idx : list) {
            if (idx < base) out.append(idx);
            else if (oldToNew.contains(idx)) out.append(oldToNew.value(idx));
        }
        list = std::move(out);
    };
    remapList(article.resources);
    remapList(article.markers);
    remapList(references);
    QHash<int, ArticleImage> newImages;
    for (auto it = article.images.cbegin(); it != article.images.cend(); ++it) {
        if (it.key() < base) newImages.insert(it.key(), it.value());
        else if (oldToNew.contains(it.key())) newImages.insert(oldToNew.value(it.key()), it.value());
    }
    article.images = std::move(newImages);
}

void splitImageLines(ParsedArticle &article, int parent, int paragraph) {
    const auto children = article.nodes.at(paragraph).children;
    const int count = int(children.size());
    int first = 0;
    auto isBoundary = [&](int pos) {
        if (pos < first || pos >= count) return true;
        const auto type = article.nodes.at(children.at(pos)).type;
        return type == CMARK_NODE_SOFTBREAK || type == CMARK_NODE_LINEBREAK;
    };
    // Reuse the break as the next paragraph so node indices and source ranges stay in order.
    auto splitAt = [&](int pos) {
        if (pos <= first || pos + 1 >= count) return;
        auto &current = article.nodes[paragraph];
        paragraph = children.at(pos);
        auto &next = article.nodes[paragraph];
        next.type = CMARK_NODE_PARAGRAPH;
        next.start = article.nodes.at(children.at(pos + 1)).start;
        next.end = current.end;
        current.end = article.nodes.at(children.at(pos - 1)).end;
        current.children = children.mid(first, pos - first);
        article.nodes[parent].children.append(paragraph);
        first = pos + 1;
    };
    for (int i = 0; i < count; ++i) {
        int index = children.at(i);
        const auto &child = article.nodes.at(index);
        if (child.type == CMARK_NODE_LINK && child.children.size() == 1) index = child.children.first();
        if (article.nodes.at(index).type != CMARK_NODE_IMAGE || !isBoundary(i - 1) || !isBoundary(i + 1)) continue;
        article.images[index].figure = true;
        splitAt(i - 1);
        splitAt(i + 1);
    }
    if (first > 0) article.nodes[paragraph].children = children.mid(first);
}

void resolveFootnotes(ParsedArticle &article, const QHash<QString, int> &definitions, const QList<int> &references) {
    QHash<int, int> numbers;
    QHash<int, int> counts;
    for (int index : references) {
        auto &reference = article.nodes[index];
        const int target = reference.type == CMARK_NODE_INLINE_FOOTNOTE ? index : definitions.value(reference.text.toCaseFolded(), -1);
        if (target < 0) continue;
        if (!numbers.contains(target)) {
            article.footnotes.append(target);
            numbers.insert(target, int(article.footnotes.size()));
        }
        const auto number = QString::number(numbers.value(target));
        const int repeat = counts[target]++;
        reference.url = "#fn" + number;
        reference.id = "fnref" + number;
        if (repeat) reference.id += ':' + QString::number(repeat);
    }
}
}

ParsedArticle parseArticleMarkdown(const QString &source) {
    ParsedArticle article;
    auto bytes = source.toUtf8();
    const LineOffsetTable offsets(bytes);
    auto *root = cmark_parse_document(bytes.constData(), bytes.size(), CMARK_OPT_DEFAULT);
    if (bytes.contains(":::")) {
        collectContainers(article, root, offsets, bytes);
        if (!article.containers.isEmpty()) {
            cmark_node_free(root);
            root = cmark_parse_document(bytes.constData(), bytes.size(), CMARK_OPT_DEFAULT);
        }
    }
    auto *it = cmark_iter_new(root);
    QHash<cmark_node *, int> indices;
    QHash<QString, int> definitions;
    QList<int> references;
    for (auto event = cmark_iter_next(it); event != CMARK_EVENT_DONE; event = cmark_iter_next(it)) {
        auto *node = cmark_iter_get_node(it);
        if (event == CMARK_EVENT_EXIT) {
            const auto type = cmark_node_get_type(node);
            if (type == CMARK_NODE_IMAGE && indices.contains(node)) {
                const int index = indices.value(node);
                auto &label = article.images[index].label;
                label.clear();
                for (int i = index + 1; i < article.nodes.size(); ++i) {
                    const auto &part = article.nodes.at(i);
                    if (part.type == CMARK_NODE_SOFTBREAK || part.type == CMARK_NODE_LINEBREAK) label += ' ';
                    else label += part.text;
                }
            }
            if ((type == CMARK_NODE_PARAGRAPH || type == CMARK_NODE_HEADING || type == CMARK_NODE_TABLE_CELL)
                && indices.contains(node)) {
                resolveMathInContainer(article, indices.value(node), source, references);
                if (type == CMARK_NODE_PARAGRAPH && !article.images.isEmpty()) {
                    splitImageLines(article, indices.value(cmark_node_parent(node)), indices.value(node));
                }
            }
            continue;
        }
        if (event != CMARK_EVENT_ENTER) continue;
        // cmark emits an empty text node for trailing spaces after an image.
        if (cmark_node_get_type(node) == CMARK_NODE_TEXT && cmark_node_get_type(cmark_node_previous(node)) == CMARK_NODE_IMAGE
            && !*cmark_node_get_literal(node)) continue;
        const int index = int(article.nodes.size());
        if (auto *parent = cmark_node_parent(node)) article.nodes[indices.value(parent)].children.append(index);
        if (cmark_node_first_child(node)) indices.insert(node, index);
        auto &item = article.nodes.emplaceBack();
        item.type = cmark_node_get_type(node);
        item.text = QString::fromUtf8(cmark_node_get_literal(node));
        setRange(item, node, offsets, source);
        switch (item.type) {
        case CMARK_NODE_TEXT: {
            auto *paragraph = cmark_node_parent(node);
            if (cmark_node_get_type(paragraph) != CMARK_NODE_PARAGRAPH || cmark_node_previous(node)
                || cmark_node_previous(paragraph)) break;
            auto *entry = cmark_node_parent(paragraph);
            if (cmark_node_get_type(entry) != CMARK_NODE_ITEM) break;
            const auto prefix = QStringView(source).mid(item.start, 3);
            if ((prefix == u"[ ]" || prefix == u"[x]" || prefix == u"[X]")
                && (item.start + 3 == source.size() || source.at(item.start + 3).isSpace())) {
                article.nodes[indices.value(entry)].checked = prefix.at(1) != ' ';
                item.text.remove(0, 3);
                item.start += 3;
            }
            break;
        }
        case CMARK_NODE_FRONTMATTER: {
            const auto block = source.mid(item.start, item.end - item.start);
            if (item.start == 0 && block.section('\n', -1).trimmed() == "---") {
                article.metadata = item.text;
                if (article.metadata.endsWith('\n')) article.metadata.chop(1);
            }
            break;
        }
        case CMARK_NODE_HTML_BLOCK:
        case CMARK_NODE_HTML_INLINE: {
            // HTML parsers treat CDATA outside foreign elements as a comment.
            // Preserve its literal text without interpreting embedded markup.
            QStringView remaining(item.text);
            QString escaped;
            while (remaining.trimmed().startsWith(u"<![CDATA[")) {
                const auto indent = remaining.indexOf(u'<');
                const auto start = indent + 9;
                const auto end = remaining.indexOf(u"]]>", start);
                if (end < 0) break;
                escaped += remaining.left(indent);
                escaped += remaining.mid(start, end - start).toString().toHtmlEscaped();
                remaining = remaining.mid(end + 3);
            }
            if (remaining.size() != item.text.size()) item.text = escaped + remaining.toString();
            if (item.text.trimmed() == "<!-- more -->") {
                article.markers.append(index);
                if (article.excerptEnd < 0 && cmark_node_parent(node) == root) article.excerptEnd = index;
            }
            break;
        }
        case CMARK_NODE_HEADING:
            item.level = cmark_node_get_heading_level(node);
            article.headings.append(index);
            break;
        case CMARK_NODE_PARAGRAPH:
            if (QStringView(source).mid(item.start, item.end - item.start).trimmed() == u"[[toc]]") article.contents.append(index);
            break;
        case CMARK_NODE_LIST:
            if (cmark_node_get_list_type(node) == CMARK_ORDERED_LIST) item.listStart = cmark_node_get_list_start(node);
            item.tight = cmark_node_get_list_tight(node);
            break;
        case CMARK_NODE_FORMULA_BLOCK: {
            item.math = ArticleNode::MathKind::Display;
            const auto raw = source.mid(item.start, item.end - item.start).trimmed();
            static const QRegularExpression trailingTagRe(R"(\$\$[ \t]*\(([^()\n]+)\)[ \t]*$)");
            if (const auto m = trailingTagRe.match(raw); m.hasMatch()) {
                item.mathTag = '(' + m.captured(1).trimmed() + ')';
            } else if (item.end >= 0 && item.end < source.size()) {
                const int nl = static_cast<int>(source.indexOf('\n', item.end));
                const QString tail = (nl >= 0 ? source.mid(item.end, nl - item.end) : source.mid(item.end)).trimmed();
                static const QRegularExpression tailTagRe(R"(^\(([^()\n]+)\)$)");
                if (const auto m = tailTagRe.match(tail); m.hasMatch()) item.mathTag = '(' + m.captured(1).trimmed() + ')';
            }
            if (raw.startsWith("\\begin{")) {
                const auto opening = raw.section('\n', 0, 0);
                const auto closing = raw.section('\n', -1);
                const int endPos = static_cast<int>(closing.indexOf("\\end{"));
                item.text = opening + '\n' + item.text;
                if (endPos >= 0) item.text += closing.mid(endPos);
            }
            item.text = item.text.trimmed();
            break;
        }
        case CMARK_NODE_FORMULA_INLINE: {
            // cmark reports the formula body. Keep the delimiters in its source range
            // so the fallback math scan leaves surrounding inline formatting intact.
            const bool isDouble = cmark_node_get_formula_display(node);
            const int fence = isDouble ? 2 : 1;
            item.start = qMax(0, item.start - fence);
            item.end = qMin(int(source.size()), item.end + fence);
            if (!isDouble) {
                static const QRegularExpression shellVarRe(R"(^\{[A-Za-z_][A-Za-z0-9_]*\})");
                const bool followedByDigit = (item.end < source.size() && source.at(item.end).isDigit());
                const bool followedByShellVar = shellVarRe.match(source.mid(item.end, qMin(64, static_cast<int>(source.size()) - item.end))).hasMatch();
                if (followedByDigit || followedByShellVar || !MathRenderer::validate(item.text)) {
                    item.type = CMARK_NODE_TEXT;
                    item.text = source.mid(item.start, item.end - item.start);
                    break;
                }
            }
            item.math = isDouble ? ArticleNode::MathKind::Display : ArticleNode::MathKind::Inline;
            item.text = item.text.trimmed();
            break;
        }
        case CMARK_NODE_CODE_BLOCK:
            item.language = QString::fromUtf8(cmark_node_get_fence_info(node));
            if (item.isMermaid()) {
                const auto map = MarkmapRenderer::fromMermaid(item.text);
                if (!map.isEmpty()) {
                    item.language = "markmap";
                    item.text = map;
                }
            }
            break;
        case CMARK_NODE_WIKILINK:
            if (article.contents.contains(indices.value(cmark_node_parent(node)))) break;
            item.type = CMARK_NODE_LINK;
            [[fallthrough]];
        case CMARK_NODE_IMAGE:
        case CMARK_NODE_LINK:
            // cmark resolves reference definitions before the inline pass.
            item.url = QString::fromUtf8(cmark_node_get_url(node));
            item.title = QString::fromUtf8(cmark_node_get_title(node));
            article.resources.append(index);
            if (item.type == CMARK_NODE_IMAGE) {
                auto &image = article.images[index];
                if (const int width = cmark_node_get_image_width(node)) image.width = QString::number(width);
                if (const int height = cmark_node_get_image_height(node)) image.height = QString::number(height);
            }
            break;
        case CMARK_NODE_FOOTNOTE_DEFINITION:
        case CMARK_NODE_FOOTNOTE_REFERENCE:
            item.text = source.mid(item.start + 2, item.end - item.start - 2).section(']', 0, 0);
            if (item.type == CMARK_NODE_FOOTNOTE_DEFINITION) definitions.insert(item.text.toCaseFolded(), index);
            else references.append(index);
            break;
        case CMARK_NODE_INLINE_FOOTNOTE:
            references.append(index);
            break;
        default:
            break;
        }
        if (item.type == CMARK_NODE_TEXT) expandInlineText(article, node, indices.value(cmark_node_parent(node)), source);
    }
    cmark_iter_free(it);
    cmark_node_free(root);

    QSet<QString> ids;
    QHash<QString, int> suffixes;
    for (int index : std::as_const(article.headings)) {
        auto &heading = article.nodes[index];
        int imageEnd = -1;
        for (int i = index + 1; i < article.nodes.size(); ++i) {
            const auto &child = article.nodes.at(i);
            if (child.type < CMARK_NODE_FIRST_INLINE) break;
            if (child.type == CMARK_NODE_IMAGE) imageEnd = child.end;
            if (child.start < imageEnd) continue;
            if (child.type == CMARK_NODE_TEXT || child.type == CMARK_NODE_CODE
                || child.type == CMARK_NODE_CUSTOM_INLINE || child.type == CMARK_NODE_FORMULA_INLINE) heading.text += child.text;
            if (child.type == CMARK_NODE_SOFTBREAK || child.type == CMARK_NODE_LINEBREAK) heading.text += ' ';
        }
        const auto base = heading.text.simplified().toLower().replace(' ', '-');
        heading.id = base;
        while (ids.contains(heading.id)) heading.id = base + '-' + QString::number(++suffixes[base]);
        ids.insert(heading.id);
    }
    resolveContainers(article, source);
    resolveFootnotes(article, definitions, references);
    return article;
}

bool canRenderArticle(const QString &source, const ParsedArticle &article, bool allowPlantUml, bool allowPyplot, bool allowGraphviz, bool allowLayerArch, bool allowSimplePlot, bool allowFunctionPlot, bool allowFlowchart, bool allowWaveDrom, bool allowMarkmap, bool allowMermaid, bool allowMath) {
    // Decide for the whole document before running any graphics or external tools.
    if ((!allowMath && (source.contains('$') || source.contains("\\(") || source.contains("\\[")))
        || source.contains(":::")
        || source.contains(QChar::Null) || !article.containers.isEmpty() || !article.contents.isEmpty()) return false;
    for (const auto &node : article.nodes) {
        switch (node.type) {
        case CMARK_NODE_HTML_INLINE:
        case CMARK_NODE_HTML_BLOCK:
            // Authored HTML stays with the existing tag, attribute, CSS and URL filter.
            if (node.text.trimmed() != "<!-- more -->") return false;
            break;
        case CMARK_NODE_LINK:
        case CMARK_NODE_IMAGE: {
            const QUrl url(node.url, QUrl::StrictMode);
            const auto scheme = url.scheme();
            if (!url.isValid() || (!scheme.isEmpty() && scheme != "https" && scheme != "http"
                                   && !(node.type == CMARK_NODE_LINK && scheme == "mailto"))) return false;
            if (url.toEncoded() != node.url.toUtf8()) return false;
            break;
        }
        case CMARK_NODE_CODE_BLOCK:
            if (node.isPlantUml()) {
                if (!allowPlantUml) return false;
                break;
            }
            if (node.isPyplot()) {
                if (!allowPyplot) return false;
                break;
            }
            if (node.isGraphviz()) {
                if (!allowGraphviz) return false;
                break;
            }
            if (node.isLayerArch()) {
                if (!allowLayerArch) return false;
                break;
            }
            if (node.isSimplePlot()) {
                if (!allowSimplePlot) return false;
                break;
            }
            if (node.isFunctionPlot()) {
                if (!allowFunctionPlot) return false;
                break;
            }
            if (node.isFlowchart()) {
                if (!allowFlowchart) return false;
                break;
            }
            if (node.isWaveDrom()) {
                if (!allowWaveDrom) return false;
                break;
            }
            if (node.isMarkmap()) {
                if (!allowMarkmap) return false;
                break;
            }
            if (node.isMermaid()) {
                if (!allowMermaid) return false;
                break;
            }
            if (node.isMathJax()) {
                if (!allowMath) return false;
                break;
            }
            if (!CodeSyntaxHighlighter::supportsLanguage(node.language)) return false;
            break;
        case CMARK_NODE_TEXT:
            if (node.text.contains("://") || node.text.contains('@') || node.text.contains("](")) return false;
            break;
        case CMARK_NODE_TABLE:
            if (node.children.size() < 2) return false;
            break;
        case CMARK_NODE_HEADING:
            if (QStringView(source).mid(node.start, node.end - node.start).contains(u"![")) return false;
            break;
        case CMARK_NODE_PARAGRAPH: {
            const auto paragraph = QStringView(source).mid(node.start, node.end - node.start);
            if (paragraph.contains(u"[![") || (paragraph.contains('|') && paragraph.contains('\n'))) return false;
            break;
        }
        case CMARK_NODE_DOCUMENT:
        case CMARK_NODE_BLOCK_QUOTE:
        case CMARK_NODE_LIST:
        case CMARK_NODE_ITEM:
        case CMARK_NODE_THEMATIC_BREAK:
        case CMARK_NODE_TABLE_ROW:
        case CMARK_NODE_TABLE_CELL:
        case CMARK_NODE_SOFTBREAK:
        case CMARK_NODE_LINEBREAK:
        case CMARK_NODE_CODE:
        case CMARK_NODE_EMPH:
        case CMARK_NODE_STRONG:
        case CMARK_NODE_STRIKETHROUGH:
        case CMARK_NODE_MARK:
        case CMARK_NODE_FORMULA_BLOCK:
        case CMARK_NODE_FORMULA_INLINE:
            if (!allowMath) return false;
            break;
        case CMARK_NODE_CUSTOM_INLINE:
            if (node.math != ArticleNode::MathKind::None && !allowMath) return false;
            break;
        default:
            return false;
        }
    }
    return true;
}
