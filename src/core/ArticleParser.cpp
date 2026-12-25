#include "ArticleParser.h"
#include "CodeSyntaxHighlighter.h"
#include "MarkmapRenderer.h"
#include "../../third_party/vtextedit/src/markdowneditor/cmarkadapter.h"

#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <algorithm>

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

void expandInlineText(ParsedArticle &article, cmark_node *node, int parent, const QString &source) {
    const auto &text = article.nodes.constLast();
    static const QRegularExpression trigger("[:;@^~<)%]");
    if (!text.text.contains(trigger)) return;
    const auto raw = source.mid(text.start, text.end - text.start);
    auto unescape = [](QString value) { return value.replace("\\^", "^").replace("\\~", "~"); };
    if (raw != text.text && unescape(raw) != text.text) return;
    for (auto *p = cmark_node_parent(node); p; p = cmark_node_parent(p)) {
        if (cmark_node_get_type(p) == CMARK_NODE_LINK || cmark_node_get_type(p) == CMARK_NODE_IMAGE) return;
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
            R"((?:^|(?<=[\s(]))((?i:https?|ftp)://[a-zA-Z0-9.-]+(?::[0-9]+)?(?:[/?#][a-zA-Z0-9._~%+&=?#/:-]*)?|[a-zA-Z0-9._+-]+@[a-zA-Z0-9.-]+\.[a-zA-Z]{2,})(?=$|[\s),.!?]))"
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
        if (type == CMARK_NODE_TEXT) part.text = unescape(raw.mid(start, end - start));
        return index;
    };
    int cursor = 0;
    while (matches.hasNext()) {
        const auto match = matches.next();
        const int start = int(match.capturedStart());
        int end = int(match.capturedEnd());
        if (cursor < start) append(parent, cursor, start, CMARK_NODE_TEXT);
        if (match.capturedStart(5) >= 0) {
            // cmark recognizes pixel dimensions, but leaves percentage sizes as text.
            const int index = append(parent, start, end, CMARK_NODE_IMAGE);
            article.nodes[index].url = match.captured(6);
            article.resources.append(index);
            article.images.insert(index, {match.captured(5), match.captured(7), match.captured(8),
                                          start == 0 && end == raw.size() && !cmark_node_previous(node)
                                              && !cmark_node_next(node) && article.nodes.at(parent).type == CMARK_NODE_PARAGRAPH});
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
        auto url = raw.mid(start, end - start);
        if (!url.contains("://")) url.prepend("mailto:");
        article.nodes[index].url = url;
        article.resources.append(index);
        append(index, start, end, CMARK_NODE_TEXT);
        cursor = end;
    }
    if (cursor < raw.size()) append(parent, cursor, int(raw.size()), CMARK_NODE_TEXT);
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
        if (event != CMARK_EVENT_ENTER) continue;
        auto *node = cmark_iter_get_node(it);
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
            const auto prefix = QStringView(source).mid(item.start, 4);
            if (prefix == u"[ ] " || prefix == u"[x] " || prefix == u"[X] ") {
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
        case CMARK_NODE_HTML_INLINE:
            if (item.text.trimmed() == "<!-- more -->") {
                article.markers.append(index);
                if (article.excerptEnd < 0 && cmark_node_parent(node) == root) article.excerptEnd = index;
            }
            break;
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
            if (item.isMermaid()) {
                const auto map = MarkmapRenderer::fromMermaid(item.text);
                if (!map.isEmpty()) {
                    item.language = "markmap";
                    item.text = map;
                }
            }
            break;
        case CMARK_NODE_IMAGE:
        case CMARK_NODE_LINK:
            // cmark resolves reference definitions before the inline pass.
            item.url = QString::fromUtf8(cmark_node_get_url(node));
            item.title = QString::fromUtf8(cmark_node_get_title(node));
            article.resources.append(index);
            if (item.type == CMARK_NODE_IMAGE) {
                auto &image = article.images[index];
                image.label = source.mid(item.start + 2, item.end - item.start - 2).section(']', 0, 0);
                image.figure = !cmark_node_previous(node) && !cmark_node_next(node)
                    && cmark_node_get_type(cmark_node_parent(node)) == CMARK_NODE_PARAGRAPH;
                if (const int width = cmark_node_get_image_width(node)) image.width = QString::number(width);
                if (const int height = cmark_node_get_image_height(node)) image.height = QString::number(height);
            }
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
            if (child.type == CMARK_NODE_TEXT || child.type == CMARK_NODE_CODE || child.script != ArticleNode::Script::Normal) heading.text += child.text;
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

bool canRenderArticle(const QString &source, const ParsedArticle &article, bool allowPlantUml, bool allowPyplot, bool allowGraphviz, bool allowLayerArch, bool allowSimplePlot, bool allowFunctionPlot, bool allowFlowchart, bool allowWaveDrom, bool allowMarkmap, bool allowMermaid) {
    // Decide for the whole document before running any graphics or external tools.
    // KaTeX distinguishes ambiguous dollars, and markdown-it also recognizes raw TeX.
    if (source.contains('$') || source.contains("\\(") || source.contains("\\[") || source.contains(":::")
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
        case CMARK_NODE_CUSTOM_INLINE:
            break;
        default:
            return false;
        }
    }
    return true;
}
