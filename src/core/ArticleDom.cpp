#include "ArticleRenderer.h"
#include "ArticleParser.h"
#include "CodeSyntaxHighlighter.h"
#include "GraphvizRenderer.h"
#include "MathRenderer.h"

#include <QColor>
#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <gumbo.h>

namespace {
QDomElement add(QDomNode parent, const QString &tag, const QString &style = {}) {
    auto element = parent.ownerDocument().createElement(tag);
    if (!style.isEmpty()) element.setAttribute("class", style);
    parent.appendChild(element);
    return element;
}

void text(QDomNode parent, const QString &value) {
    if (!value.isEmpty()) parent.appendChild(parent.ownerDocument().createTextNode(value));
}

bool isSafeUrl(const QString &value, bool allowDataImage) {
    const QString trimmed = value.trimmed();
    if (trimmed.isEmpty()) return false;
    if (trimmed.startsWith('#') || trimmed.startsWith('/') || !trimmed.contains(':')) return true;
    const QUrl url(trimmed);
    const QString scheme = url.scheme().toLower();
    if (scheme == "http" || scheme == "https" || scheme == "mailto") return true;
    if (allowDataImage && scheme == "data" && trimmed.startsWith("data:image/", Qt::CaseInsensitive)) return true;
    return false;
}

const QSet<QString> &allowedHtmlTags() {
    static const QSet<QString> tags{
        "a", "abbr", "b", "blockquote", "br", "caption", "code", "col", "colgroup",
        "dd", "del", "details", "div", "dl", "dt", "em", "figcaption", "figure",
        "font", "h1", "h2", "h3", "h4", "h5", "h6", "hr", "i", "img", "ins", "kbd",
        "li", "mark", "ol", "p", "pre", "s", "small", "span", "strong", "sub",
        "summary", "sup", "table", "tbody", "td", "tfoot", "th", "thead", "tr", "u", "ul"
    };
    return tags;
}

bool isVoidHtmlTag(const QString &tagName) {
    static const QSet<QString> voidTags{"br", "col", "hr", "img", "input", "wbr"};
    return voidTags.contains(tagName);
}

void copySafeHtmlAttributes(QDomElement &el, const QString &tagName, const GumboVector &attrs) {
    static const QSet<QString> safeAttrs{
        "alt", "title", "width", "height", "class", "id", "colspan", "rowspan", "align",
        "start", "open", "type", "checked", "disabled"
    };
    for (unsigned int a = 0; a < attrs.length; ++a) {
        const auto *attr = static_cast<const GumboAttribute *>(attrs.data[a]);
        const QString name = QString::fromUtf8(attr->name).toLower();
        const QString value = QString::fromUtf8(attr->value);
        if (name.startsWith("on")) continue;
        if (name == "href") {
            if (isSafeUrl(value, false)) el.setAttribute("href", value);
        } else if (name == "src") {
            if (isSafeUrl(value, true)) el.setAttribute("src", value);
        } else if (tagName == "font" && name == "color") {
            const QString color = value.trimmed();
            if (QColor(color).isValid()) {
                el.setAttribute("color", color);
                el.setAttribute("style", "color: " + color + ';');
            }
        } else if (safeAttrs.contains(name)) {
            el.setAttribute(name, value);
        }
    }
}

QDomElement tryOpenSanitizedInlineTag(const QDomElement &parent, const QString &rawTag, QString &openedTag) {
    static const QRegularExpression openTagRe(R"(^<([a-zA-Z][a-zA-Z0-9]*)(?:\s[^>]*)?>$)");
    const QString trimmed = rawTag.trimmed();
    if (trimmed.endsWith("/>")) return {};
    const auto match = openTagRe.match(trimmed);
    if (!match.hasMatch()) return {};
    const QString tagName = match.captured(1).toLower();
    if (isVoidHtmlTag(tagName) || !allowedHtmlTags().contains(tagName)) return {};

    const QByteArray wrapped = QByteArray("<div>") + trimmed.toUtf8() + QByteArray("</div>");
    GumboOutput *output = gumbo_parse_with_options(&kGumboDefaultOptions, wrapped.constData(), static_cast<size_t>(wrapped.size()));
    if (!output || !output->root) {
        if (output) gumbo_destroy_output(&kGumboDefaultOptions, output);
        return {};
    }
    const GumboNode *wrapper = nullptr;
    QList<const GumboNode *> findStack{output->root};
    while (!findStack.isEmpty()) {
        const GumboNode *n = findStack.takeLast();
        if (!n || n->type != GUMBO_NODE_ELEMENT) continue;
        if (n->v.element.tag == GUMBO_TAG_DIV) {
            wrapper = n;
            break;
        }
        const auto &kids = n->v.element.children;
        for (unsigned int i = kids.length; i > 0; --i) {
            findStack.append(static_cast<const GumboNode *>(kids.data[i - 1]));
        }
    }
    QDomElement created;
    if (wrapper && wrapper->v.element.children.length > 0) {
        const auto *first = static_cast<const GumboNode *>(wrapper->v.element.children.data[0]);
        if (first && first->type == GUMBO_NODE_ELEMENT) {
            const QString parsedTag = QString::fromLatin1(gumbo_normalized_tagname(first->v.element.tag)).toLower();
            if (parsedTag == tagName) {
                created = add(parent, tagName);
                copySafeHtmlAttributes(created, tagName, first->v.element.attributes);
                openedTag = tagName;
            }
        }
    }
    gumbo_destroy_output(&kGumboDefaultOptions, output);
    return created;
}

void appendSanitizedHtml(const QDomElement &parent, const QString &rawHtml) {
    const auto &allowedTags = allowedHtmlTags();

    const QByteArray wrapped = QByteArray("<div>") + rawHtml.toUtf8() + QByteArray("</div>");
    GumboOutput *output = gumbo_parse_with_options(&kGumboDefaultOptions, wrapped.constData(), static_cast<size_t>(wrapped.size()));
    if (!output || !output->root) {
        if (output) gumbo_destroy_output(&kGumboDefaultOptions, output);
        return;
    }

    // Locate the wrapper <div> inside <html><body><div>...</div></body></html>
    const GumboNode *wrapper = nullptr;
    QList<const GumboNode *> findStack{output->root};
    while (!findStack.isEmpty()) {
        const GumboNode *n = findStack.takeLast();
        if (!n || n->type != GUMBO_NODE_ELEMENT) continue;
        if (n->v.element.tag == GUMBO_TAG_DIV) {
            wrapper = n;
            break;
        }
        const auto &kids = n->v.element.children;
        for (unsigned int i = kids.length; i > 0; --i) {
            findStack.append(static_cast<const GumboNode *>(kids.data[i - 1]));
        }
    }
    if (!wrapper) {
        gumbo_destroy_output(&kGumboDefaultOptions, output);
        return;
    }

    struct Frame {
        const GumboNode *node;
        QDomElement domParent;
    };
    QList<Frame> stack;
    const auto &topKids = wrapper->v.element.children;
    for (unsigned int i = topKids.length; i > 0; --i) {
        stack.append({static_cast<const GumboNode *>(topKids.data[i - 1]), parent});
    }
    while (!stack.isEmpty()) {
        auto [node, domParent] = stack.takeLast();
        if (!node) continue;
        if (node->type == GUMBO_NODE_TEXT || node->type == GUMBO_NODE_WHITESPACE || node->type == GUMBO_NODE_CDATA) {
            if (node->v.text.text) text(domParent, QString::fromUtf8(node->v.text.text));
            continue;
        }
        if (node->type != GUMBO_NODE_ELEMENT) continue;
        const GumboTag tagEnum = node->v.element.tag;
        if (tagEnum == GUMBO_TAG_SCRIPT || tagEnum == GUMBO_TAG_STYLE || tagEnum == GUMBO_TAG_IFRAME
            || tagEnum == GUMBO_TAG_OBJECT || tagEnum == GUMBO_TAG_EMBED) {
            continue;
        }
        const QString tagName = QString::fromLatin1(gumbo_normalized_tagname(tagEnum)).toLower();
        QDomElement targetParent = domParent;
        if (allowedTags.contains(tagName)) {
            auto el = add(domParent, tagName);
            copySafeHtmlAttributes(el, tagName, node->v.element.attributes);
            targetParent = el;
        }
        const auto &kids = node->v.element.children;
        for (unsigned int i = kids.length; i > 0; --i) {
            stack.append({static_cast<const GumboNode *>(kids.data[i - 1]), targetParent});
        }
    }
    gumbo_destroy_output(&kGumboDefaultOptions, output);
}

void codeBlock(QDomElement parent, const ArticleNode &node, const QString &languageOverride = {}) {
    const auto language = languageOverride.isEmpty() ? node.language : languageOverride;
    if (!language.isEmpty()) parent = add(parent, "div", "code-toolbar");
    auto figure = add(parent, "figure", "code-block");
    auto copy = add(figure, "button", "code-copy");
    copy.setAttribute("type", "button");
    text(copy, QCoreApplication::translate("Web", "复制"));
    auto pre = add(figure, "pre");
    auto code = add(pre, "code");
    if (!language.isEmpty()) {
        figure.setAttribute("data-language", language);
        pre.setAttribute("tabindex", "0");
        pre.setAttribute("class", "language-" + language);
        code.setAttribute("class", "language-" + language);
    }
    if (CodeSyntaxHighlighter::isPlainLanguage(language) || !CodeSyntaxHighlighter::supportsLanguage(language)) {
        text(code, node.text);
        return;
    }
    const auto lines = node.text.split('\n');
    const auto lineTokens = CodeSyntaxHighlighter::highlightLines(node.text, language, false);
    for (int row = 0; row < lines.size(); ++row) {
        const auto &line = lines.at(row);
        if (row >= lineTokens.size() || lineTokens.at(row).isEmpty()) {
            text(code, line);
        } else {
            int pos = 0;
            for (const auto &tok : lineTokens.at(row)) {
                const int start = qBound(pos, tok.start, static_cast<int>(line.size()));
                const int end = qBound(start, tok.start + tok.length, static_cast<int>(line.size()));
                if (start > pos) text(code, line.mid(pos, start - pos));
                if (end > start) {
                    QString cls = QStringLiteral("token ") + tok.cssClass;
                    if (tok.bold) cls += QStringLiteral(" bold");
                    if (tok.italic) cls += QStringLiteral(" italic");
                    text(add(code, "span", cls), line.mid(start, end - start));
                }
                pos = end;
            }
            if (pos < line.size()) text(code, line.mid(pos));
        }
        if (row + 1 < lines.size()) text(code, "\n");
    }
}

void imageElement(const QDomElement &parent, const ArticleNode &node, const ArticleImage &image) {
    auto element = add(parent, "img");
    element.setAttribute("src", node.url);
    element.setAttribute("alt", image.figure ? QString() : image.label);
    if (!node.title.isEmpty()) element.setAttribute("title", node.title);
    QStringList styles;
    auto dimension = [&](const QString &name, const QString &value) {
        if (value.isEmpty()) return;
        element.setAttribute(name, value);
        styles.append(name + ": " + value + (value.endsWith('%') ? ";" : "px;"));
    };
    dimension("width", image.width);
    dimension("height", image.height);
    if (!styles.isEmpty()) element.setAttribute("style", styles.join(' '));
    if (image.figure && !image.label.isEmpty()) text(add(parent, "figcaption"), image.label);
}

void tableCells(const ParsedArticle &article, const ArticleNode &table, const QDomElement &element,
                QList<QDomElement> &parents, QList<int> &owners) {
    const auto &nodes = article.nodes;
    if (table.children.size() < 2) return;
    const auto &divider = nodes.at(table.children.at(1));
    text(element, "\n");
    QDomElement group;
    for (int i = 0; i < table.children.size(); ++i) {
        if (i == 1) continue;
        if (i == 0 || i == 2) {
            group = add(element, i == 0 ? "thead" : "tbody");
            text(element, "\n");
            text(group, "\n");
        }
        auto row = add(group, "tr");
        text(group, "\n");
        text(row, "\n");
        const auto &cells = nodes.at(table.children.at(i)).children;
        for (int j = 0; j < divider.children.size(); ++j) {
            auto cell = add(row, i == 0 ? "th" : "td");
            text(row, "\n");
            const auto marker = nodes.at(divider.children.at(j)).text.trimmed();
            const bool left = marker.startsWith(':');
            const bool right = marker.endsWith(':');
            if (left || right) cell.setAttribute("style", left && right ? "text-align:center" : left ? "text-align:left" : "text-align:right");
            if (j < cells.size()) {
                const int cellIdx = cells.at(j);
                for (int child : nodes.at(cellIdx).children) {
                    parents[child] = cell;
                    owners[child] = cellIdx;
                }
            }
        }
    }
}

void appendToc(const QDomElement &parent, const ParsedArticle &article) {
    auto nav = add(parent, "nav", "table-of-contents");
    if (article.headings.isEmpty()) return;
    int minLevel = 6;
    for (int idx : article.headings) minLevel = qMin(minLevel, article.nodes.at(idx).level);
    QList<QDomElement> lists;
    lists.append(add(nav, "ol"));
    for (int idx : article.headings) {
        const auto &h = article.nodes.at(idx);
        const int targetDepth = qMax(0, h.level - minLevel);
        while (lists.size() - 1 > targetDepth) lists.removeLast();
        while (lists.size() - 1 < targetDepth) {
            auto &cur = lists.last();
            QDomElement hostLi = cur.lastChildElement("li");
            if (hostLi.isNull()) hostLi = add(cur, "li");
            lists.append(add(hostLi, "ol"));
        }
        auto li = add(lists.last(), "li");
        auto a = add(li, "a");
        a.setAttribute("href", "#" + h.id);
        text(a, h.text);
    }
}
} // namespace

