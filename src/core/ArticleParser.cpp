#include "ArticleParser.h"
#include "../../third_party/vtextedit/src/markdowneditor/cmarkadapter.h"

#include <QHash>
#include <QSet>

namespace {
void setRange(ArticleNode &item, cmark_node *node, const LineOffsetTable &offsets, const QString &source) {
    if (!cmarkNodeSpan(node, offsets, item.start, item.end)) return;
    const int line = cmark_node_get_start_line(node) - 1;
    if (!cmark_node_get_end_column(node)) {
        item.end = offsets.lineEndQCharOffset(cmark_node_get_end_line(node) - 1);
    }
    // The fork includes cell padding in the first literal. Trim only that edge.
    if (item.type == CMARK_NODE_TEXT && !cmark_node_previous(node)
        && cmark_node_get_type(cmark_node_parent(node)) == CMARK_NODE_TABLE_CELL) {
        while (item.start < item.end && source.at(item.start).isSpace()) ++item.start;
        item.text = item.text.trimmed();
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

void resolveFootnotes(ParsedArticle &article, const QHash<QString, int> &definitions, const QList<int> &references) {
    QHash<int, int> numbers;
    QHash<int, int> counts;
    for (int index : references) {
        auto &reference = article.nodes[index];
        const int target = reference.type == CMARK_NODE_INLINE_FOOTNOTE ? index : definitions.value(reference.text, -1);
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
    const auto bytes = source.toUtf8();
    const LineOffsetTable offsets(bytes);
    auto *root = cmark_parse_document(bytes.constData(), bytes.size(), CMARK_OPT_DEFAULT);
    auto *it = cmark_iter_new(root);
    QHash<cmark_node *, int> indices;
    QHash<QString, int> definitions;
    QList<int> references;
    for (auto event = cmark_iter_next(it); event != CMARK_EVENT_DONE; event = cmark_iter_next(it)) {
        if (event != CMARK_EVENT_ENTER) continue;
        auto *node = cmark_iter_get_node(it);
        const int index = int(article.nodes.size());
        if (auto *parent = cmark_node_parent(node)) article.nodes[indices.value(parent)].children.append(index);
        indices.insert(node, index);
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
            const auto prefix = QStringView(source).mid(item.start, 4);
            if (prefix == u"[ ] " || prefix == u"[x] " || prefix == u"[X] ") {
                article.nodes[indices.value(entry)].checked = prefix.at(1) != ' ';
                item.text.remove(0, 3);
                item.start += 3;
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
        case CMARK_NODE_CODE_BLOCK:
            item.language = QString::fromUtf8(cmark_node_get_fence_info(node));
            break;
        case CMARK_NODE_IMAGE:
        case CMARK_NODE_LINK:
            // cmark resolves reference definitions before the inline pass.
            item.url = QString::fromUtf8(cmark_node_get_url(node));
            item.title = QString::fromUtf8(cmark_node_get_title(node));
            article.resources.append(index);
            break;
        case CMARK_NODE_FOOTNOTE_DEFINITION:
        case CMARK_NODE_FOOTNOTE_REFERENCE:
            item.text = source.mid(item.start + 2, item.end - item.start - 2).section(']', 0, 0);
            if (item.type == CMARK_NODE_FOOTNOTE_DEFINITION) definitions.insert(item.text, index);
            else references.append(index);
            break;
        case CMARK_NODE_INLINE_FOOTNOTE:
            references.append(index);
            break;
        default:
            break;
        }
    }
    cmark_iter_free(it);
    cmark_node_free(root);

    QSet<QString> ids;
    QHash<QString, int> suffixes;
    for (int index : std::as_const(article.headings)) {
        auto &heading = article.nodes[index];
        for (int i = index + 1; i < article.nodes.size(); ++i) {
            const auto &child = article.nodes.at(i);
            if (child.type < CMARK_NODE_FIRST_INLINE) break;
            if (child.type == CMARK_NODE_TEXT || child.type == CMARK_NODE_CODE) heading.text += child.text;
        }
        const auto base = heading.text.simplified().toLower().replace(' ', '-');
        heading.id = base;
        while (ids.contains(heading.id)) heading.id = base + '-' + QString::number(++suffixes[base]);
        ids.insert(heading.id);
    }
    resolveFootnotes(article, definitions, references);
    return article;
}