QDomDocument ArticleRenderer::renderNative(const ParsedArticle &article, const QJsonObject &plantUml, const QJsonObject &pyplot, const QJsonObject &graphviz, const QJsonObject &math) {
    QDomDocument document;
    auto root = document.createElement("article");
    root.setAttribute("xmlns", "http://www.w3.org/1999/xhtml");
    root.setAttribute("class", "qsnote-article");
    document.appendChild(root);

    if (!article.metadata.isEmpty()) {
        auto details = add(root, "details");
        text(add(details, "summary"), QCoreApplication::translate("Web", "文档元数据"));
        text(add(details, "pre"), article.metadata);
        text(root, "\n");
    }

    // Prepare containers (::: alert-* / ::: steps / GitHub > [!NOTE] alerts).
    const auto &nodes = article.nodes;
    QList<QDomElement> parents(nodes.size());
    QList<int> owners(nodes.size(), 0);
    QSet<int> skipBlocks;
    QHash<int, int> containerStartBlock;
    QSet<int> stepItems;
    QSet<int> keyStepItems(article.keySteps.cbegin(), article.keySteps.cend());
    QSet<int> stripKeyStarNodes;
    QSet<int> stripAlertMarkerNodes;
    QSet<int> tocParagraphs(article.contents.cbegin(), article.contents.cend());

    for (int c = 0; c < article.containers.size(); ++c) {
        const auto &cont = article.containers.at(c);
        if (cont.blocks.isEmpty()) continue;
        // For GitHub alerts, the outer blockquote is replaced by <aside>.
        if (!cont.title.isEmpty()) {
            for (int topIdx : nodes.constFirst().children) {
                if (nodes.at(topIdx).type == CMARK_NODE_BLOCK_QUOTE && nodes.at(topIdx).start == cont.start) {
                    containerStartBlock.insert(topIdx, c);
                    skipBlocks.insert(topIdx);
                    break;
                }
            }
            const auto &firstPara = nodes.at(cont.blocks.first());
            if (firstPara.type == CMARK_NODE_PARAGRAPH && !firstPara.children.isEmpty()) {
                stripAlertMarkerNodes.insert(firstPara.children.first());
            }
        } else {
            containerStartBlock.insert(cont.blocks.first(), c);
        }
        if (cont.kind == "steps") {
            for (int bIdx : cont.blocks) {
                const auto &blk = nodes.at(bIdx);
                if (blk.type == CMARK_NODE_LIST && blk.listStart >= 0) {
                    for (int itemIdx : blk.children) {
                        stepItems.insert(itemIdx);
                        if (keyStepItems.contains(itemIdx)) {
                            const auto &entry = nodes.at(itemIdx);
                            if (!entry.children.isEmpty()) {
                                const auto &para = nodes.at(entry.children.first());
                                for (int ch : para.children) {
                                    if (nodes.at(ch).type == CMARK_NODE_STRONG && !nodes.at(ch).children.isEmpty()) {
                                        stripKeyStarNodes.insert(nodes.at(ch).children.first());
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    for (int child : nodes.first().children) {
        parents[child] = root;
    }

    // Map footnote targets to 1-based ordinals.
    QHash<int, int> footnoteNumber;
    for (int f = 0; f < article.footnotes.size(); ++f) {
        footnoteNumber.insert(article.footnotes.at(f), f + 1);
    }

    int pyplotIndex = 0;
    auto renderMathImg = [&](const QDomElement &parent, const QString &tex, bool display, bool standalone) {
        const auto result = math.value((display ? QStringLiteral("d\n") : QStringLiteral("i\n")) + tex).toObject();
        auto image = add(parent, "img", standalone ? "math-display" : "math-inline");
        const int width = result.value("width").toInt();
        const int height = result.value("height").toInt();
        image.setAttribute("width", width);
        image.setAttribute("height", height);
        if (standalone) {
            image.setAttribute("style", QStringLiteral("width: %1px;").arg(width));
        } else {
            const int descent = result.value("descent").toInt();
            image.setAttribute("style", QStringLiteral("width: %1px; vertical-align: -%2px;").arg(width).arg(descent));
        }
        image.setAttribute("alt", tex);
        image.setAttribute("src", "data:image/png;base64," + result.value("png").toString());
    };

    static const QRegularExpression alertMarkerRe(R"(^\s*\[!(note|tip|important|warning|caution)\][ \t]*)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression closeTagRe(R"(^</([a-zA-Z][a-zA-Z0-9]*)\s*>$)");
    QHash<int, QList<QPair<QString, QDomElement>>> inlineHtmlStacks;

    for (int i = 1; i < nodes.size(); ++i) {
        if (containerStartBlock.contains(i)) {
            const int c = containerStartBlock.value(i);
            const auto &cont = article.containers.at(c);
            QDomElement box = (cont.kind == "steps") ? add(root, "div", "steps") : add(root, "aside", cont.kind);
            if (!cont.title.isEmpty()) {
                text(add(box, "p", "alert-title"), cont.title);
                text(box, "\n");
            }
            text(root, "\n");
            const bool skipOuter = skipBlocks.contains(i);
            for (int bIdx : cont.blocks) {
                parents[bIdx] = box;
                if (skipOuter) owners[bIdx] = 0;
            }
            if (skipOuter) continue;
        }
        auto parent = parents.at(i);
        if (parent.isNull()) continue;
        const auto &node = nodes.at(i);
        const int ownerIdx = owners.at(i);
        const auto &owner = nodes.at(ownerIdx);
        if (node.type == CMARK_NODE_FRONTMATTER || node.type == CMARK_NODE_FOOTNOTE_DEFINITION) continue;

        if (node.type >= CMARK_NODE_FIRST_INLINE) {
            const auto stackIt = inlineHtmlStacks.constFind(ownerIdx);
            if (stackIt != inlineHtmlStacks.cend() && !stackIt->isEmpty()) {
                parent = stackIt->constLast().second;
            }
        }

        QDomElement element;
        bool newline = node.type < CMARK_NODE_FIRST_INLINE;
        if (owner.type == CMARK_NODE_ITEM && node.type != CMARK_NODE_PARAGRAPH
            && !parent.lastChild().nodeValue().endsWith('\n')) text(parent, "\n");
        switch (node.type) {
        case CMARK_NODE_HEADING:
            element = add(parent, "h" + QString::number(node.level));
            element.setAttribute("id", node.id);
            break;
        case CMARK_NODE_BLOCK_QUOTE:
            element = add(parent, "blockquote");
            text(element, "\n");
            break;
        case CMARK_NODE_LIST:
            element = add(parent, node.listStart < 0 ? "ul" : "ol");
            if (node.listStart >= 0 && node.listStart != 1) element.setAttribute("start", node.listStart);
            text(element, "\n");
            break;
        case CMARK_NODE_ITEM:
            element = add(parent, "li");
            if (!owner.tight) text(element, "\n");
            if (node.checked) {
                parent.setAttribute("class", "contains-task-list");
                element.setAttribute("class", "task-list-item enabled");
            }
            if (keyStepItems.contains(i)) element.setAttribute("class", "k");
            break;
        case CMARK_NODE_PARAGRAPH:
            if (tocParagraphs.contains(i)) {
                appendToc(parent, article);
                break;
            }
            if (node.children.size() == 1 && stripAlertMarkerNodes.contains(node.children.first())) {
                QString remaining = nodes.at(node.children.first()).text;
                remaining.remove(alertMarkerRe);
                if (remaining.trimmed().isEmpty()) {
                    newline = false;
                    break;
                }
            }
            if (stepItems.contains(owners.at(i))) {
                const bool isFirst = owner.children.first() == i;
                element = add(parent, "p", isFirst ? "t" : "d");
            } else if (owner.type == CMARK_NODE_ITEM && nodes.at(owners.at(owners.at(i))).tight) {
                element = parent;
                newline = false;
            } else {
                const bool figure = node.children.size() == 1 && article.images.value(node.children.first()).figure;
                const bool standaloneMath = node.children.size() == 1
                    && nodes.at(node.children.first()).math == ArticleNode::MathKind::Display;
                element = standaloneMath ? add(parent, "div", "math-block") : add(parent, figure ? "figure" : "p");
            }
            if (owner.checked && owner.children.first() == i) {
                auto box = add(element, "input", "task-list-item-checkbox");
                box.setAttribute("type", "checkbox");
                box.setAttribute("disabled", "");
                if (*owner.checked) box.setAttribute("checked", "");
            }
            break;
        case CMARK_NODE_TABLE: tableCells(article, node, add(parent, "table"), parents, owners); break;
        case CMARK_NODE_THEMATIC_BREAK: add(parent, "hr"); break;
        case CMARK_NODE_FORMULA_BLOCK: {
            auto wrap = add(parent, "div", "math-block");
            renderMathImg(wrap, node.text, true, true);
            if (!node.mathTag.isEmpty()) text(add(wrap, "span", "math-tag"), node.mathTag);
            break;
        }
        case CMARK_NODE_CODE_BLOCK: {
            ++diagramId_;
            if (node.isPyplot()) {
                const auto pyVal = pyplot.value(QString::number(pyplotIndex++));
                if (pyVal.isObject()) {
                    codeBlock(parent, node, QStringLiteral("python"));
                    const auto errMsg = pyVal.toObject().value("error").toString();
                    if (!errMsg.isEmpty()) {
                        text(add(parent, "p", "render-error"), QCoreApplication::translate("Web", "图表渲染失败：") + errMsg);
                    }
                } else {
                    auto diagram = add(parent, "div", "diagram");
                    diagram.setAttribute("id", "diagram-" + QString::number(diagramId_));
                    auto image = add(diagram, "img");
                    image.setAttribute("alt", "Python / matplotlib");
                    image.setAttribute("src", "data:image/png;base64," + pyVal.toString());
                }
                break;
            }
            if (node.isGraphviz() || node.isLayerArch() || node.isSimplePlot() || node.isFunctionPlot() || node.isFlowchart() || node.isWaveDrom() || node.isMarkmap() || node.isMermaid()) {
                const auto prefix = node.isLayerArch() || node.isMarkmap() || node.isMermaid() ? node.language
                    : (node.isSimplePlot() ? QStringLiteral("plot")
                       : (node.isFunctionPlot() ? QStringLiteral("function-plot")
                          : (node.isFlowchart() ? QStringLiteral("flowchart")
                             : (node.isWaveDrom() ? QStringLiteral("wavedrom") : GraphvizRenderer::engineForLanguage(node.language)))));
                const auto result = graphviz.value(prefix + '\n' + node.text).toObject();
                if (result.contains("error") || !result.contains("png")) {
                    text(add(add(parent, "pre"), "code", "language-" + node.language), node.text);
                    text(add(parent, "p", "render-error"), QCoreApplication::translate("Web", "图表渲染失败：")
                         + result.value("error").toString());
                } else {
                    const bool lightBackdrop = node.isGraphviz() || node.isSimplePlot() || node.isFlowchart()
                        || node.isWaveDrom() || node.isMarkmap() || node.isMermaid();
                    auto diagram = add(parent, "div", lightBackdrop ? "diagram diagram-light" : "diagram");
                    diagram.setAttribute("id", "diagram-" + QString::number(diagramId_));
                    auto image = add(diagram, "img");
                    const int width = result.value("width").toInt();
                    const int height = result.value("height").toInt();
                    image.setAttribute("width", width);
                    image.setAttribute("height", height);
                    image.setAttribute("style", QStringLiteral("width: %1px;").arg(width));
                    const auto label = QCoreApplication::translate("Web", "图表");
                    image.setAttribute("alt", node.isMermaid() ? QStringLiteral("Mermaid ") + label : label);
                    image.setAttribute("src", "data:image/png;base64," + result.value("png").toString());
                }
                break;
            }
            if (node.isMathJax()) {
                const auto tex = MathRenderer::stripDelimiters(node.text);
                auto wrap = add(parent, "div", "math-block");
                renderMathImg(wrap, tex, true, true);
                break;
            }
            if (!node.isPlantUml()) {
                codeBlock(parent, node);
                break;
            }
            const auto result = plantUml.value(node.text);
            const auto pumlObj = result.toObject();
            if (result.isObject() && pumlObj.contains("error")) {
                text(add(add(parent, "pre"), "code", "language-" + node.language), node.text);
                text(add(parent, "p", "render-error"), QCoreApplication::translate("Web", "图表渲染失败：")
                     + pumlObj.value("error").toString());
            } else {
                auto diagram = add(parent, "div", "diagram diagram-light");
                diagram.setAttribute("id", "diagram-" + QString::number(diagramId_));
                auto image = add(diagram, "img");
                const int width = pumlObj.value("width").toInt();
                const int height = pumlObj.value("height").toInt();
                if (width > 0 && height > 0) {
                    image.setAttribute("width", width);
                    image.setAttribute("height", height);
                    image.setAttribute("style", QStringLiteral("width: %1px;").arg(width));
                }
                image.setAttribute("alt", QCoreApplication::translate("Web", "PlantUML 图表"));
                const auto png = result.isObject() ? pumlObj.value("png").toString() : result.toString();
                image.setAttribute("src", "data:image/png;base64," + png);
            }
            break;
        }
        case CMARK_NODE_HTML_INLINE: {
            const QString trimmed = node.text.trimmed();
            if (trimmed == "<!-- more -->") {
                parent.appendChild(document.createComment(" more "));
                newline = false;
                break;
            }
            if (trimmed.startsWith("<!--")) break;
            if (const auto closeMatch = closeTagRe.match(trimmed); closeMatch.hasMatch()) {
                const QString closeName = closeMatch.captured(1).toLower();
                auto &stack = inlineHtmlStacks[ownerIdx];
                for (int k = static_cast<int>(stack.size()) - 1; k >= 0; --k) {
                    if (stack.at(k).first == closeName) {
                        stack.resize(k);
                        break;
                    }
                }
                break;
            }
            QString openedTag;
            if (auto opened = tryOpenSanitizedInlineTag(parent, trimmed, openedTag); !opened.isNull()) {
                inlineHtmlStacks[ownerIdx].append({openedTag, opened});
            } else {
                appendSanitizedHtml(parent, node.text);
            }
            break;
        }
        case CMARK_NODE_HTML_BLOCK:
            if (node.text.trimmed() == "<!-- more -->") {
                parent.appendChild(document.createComment(" more "));
                newline = false;
            } else {
                appendSanitizedHtml(parent, node.text);
            }
            break;
        case CMARK_NODE_TEXT: {
            QString val = node.text;
            if (stripAlertMarkerNodes.contains(i)) {
                val.remove(alertMarkerRe);
            }
            if (stripKeyStarNodes.contains(i) && val.startsWith(u'★')) val.remove(0, 1);
            text(parent, val);
            break;
        }
        case CMARK_NODE_SOFTBREAK:
            if (stepItems.contains(owners.at(owners.at(i))) && owner.children.indexOf(i) > 0 && parent.attribute("class") == "t") {
                // Tight step items: split description into a sibling <p class="d">.
                auto desc = add(parent.parentNode(), "p", "d");
                for (int sib : owner.children) {
                    if (sib > i) parents[sib] = desc;
                }
            } else if (!(stripAlertMarkerNodes.contains(owner.children.value(0)) && owner.children.value(1) == i)) {
                text(parent, "\n");
            }
            break;
        case CMARK_NODE_LINEBREAK: add(parent, "br"); text(parent, "\n"); break;
        case CMARK_NODE_CODE: text(add(parent, "code"), node.text); break;
        case CMARK_NODE_STRONG: element = add(parent, "strong"); break;
        case CMARK_NODE_EMPH: element = add(parent, "em"); break;
        case CMARK_NODE_STRIKETHROUGH: element = add(parent, "s"); break;
        case CMARK_NODE_MARK: element = add(parent, "mark"); break;
        case CMARK_NODE_FOOTNOTE_REFERENCE:
        case CMARK_NODE_INLINE_FOOTNOTE: {
            if (!node.url.isEmpty()) {
                auto sup = add(parent, "sup", "footnote-ref");
                auto a = add(sup, "a");
                a.setAttribute("href", node.url);
                a.setAttribute("id", node.id);
                text(a, "[" + node.url.mid(3) + "]");
            }
            break;
        }
        case CMARK_NODE_FORMULA_INLINE:
        case CMARK_NODE_CUSTOM_INLINE:
            if (node.math != ArticleNode::MathKind::None) {
                const bool display = node.math == ArticleNode::MathKind::Display;
                const bool standalone = display && owner.type == CMARK_NODE_PARAGRAPH && owner.children.size() == 1;
                renderMathImg(parent, node.text, display, standalone);
            } else if (node.script == ArticleNode::Script::Normal) {
                text(parent, node.text);
            } else {
                text(add(parent, node.script == ArticleNode::Script::Superscript ? "sup" : "sub"), node.text);
            }
            break;
        case CMARK_NODE_LINK:
            element = add(parent, "a");
            element.setAttribute("href", node.url);
            if (!node.title.isEmpty()) element.setAttribute("title", node.title);
            break;
        case CMARK_NODE_IMAGE: imageElement(parent, node, article.images.value(i)); break;
        default:
            break;
        }
        if (newline) text(parent, "\n");
        if (!element.isNull()) {
            for (int child : node.children) {
                parents[child] = element;
                owners[child] = i;
            }
        }
    }

    // Render footnotes section at the end of the article.
    if (!article.footnotes.isEmpty()) {
        add(root, "hr", "footnotes-sep");
        auto section = add(root, "section", "footnotes");
        auto ol = add(section, "ol", "footnotes-list");
        for (int f = 0; f < article.footnotes.size(); ++f) {
            const int target = article.footnotes.at(f);
            const auto num = QString::number(f + 1);
            auto li = add(ol, "li", "footnote-item");
            li.setAttribute("id", "fn" + num);
            auto p = add(li, "p");
            // Render rich inline formatting inside footnote definition / inline footnote.
            QHash<int, QDomElement> fnParents;
            fnParents.insert(target, p);
            QHash<int, int> fnOwners;
            QHash<int, QList<QPair<QString, QDomElement>>> fnHtmlStacks;
            int subEnd = target;
            while (!nodes.at(subEnd).children.isEmpty()) subEnd = nodes.at(subEnd).children.last();
            for (int cur = target; cur <= subEnd; ++cur) {
                auto curParent = fnParents.value(cur);
                if (curParent.isNull()) continue;
                const auto &fn = nodes.at(cur);
                const int fnOwner = fnOwners.value(cur, target);
                if (fn.type >= CMARK_NODE_FIRST_INLINE) {
                    const auto sIt = fnHtmlStacks.constFind(fnOwner);
                    if (sIt != fnHtmlStacks.cend() && !sIt->isEmpty()) curParent = sIt->constLast().second;
                }
                QDomElement fnEl;
                switch (fn.type) {
                case CMARK_NODE_FOOTNOTE_DEFINITION:
                case CMARK_NODE_INLINE_FOOTNOTE:
                case CMARK_NODE_PARAGRAPH:
                    fnEl = curParent;
                    break;
                case CMARK_NODE_STRONG: fnEl = add(curParent, "strong"); break;
                case CMARK_NODE_EMPH: fnEl = add(curParent, "em"); break;
                case CMARK_NODE_STRIKETHROUGH: fnEl = add(curParent, "s"); break;
                case CMARK_NODE_MARK: fnEl = add(curParent, "mark"); break;
                case CMARK_NODE_LINK:
                    fnEl = add(curParent, "a");
                    fnEl.setAttribute("href", fn.url);
                    if (!fn.title.isEmpty()) fnEl.setAttribute("title", fn.title);
                    break;
                case CMARK_NODE_CODE: text(add(curParent, "code"), fn.text); break;
                case CMARK_NODE_LINEBREAK: add(curParent, "br"); break;
                case CMARK_NODE_SOFTBREAK: text(curParent, " "); break;
                case CMARK_NODE_TEXT: text(curParent, fn.text); break;
                case CMARK_NODE_FORMULA_INLINE:
                case CMARK_NODE_CUSTOM_INLINE:
                    if (fn.math != ArticleNode::MathKind::None) {
                        renderMathImg(curParent, fn.text, fn.math == ArticleNode::MathKind::Display, false);
                    } else if (fn.script == ArticleNode::Script::Normal) {
                        text(curParent, fn.text);
                    } else {
                        text(add(curParent, fn.script == ArticleNode::Script::Superscript ? "sup" : "sub"), fn.text);
                    }
                    break;
                case CMARK_NODE_HTML_INLINE: {
                    const QString trimmed = fn.text.trimmed();
                    if (trimmed.startsWith("<!--")) break;
                    if (const auto cm = closeTagRe.match(trimmed); cm.hasMatch()) {
                        const QString closeName = cm.captured(1).toLower();
                        auto &st = fnHtmlStacks[fnOwner];
                        for (int k = static_cast<int>(st.size()) - 1; k >= 0; --k) {
                            if (st.at(k).first == closeName) { st.resize(k); break; }
                        }
                    } else {
                        QString openedTag;
                        if (auto opened = tryOpenSanitizedInlineTag(curParent, trimmed, openedTag); !opened.isNull()) {
                            fnHtmlStacks[fnOwner].append({openedTag, opened});
                        } else {
                            appendSanitizedHtml(curParent, fn.text);
                        }
                    }
                    break;
                }
                default:
                    break;
                }
                if (!fnEl.isNull()) {
                    for (int ch : fn.children) {
                        fnParents.insert(ch, fnEl);
                        fnOwners.insert(ch, cur);
                    }
                }
            }
            text(p, " ");
            auto back = add(p, "a", "footnote-backref");
            back.setAttribute("href", "#fnref" + num);
            text(back, QStringLiteral("\u21a9\ufe0e"));
        }
    }

    return document;
}
